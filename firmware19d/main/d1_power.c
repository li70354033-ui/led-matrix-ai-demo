// D1-07B, ESP32-S3 N8R2 only. See ../POWER.md for measurement limits.
// Core 0 owns both I2C devices. Hardware and the short GPIO ISR can revoke
// during I2C, console output, scan startup or a blocked command.
#include "d1_power.h"
#include "board_pins.h"
#include "d1_scan.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || defined(CONFIG_SPIRAM_MODE_OCT)
#error "D1 ARM_FB requires free GPIO35 on ESP32-S3 N8R2 (Quad)"
#endif
#if CONFIG_FREERTOS_HZ < 1000
#error "D1 power sampling needs a 1 ms tick"
#endif
#if defined(CONFIG_D1_ALLOW_LED_POWER) && CONFIG_D1_ALLOW_LED_POWER
#define MANUAL_POWER_ALLOWED true
#else
#define MANUAL_POWER_ALLOWED false
#endif

// Trial bounds, not a claim about VROW or guaranteed fault reaction times.
enum {
    POLL_MS = 5, XFER_MS = 3, MAX_AGE_US = 15000, USB_MAX_AGE_US = 100000,
    INPUT_WAIT_US = 20000, INPUT_LIMIT_US = 60000, RAMP_LIMIT_US = 150000,
    DARK_US = 100000, ARM_LIMIT_US = 30000,
    DRAIN_US = 600000, DRAIN_LIMIT_US = 1000000, DISCHARGED_MV = 300,
    RAIL_MIN_MV = 3201, RAIL_MAX_MV = 3399, DARK_LIMIT_UA = 20000,
    RUN_LIMIT_UA = 480000, REVERSE_LIMIT_UA = -5000, HISTORY = 16,
    U7_ADDR = 0x47, U10_ADDR = 0x40, CC_IRQ = 0x10, CC_DIR = 0x20,
    INA_CFG = 0x099b, // 16 V, +/-80 mV, both ADCs 12 bit, shunt + bus triggered
};

typedef enum { OFF, INPUT, RAMP, DARK, ARM_WAIT, READY, DRAIN, FAULT } phase_t;
typedef enum {
    NONE, UNAUTHORIZED, USB_UNKNOWN, SUSPEND, PG_LOW, CC_UNKNOWN, CC_INVALID,
    CC_CHANGED, INA_INVALID, ARM_STUCK, ARM_FELL, ARM_LOST,
    INPUT_TIMEOUT, RAMP_TIMEOUT, ARM_TIMEOUT, DRAIN_TIMEOUT,
    RAIL_LOST, CURRENT_FAULT, SCAN_STOPPED, COMMAND_TIMEOUT, NOT_DISCHARGED,
} reason_t;

static const char *const phases[] = {
    "off", "input", "ramping", "dark_check", "arm_wait", "ready", "discharging", "fault"
};
static const char *const reasons[] = {
    NULL, "not_authorized", "usb_unknown", "suspended", "pg_low", "cc_unknown",
    "cc_invalid", "cc_changed", "ina_invalid", "arm_stuck_high",
    "arm_fell", "arm_lost", "input_timeout", "ramping_timeout", "arm_wait_timeout",
    "discharge_timeout", "rail_lost", "current_fault", "scan_stopped",
    "command_timeout", "not_discharged"
};

typedef struct {
    int64_t at, cc_at, ina_at;
    int pg, fb, r8, r9, ma, mv, ua;  // ma = two matching CC observations
} sample_t;

typedef struct {
    int64_t at, sampled;
    int pg, fb, ma;
    phase_t prior;
    reason_t cause;
    uint32_t falls;
} incident_t;

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool initialized, cleanup, scan_bad;
    bool managed, storage_stopped, usb_paused, test_used;
    uint32_t usb_pauses;
    int64_t wake_at, test_storage_until, test_veto_at, test_veto_until;
    int drain_min_ua, drain_max_ua, drain_min_ms, drain_min_mv, drain_end_mv, drain_end_ua;
    phase_t state;
    reason_t cause;
    int64_t since, usb_at, bench_deadline;
    d1_usb_state_t usb, grant_source;
    uint32_t epoch, seq, falls, session;
    int peak_ua, pending_ma, pending_dir, grant_ma, grant_dir;
    sample_t last;
    incident_t events[HISTORY];
} s = {
    .peak_ua = -1, .pending_ma = -1,
    .last = {.pg = -1, .fb = -1, .r8 = -1, .r9 = -1, .ma = -1},
};
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t u7, u10;

static inline bool energized(phase_t state) { return state >= INPUT && state <= READY; }
static inline bool armed(phase_t state) { return state == ARM_WAIT || state == READY; }
static inline int pg(void) { return gpio_get_level(D1_GPIO_PWR_PG); }
static inline int fb(void) { return gpio_get_level(D1_GPIO_ARM_FB); }
static inline bool cc_low(void) { return !gpio_get_level(D1_GPIO_CC_INT_N); }
static inline bool fresh(int64_t now, int64_t at)
{
    return at > 0 && now >= at && now - at <= MAX_AGE_US;
}

// Only called under mux. No strings, division, bus access or logging in ISR.
// Change state before clearing DISPLAY_ARM so the resulting fall is expected.
static void IRAM_ATTR revoke_locked(reason_t cause, int64_t now)
{
    if (s.state == FAULT || (cause == NONE && (s.state == OFF || s.state == DRAIN))) {
        return;
    }
    if (cause!=NONE) {
        s.usb_paused=s.storage_stopped=false;
        s.test_storage_until=s.test_veto_until=0;
    }
    phase_t prior = s.state;
    d1_scan_emergency_blank();
    s.state = cause == NONE ? DRAIN : FAULT;
    REG_WRITE(GPIO_OUT1_W1TC_REG, 1u << (D1_GPIO_DISPLAY_ARM - 32));
    REG_WRITE(GPIO_OUT_W1TC_REG, 1u << D1_GPIO_LED_PWR_EN);
    if (cause != NONE) {
        REG_WRITE(GPIO_OUT1_W1TC_REG, 1u << (D1_GPIO_LED_IN_EN - 32));
        incident_t *e = &s.events[s.seq % HISTORY];
        e->at = now;
        e->prior = prior;
        e->cause = cause;
        e->sampled = s.last.at;
        e->pg = s.last.pg;
        e->fb = s.last.fb;
        e->ma = s.last.ma;
        e->falls = s.falls;
        s.seq++;
    }
    s.cause = cause;
    s.since = now;
    s.cleanup = true;
    s.pending_ma = -1;
    s.last.ma = -1;
    s.epoch++;
}

static void IRAM_ATTR edge(void *arg)
{
    int pin = (int)(intptr_t)arg;
    portENTER_CRITICAL_ISR(&mux);
    if (pin == D1_GPIO_ARM_FB) {
        if (s.state == READY || s.state == ARM_WAIT) {
            s.falls++;
            revoke_locked(ARM_FELL, esp_timer_get_time());
        }
    } else {
        if (s.state != FAULT && (s.state != OFF || s.usb_paused || s.storage_stopped)) {
            revoke_locked(pin == D1_GPIO_PWR_PG ? PG_LOW : CC_CHANGED, esp_timer_get_time());
        }
        // Even a pulse that ended before our next poll cancels the pair.
        s.epoch++;
        s.pending_ma = -1;
        s.last.ma = -1;
    }
    portEXIT_CRITICAL_ISR(&mux);
}

static d1_usb_state_t usb_locked(int64_t now)
{
    return now - s.usb_at > USB_MAX_AGE_US ? D1_USB_UNKNOWN : s.usb;
}

static bool source_ok_locked(int64_t now)
{
    d1_usb_state_t u=usb_locked(now);
    return u==D1_USB_ACTIVE || u==D1_USB_POWER_ONLY;
}

static reason_t check_locked(int64_t now);
static int advertised(int r8, int r9);
// A host power-management pause is only reversible for an already validated
// managed screen. A bench command, interrupted start or electrical fault is
// never retried. The hardware cutoff still runs on the first negative sample.
static bool managed_ready_locked(int64_t now)
{
    return s.state==READY && s.managed && !s.seq && !s.falls &&
        s.grant_source==s.usb &&
        now<s.bench_deadline && fb() && s.last.fb==1 && check_locked(now)==NONE &&
        s.last.mv>=RAIL_MIN_MV && s.last.mv<=RAIL_MAX_MV &&
        s.last.ua>=REVERSE_LIMIT_UA && s.last.ua<RUN_LIMIT_UA && d1_scan_running();
}
static bool can_pause_locked(int64_t now)
{
    if (s.grant_source!=D1_USB_ACTIVE || s.usb!=D1_USB_ACTIVE) return false;
    if (s.state==READY) return managed_ready_locked(now);
    // Admission to storage_stopped already checked READY, ARM and scan
    // under this same lock. A normal/manual drain has no such token.
    if (!s.storage_stopped || !s.managed || s.seq || s.falls || s.scan_bad ||
        (s.state!=DRAIN && s.state!=OFF) || fb() || d1_scan_running()) return false;
    if (!pg() || !s.last.pg || cc_low() || !fresh(now,s.last.cc_at) ||
        advertised(s.last.r8,s.last.r9)!=s.grant_ma ||
        (s.last.r9&CC_DIR)!=s.grant_dir || !fresh(now,s.last.ina_at)) return false;
    // Immediately after revoke, the most recent sample can still be the
    // validated READY sample. Do not interpret that as a new ARM assertion.
    if (s.last.fb && s.last.at>s.since) return false;
    return s.last.mv<=(s.state==OFF?DISCHARGED_MV:RAIL_MAX_MV) &&
        s.last.ua>=REVERSE_LIMIT_UA && s.last.ua<(s.state==OFF?DARK_LIMIT_UA:RUN_LIMIT_UA);
}
static bool wake_ok_locked(int64_t now)
{
    return !s.usb_paused || (s.wake_at && now-s.wake_at>=750000 &&
        usb_locked(now)==D1_USB_ACTIVE && s.last.ma==s.grant_ma &&
        (s.last.r9&CC_DIR)==s.grant_dir && !s.seq && !s.falls);
}

static bool test_suspend(bool storage)
{
    portENTER_CRITICAL(&mux);
    int64_t now=esp_timer_get_time();
    bool ok=!s.test_used && s.state==READY && can_pause_locked(now);
    if (ok) {
        s.test_used=true;
        if (storage) s.test_storage_until=now+100000;
        else {s.test_veto_at=now;s.test_veto_until=now+1000000;}
    }
    portEXIT_CRITICAL(&mux);
    return ok;
}
bool d1_power_test_suspend(void) {return test_suspend(false);}
bool d1_power_test_storage_suspend(void) {return test_suspend(true);}

void d1_power_set_usb_state(d1_usb_state_t state)
{
    if (state != D1_USB_ACTIVE && state != D1_USB_SUSPENDED && state != D1_USB_POWER_ONLY) {
        state = D1_USB_UNKNOWN;
    }
    portENTER_CRITICAL(&mux);
    int64_t now = esp_timer_get_time();
    // Simulate only a *loss* of the eligible host. The physical monitor
    // continues sampling and is the only source of any positive evidence.
    if (state==D1_USB_ACTIVE && now>=s.test_veto_at && now<s.test_veto_until)
        state=D1_USB_SUSPENDED;
    bool expired = usb_locked(now) != s.usb;
    if (s.usb != state || expired) {
        if (state==D1_USB_SUSPENDED && !expired && can_pause_locked(now)) {
            revoke_locked(NONE,now);
            REG_WRITE(GPIO_OUT1_W1TC_REG,1u << (D1_GPIO_LED_IN_EN - 32));
            s.storage_stopped=false;
            s.test_storage_until=0;
            s.usb_paused=true;
            ++s.usb_pauses;
            s.drain_min_ua=s.drain_max_ua=0;
            s.drain_end_mv=s.drain_min_mv=s.drain_min_ms=-1;
            s.drain_end_ua=0;
        } else if (s.usb_paused) {
            if (expired || state==D1_USB_POWER_ONLY) revoke_locked(USB_UNKNOWN,now);
        } else if (s.state != FAULT && (s.state != OFF ||
                   (s.storage_stopped && (expired || state==D1_USB_SUSPENDED ||
                    (state!=D1_USB_UNKNOWN && state!=s.grant_source))))) {
            revoke_locked(state == D1_USB_SUSPENDED ? SUSPEND : USB_UNKNOWN, now);
        }
        s.wake_at=s.usb_paused && state==D1_USB_ACTIVE ? now : 0;
        s.epoch++;
        s.pending_ma = -1;
        s.last.ma = -1;
    }
    // The independent USB task catches missed supervisor deadlines too.
    if (energized(s.state) || s.usb_paused) {
        if (!fresh(now, s.last.cc_at)) {
            revoke_locked(CC_UNKNOWN, now);
        } else if (!fresh(now, s.last.ina_at)) {
            revoke_locked(INA_INVALID, now);
        }
    }
    s.usb = state;
    s.usb_at = now;
    portEXIT_CRITICAL(&mux);
}

static int advertised(int r8, int r9)
{
    if (r8 < 0 || r9 < 0 || (r9 & CC_IRQ)) return -1;
    if ((r9 >> 6) == 3 || (r8 & 0x0e)) return -2; // accessory
    if ((r9 >> 6) != 2) return -1;
    const int ma[] = {0, 1500, -2, 3000};
    return ma[(r8 >> 4) & 3]; // [7:6] is the source setting!
}

// Electrical qualification only. LED permission is a separate manual gate.
static reason_t supply_locked(int64_t now)
{
    if (s.state == FAULT) return s.cause;
    if (!s.initialized) return UNAUTHORIZED;
    if (!pg() || !s.last.pg) return PG_LOW;
    if (cc_low() || !fresh(now, s.last.cc_at)) return CC_UNKNOWN;
    int ma = advertised(s.last.r8, s.last.r9);
    // D1-15: zero is a valid Type-C default advertisement, never a 2 A grant.
    // Keep validating sink attachment, orientation and changes during operation.
    if (ma < 0) return CC_INVALID;
    if (!source_ok_locked(now)) {
        return usb_locked(now) == D1_USB_SUSPENDED ? SUSPEND : USB_UNKNOWN;
    }
    if (energized(s.state) && (ma != s.grant_ma || (s.last.r9 & CC_DIR) != s.grant_dir)) {
        return CC_CHANGED;
    }
    if (s.last.ma != ma) return CC_INVALID;
    if (!fresh(now, s.last.ina_at)) return INA_INVALID;
    if (s.state == OFF) {
        if (s.last.mv > DISCHARGED_MV) return NOT_DISCHARGED;
        if (s.last.ua < REVERSE_LIMIT_UA || s.last.ua >= DARK_LIMIT_UA) return CURRENT_FAULT;
    }
    return NONE;
}

static reason_t check_locked(int64_t now)
{
    reason_t why = supply_locked(now);
    return why == NONE && !MANUAL_POWER_ALLOWED ? UNAUTHORIZED : why;
}

static void bus_failure(reason_t cause)
{
    // Revoke on the first failed transfer, before other bus operations.
    portENTER_CRITICAL(&mux);
    if ((s.state != OFF || s.usb_paused || s.storage_stopped) && s.state != FAULT)
        revoke_locked(cause, esp_timer_get_time());
    if (cause == INA_INVALID) {
        s.last.ina_at = 0;
    } else {
        s.pending_ma = -1;
        s.last.ma = -1;
        s.last.cc_at = 0;
    }
    portEXIT_CRITICAL(&mux);
}

static bool read_u7(uint8_t reg, uint8_t *out, size_t n)
{
    // TI section 7.4 specifies a STOP after setting the starting sub-address.
    // Only the power task touches this bus. U7 auto-increments on ACK.
    return i2c_master_transmit(u7, &reg, 1, XFER_MS) == ESP_OK
        && i2c_master_receive(u7, out, n, XFER_MS) == ESP_OK;
}

static bool u7_identity(void)
{
    static const uint8_t id[] = {'0','2','3','B','S','U','T',0}; // 0x00..0x07
    uint8_t b[sizeof(id)];
    if (i2c_master_probe(bus, U7_ADDR, XFER_MS) != ESP_OK || !read_u7(0, b, sizeof(b))) return false;
    for (size_t i = 0; i < sizeof(id); ++i) if (b[i] != id[i]) return false;
    return true;
}

static bool read_cc(sample_t *a)
{
    uint8_t before, pair[2];
    if (!read_u7(9, &before, 1)) return false;
    if ((before & CC_IRQ) || cc_low()) {
        // TI TUSB320LAI table 9: W1C bit 4, preserve only RW fields 2:0.
        bus_failure(CC_CHANGED);
        const uint8_t ack[] = {9, (before & 7) | CC_IRQ};
        if (!(before & CC_IRQ) || i2c_master_transmit(u7, ack, sizeof(ack), XFER_MS) != ESP_OK
            || !read_u7(9, &before, 1) || (before & CC_IRQ) || cc_low()) {
            return false;
        }
        // Do not reuse data from this transaction for a supply grant.
        return false;
    }
    if (!read_u7(8, pair, 2) || pair[1] != before || cc_low()) return false;
    a->r8 = pair[0];
    a->r9 = pair[1];
    a->cc_at = esp_timer_get_time();
    return true;
}

static bool trigger_ina(void)
{
    const uint8_t trigger[] = {0, INA_CFG >> 8, INA_CFG & 255};
    return i2c_master_transmit(u10, trigger, sizeof(trigger), XFER_MS) == ESP_OK;
}

static bool read_u10(uint8_t reg, uint8_t out[2])
{
    return i2c_master_transmit_receive(u10, &reg, 1, out, 2, XFER_MS) == ESP_OK;
}

static bool read_ina(sample_t *a, int64_t triggered)
{
    uint8_t cfg[2], v[2], sh[2];
    // Start a new single-shot conversion each cycle. Never count an old
    // free-running reading twice. Reset, timeout, not-ready and overflow fail.
    if (!read_u10(0, cfg) || (cfg[0] << 8 | cfg[1]) != INA_CFG
        || !read_u10(2, v) || (v[1] & 3) != 2
        || !read_u10(1, sh) || !fresh(esp_timer_get_time(), triggered)) {
        return false;
    }
    int raw = (int16_t)(sh[0] << 8 | sh[1]);
    if (raw <= -8000 || raw >= 8000) return false;
    a->mv = ((v[0] << 8 | v[1]) >> 3) * 4;
    a->ua = raw * 200;  // signed 10 uV/LSB across R41 = 50 milliohm
    a->ina_at = triggered; // conservative age includes conversion and I2C
    return true;
}

static bool drained_locked(int64_t now)
{
    return !s.cleanup && !s.scan_bad && !fb() && s.last.fb == 0 && fresh(now, s.last.ina_at)
        && s.last.ina_at - s.since >= DRAIN_US && s.last.mv <= DISCHARGED_MV
        && s.last.ua > -DARK_LIMIT_UA && s.last.ua < DARK_LIMIT_UA;
}

static void advance_locked(int64_t now, bool running)
{
    sample_t *a = &s.last;
    int64_t dt = now - s.since;
    if (s.state == FAULT) return;
    if (s.storage_stopped && (!pg() || !a->pg || cc_low() ||
        advertised(a->r8,a->r9)!=s.grant_ma || (a->r9&CC_DIR)!=s.grant_dir)) {
        revoke_locked(!pg() || !a->pg ? PG_LOW : CC_CHANGED,now);
        return;
    }
    if (s.usb_paused) {
        // Continue sampling even with USB asleep. A changed supply invalidates
        // this session even if CC or PG subsequently recover.
        // Snapshot post-cut samples only. All three outputs stay inhibited
        // throughout DRAIN. Its first conversion can predate the cutoff.
        if (s.state==DRAIN && a->ina_at>=s.since) {
            if (a->ua<s.drain_min_ua) {
                s.drain_min_ua=a->ua;
                s.drain_min_ms=(int)((a->ina_at-s.since)/1000);
                s.drain_min_mv=a->mv;
            }
            if (a->ua>s.drain_max_ua) s.drain_max_ua=a->ua;
            s.drain_end_mv=a->mv;
            s.drain_end_ua=a->ua;
        }
        reason_t why=NONE;
        if (!pg() || !a->pg) why=PG_LOW;
        else if (cc_low() || !fresh(now,a->cc_at) || advertised(a->r8,a->r9)!=s.grant_ma ||
                 (a->r9&CC_DIR)!=s.grant_dir) why=CC_CHANGED;
        else if (!fresh(now,a->ina_at)) why=INA_INVALID;
        else if (a->mv>RAIL_MAX_MV) why=RAIL_LOST;
        // The off-state shunt may read negative while the downstream
        // capacitance discharges. Never apply that interpretation while
        // a switch is on. Enforce both absolute limits immediately, then
        // the normal reverse threshold after 100 ms with all gates down.
        else if (a->ua<=-RUN_LIMIT_UA || a->ua>=RUN_LIMIT_UA) why=CURRENT_FAULT;
        else if (a->ua<REVERSE_LIMIT_UA && (s.state!=DRAIN || dt>=100000 ||
                 a->ina_at<s.since || a->fb || fb())) why=CURRENT_FAULT;
        else if (s.state==OFF && a->mv>DISCHARGED_MV) why=NOT_DISCHARGED;
        else if (s.state==OFF && a->ua>=DARK_LIMIT_UA) why=CURRENT_FAULT;
        if (why!=NONE) {revoke_locked(why,now);return;}
    }
    if (s.state == DRAIN) {
        if (drained_locked(now)) {
            REG_WRITE(GPIO_OUT1_W1TC_REG, 1u << (D1_GPIO_LED_IN_EN - 32));
            s.state = OFF;
        } else if (dt >= DRAIN_LIMIT_US) {
            revoke_locked(DRAIN_TIMEOUT, now);
        }
        return;
    }
    if (!armed(s.state) && a->fb) {
        revoke_locked(ARM_STUCK, now);
        return;
    }
    if (s.state == OFF) return;
    reason_t why = check_locked(now);
    if (why != NONE) {
        revoke_locked(why, now);
        return;
    }
    bool dark = s.state == DARK || s.state == ARM_WAIT || s.state == INPUT;
    if (a->ua < REVERSE_LIMIT_UA || a->ua >= (dark ? DARK_LIMIT_UA : RUN_LIMIT_UA)) {
        revoke_locked(CURRENT_FAULT, now);
        return;
    }
    if (a->mv > RAIL_MAX_MV || (s.state >= DARK && a->mv < RAIL_MIN_MV)) {
        revoke_locked(RAIL_LOST, now);
        return;
    }
    switch (s.state) {
    case INPUT:
        if (dt >= INPUT_LIMIT_US) {
            revoke_locked(INPUT_TIMEOUT, now);
        } else if (a->mv > DISCHARGED_MV) {
            revoke_locked(NOT_DISCHARGED, now);
        } else if (dt >= INPUT_WAIT_US) {
            // A delay only. VIN_OK has no MCU pin.
            REG_WRITE(GPIO_OUT_W1TS_REG, 1u << D1_GPIO_LED_PWR_EN);
            s.state = RAMP;
            s.since = now;
        }
        break;
    case RAMP:
        if (dt >= RAMP_LIMIT_US) {
            revoke_locked(RAMP_TIMEOUT, now);
        } else if (a->ina_at > s.since && a->mv >= RAIL_MIN_MV && a->ua < DARK_LIMIT_UA) {
            s.state = DARK;
            s.since = now;
        }
        break;
    case DARK:
        if (a->ina_at - s.since >= DARK_US && !fb()) {
            s.state = ARM_WAIT;
            s.since = now;
            REG_WRITE(GPIO_OUT1_W1TS_REG, 1u << (D1_GPIO_DISPLAY_ARM - 32));
        }
        break;
    case ARM_WAIT:
        if (dt >= ARM_LIMIT_US) revoke_locked(ARM_TIMEOUT, now);
        break;
    case READY:
        if (!a->fb || !fb()) revoke_locked(ARM_LOST, now);
        else if (!running) revoke_locked(SCAN_STOPPED, now);
        // Independent of USB replies. A fresh request is needed after shutdown.
        else if (now >= s.bench_deadline) revoke_locked(NONE, now);
        break;
    default:
        break;
    }
}

static void supervise(sample_t *a, uint32_t epoch)
{
    bool running = d1_scan_running();
    portENTER_CRITICAL(&mux);
    int64_t now = esp_timer_get_time();
    a->at = now;
    a->pg = pg();
    a->fb = fb();
    if (energized(s.state) && !fresh(now, s.last.ina_at)) revoke_locked(INA_INVALID, now);
    int ma = advertised(a->r8, a->r9);
    int dir = a->r9 & CC_DIR;
    bool valid = epoch == s.epoch && ma >= 0 && a->pg && !cc_low()
        && source_ok_locked(now) && fresh(now, a->cc_at);
    a->ma = valid && s.pending_ma == ma && s.pending_dir == dir
        && fresh(now, s.last.cc_at) ? ma : -1;
    s.pending_ma = valid ? ma : -1;
    s.pending_dir = dir;
    s.last = *a;
    if (fresh(now, a->ina_at) && a->ua > s.peak_ua) s.peak_ua = a->ua;
    advance_locked(now, running);
    bool start = s.state == ARM_WAIT && a->fb && fb() && a->ina_at > s.since
        && a->cc_at > s.since && !s.cleanup;
    portEXIT_CRITICAL(&mux);

    if (start) {
        // Interrupts remain enabled during the SPI prefetch. An intervening
        // shutdown already forced U13 dark and cannot be undone here.
        bool started = d1_scan_start() == ESP_OK && d1_scan_running();
        portENTER_CRITICAL(&mux);
        now = esp_timer_get_time();
        if (s.state == ARM_WAIT) {
            reason_t why = check_locked(now);
            if (why != NONE) revoke_locked(why, now);
            else if (!fb()) revoke_locked(ARM_LOST, now);
            else if (!started) revoke_locked(SCAN_STOPPED, now);
            else if (now - s.since >= ARM_LIMIT_US) revoke_locked(ARM_TIMEOUT, now);
            else s.state = READY;
        }
        portEXIT_CRITICAL(&mux);
    }
}

static void power_task(void *arg)
{
    (void)arg;
    bool identified = false;
    int64_t triggered = 0, cc_retry = 0, ina_retry = 0;
    TickType_t next = xTaskGetTickCount();
    for (;;) {
        portENTER_CRITICAL(&mux);
        bool cleanup = s.cleanup;
        uint32_t epoch = s.epoch;
        portEXIT_CRITICAL(&mux);
        if (cleanup) {
            d1_scan_stop(); // task-only cleanup and latch zero
            d1_scan_stats_t stats;
            d1_scan_get_stats(&stats);
            portENTER_CRITICAL(&mux);
            if (stats.running || stats.faulted) {
                s.scan_bad = true; // failed latch-zero requires a clean reboot
                revoke_locked(SCAN_STOPPED, esp_timer_get_time());
            }
            s.cleanup = false;
            portEXIT_CRITICAL(&mux);
        }

        sample_t a = {.r8 = -1, .r9 = -1, .ma = -1};
        int64_t now = esp_timer_get_time();
        if (now >= cc_retry) {
            if (!identified) identified = u7_identity();
            if (!identified || !read_cc(&a)) {
                bus_failure(CC_UNKNOWN);
                identified = false;
                cc_retry = now + 50000;  // diagnostics only, no automatic restart
            } else {
                portENTER_CRITICAL(&mux);
                if (energized(s.state) && (advertised(a.r8, a.r9) != s.grant_ma
                                         || (a.r9 & CC_DIR) != s.grant_dir)) {
                    revoke_locked(CC_CHANGED, esp_timer_get_time());
                }
                portEXIT_CRITICAL(&mux);
            }
        }
        if (triggered && !read_ina(&a, triggered)) {
            bus_failure(INA_INVALID);
            ina_retry = now + 50000;
        }
        supervise(&a, epoch);
        if (now >= ina_retry && (triggered || i2c_master_probe(bus, U10_ADDR, XFER_MS) == ESP_OK)
            && trigger_ina()) {
            triggered = esp_timer_get_time();
        } else {
            triggered = 0;
            if (now >= ina_retry) {
                bus_failure(INA_INVALID);
                ina_retry = now + 50000;
            }
        }
        // Never catch up with a burst of consecutive reads of the same sample.
        if (xTaskDelayUntil(&next, pdMS_TO_TICKS(POLL_MS)) == pdFALSE) {
            vTaskDelay(pdMS_TO_TICKS(2));
            next = xTaskGetTickCount();
        }
    }
}

static esp_err_t add_device(uint8_t address, i2c_master_dev_handle_t *dev)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 100000,
    };
    return i2c_master_bus_add_device(bus, &cfg, dev);
}

esp_err_t d1_power_init(void)
{
    if (bus) return ESP_ERR_INVALID_STATE;
    const gpio_config_t outputs = {
        .pin_bit_mask = (1ULL << D1_GPIO_LED_IN_EN) | (1ULL << D1_GPIO_LED_PWR_EN)
                      | (1ULL << D1_GPIO_DISPLAY_ARM),
        .mode = GPIO_MODE_OUTPUT,
    };
    REG_WRITE(GPIO_OUT1_W1TC_REG, (1u << (D1_GPIO_DISPLAY_ARM - 32))
                                | (1u << (D1_GPIO_LED_IN_EN - 32)));
    REG_WRITE(GPIO_OUT_W1TC_REG, 1u << D1_GPIO_LED_PWR_EN);
    esp_err_t err = gpio_config(&outputs);
    if (err != ESP_OK) return err;
    const gpio_config_t inputs = {
        .pin_bit_mask = (1ULL << D1_GPIO_ARM_FB) | (1ULL << D1_GPIO_PWR_PG)
                      | (1ULL << D1_GPIO_CC_INT_N),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    if ((err = gpio_config(&inputs)) != ESP_OK) return err;
    if ((err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM)) != ESP_OK) return err;
    const int pins[] = {D1_GPIO_ARM_FB, D1_GPIO_PWR_PG, D1_GPIO_CC_INT_N};
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        err = gpio_isr_handler_add(pins[i], edge, (void *)(intptr_t)pins[i]);
        if (err != ESP_OK) return err;
    }
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = D1_GPIO_I2C_SDA, .scl_io_num = D1_GPIO_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    if ((err = i2c_new_master_bus(&cfg, &bus)) != ESP_OK) return err;
    if ((err = add_device(U7_ADDR, &u7)) != ESP_OK) return err;
    if ((err = add_device(U10_ADDR, &u10)) != ESP_OK) return err;
    // Keep 5 ms I2C supervision schedulable during Wi-Fi association on CPU0.
    if (xTaskCreatePinnedToCore(power_task, "d1_power", 4096, NULL, configMAX_PRIORITIES-1, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&mux);
    s.initialized = true;
    portEXIT_CRITICAL(&mux);
    return ESP_OK;
}

void d1_power_get_status(d1_power_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&mux);
    int64_t now = esp_timer_get_time();
    sample_t a = s.last;
    phase_t state = s.state;
    reason_t supply = supply_locked(now);
    reason_t why = supply == NONE && !MANUAL_POWER_ALLOWED ? UNAUTHORIZED : supply;
    int live_pg = s.initialized ? pg() : -1;
    int live_fb = s.initialized ? fb() : -1;
    bool cc_ok = fresh(now, a.cc_at);
    bool ina_ok = fresh(now, a.ina_at);
    bool ready = state == READY && live_fb == 1 && why == NONE && d1_scan_running();
    bool idle_ok = state == OFF && supply == NONE && drained_locked(now) && wake_ok_locked(now);
    if (state == READY && !live_fb) why = ARM_LOST;
    if (state == READY && !ready && why == NONE) why = SCAN_STOPPED;
    d1_power_status_t p = {
        .drain_min_ua=s.drain_min_ua, .drain_max_ua=s.drain_max_ua,
        .drain_min_ms=s.drain_min_ms, .drain_min_mv=s.drain_min_mv,
        .drain_end_mv=s.drain_end_mv, .drain_end_ua=s.drain_end_ua,
        .usb_paused=s.usb_paused, .usb_pauses=s.usb_pauses,
        .power_state = phases[state], .reason = reasons[why],
        .ledpwr = ready, .led_in_en = energized(state) || (state == DRAIN && !s.usb_paused),
        .led_pwr_en = state >= RAMP && state <= READY, .display_arm = armed(state),
        .fault_latched = state == FAULT, .ina219 = ina_ok, .wifi_allowed = ready || idle_ok ||
            (energized(state) && state != READY && why == NONE) ||
            (state==DRAIN && !s.usb_paused && live_pg==1 && !cc_low() && source_ok_locked(now) &&
             cc_ok && ina_ok && advertised(a.r8,a.r9)==s.grant_ma && (a.r9 & CC_DIR)==s.grant_dir),
        .greeting_allowed = idle_ok && MANUAL_POWER_ALLOWED && !s.session && !s.seq,
        .sample_time_us = ina_ok ? a.ina_at : -1, .power_session = s.session,
        .usb_state = usb_locked(now), .pwr_pg = live_pg, .arm_fb = live_fb,
        .attached_snk = cc_ok ? (a.r9 >> 6) == 2 : -1,
        .reg08 = cc_ok ? a.r8 : -1, .reg09 = cc_ok ? a.r9 : -1,
        .cc_ma = cc_ok && live_pg == 1 && !cc_low() && source_ok_locked(now) ? a.ma : -1,
        .arm_fall_count = s.falls, .fault_count = s.seq,
    };
    portEXIT_CRITICAL(&mux);

    int ma = cc_ok ? advertised(a.r8, a.r9) : -1;
    p.usb_current = ma == 3000 ? "3A" : ma == 1500 ? "1.5A" : ma == 0 ? "default"
                  : ma == -2 ? "accessory" : "unknown";
    p.cc_age_ms = cc_ok ? (int)((now - a.cc_at) / 1000) : -1;
    p.sample_age_ms = ina_ok ? (int)((now - a.ina_at) / 1000) : -1;
    p.v_led_mv = ina_ok ? a.mv : -1;
    p.i_led_ua = ina_ok ? a.ua : 0;
    p.p_mw = ina_ok ? (int)((int64_t)a.mv * a.ua / 1000000) : 0;
    *out = p;
}

bool d1_power_wifi_allowed(void)
{
    d1_power_status_t p;
    d1_power_get_status(&p);
    return p.wifi_allowed;
}

bool d1_power_ota_allowed(void)
{
    d1_power_status_t p;
    d1_power_get_status(&p);
    return !p.usb_paused && p.usb_state==D1_USB_ACTIVE && p.wifi_allowed && !p.led_in_en && !p.led_pwr_en && !p.display_arm && p.arm_fb == 0;
}

int d1_power_take_peak_ua(void)
{
    portENTER_CRITICAL(&mux);
    int ua = fresh(esp_timer_get_time(), s.last.ina_at) ? s.peak_ua : -1;
    s.peak_ua = -1;
    portEXIT_CRITICAL(&mux);
    return ua;
}

bool d1_power_next_fault(uint32_t after_seq, d1_power_fault_t *out)
{
    if (!out) return false;
    portENTER_CRITICAL(&mux);
    if (after_seq >= s.seq) {
        portEXIT_CRITICAL(&mux);
        return false;
    }
    uint32_t index = s.seq - after_seq > HISTORY ? s.seq - HISTORY : after_seq;
    incident_t e = s.events[index % HISTORY];
    portEXIT_CRITICAL(&mux);
    *out = (d1_power_fault_t){
        .seq = index + 1, .arm_fall_count = e.falls,
        .time_ms = e.at / 1000, .sample_ms = e.sampled ? e.sampled / 1000 : -1,
        .prior_state = phases[e.prior], .reason = reasons[e.cause],
        .sample_pg = e.pg, .sample_arm_fb = e.fb, .sample_cc_ma = e.ma,
    };
    return true;
}

esp_err_t d1_power_reset(void)
{
    portENTER_CRITICAL(&mux);
    bool reset = s.state == FAULT && drained_locked(esp_timer_get_time());
    if (reset) {
        s.state = OFF;
        s.cause = NONE;
        s.pending_ma = -1;
        s.last.ma = -1;
        s.epoch++;
    }
    portEXIT_CRITICAL(&mux);
    return reset ? ESP_OK : ESP_ERR_INVALID_STATE;
}

// Only the supervised display session can renew. Cannot restart an expired session.
bool d1_power_keep_greeting(uint32_t session)
{
    portENTER_CRITICAL(&mux);
    int64_t now=esp_timer_get_time();
    bool keep=s.state==READY && fb() && session==s.session &&
        now<s.bench_deadline && check_locked(now)==NONE;
    if (keep) s.bench_deadline=now+2000000LL;
    portEXIT_CRITICAL(&mux);
    return keep;
}

static esp_err_t request_rails(bool on, bool fixed, d1_usb_state_t expected, uint32_t resume)
{
    portENTER_CRITICAL(&mux);
    int64_t now = esp_timer_get_time();
    if (!s.initialized) {
        portEXIT_CRITICAL(&mux);
        return ESP_ERR_INVALID_STATE;
    }
    if (!on) {
        if (fixed) {
            // Validate and stop atomically. If USB already vetoed READY,
            // leave its retained pause intact for the control task.
            bool test=now<s.test_storage_until;
            s.test_storage_until=0;
            if (!resume || s.session!=resume || !managed_ready_locked(now)) {
                portEXIT_CRITICAL(&mux);
                return ESP_ERR_INVALID_STATE;
            }
            revoke_locked(NONE,now);
            s.storage_stopped=true;
            if (test) {
                s.test_veto_at=now+60000;
                s.test_veto_until=s.test_veto_at+1000000;
            }
        } else {
            // Even an idempotent OFF cancels both kinds of retained grant.
            s.storage_stopped=s.usb_paused=false;
            s.test_storage_until=s.test_veto_until=0;
            revoke_locked(NONE, now);
        }
    } else {
        if (((s.usb_paused || s.storage_stopped) && (!fixed || !resume || !wake_ok_locked(now))) ||
            (resume && !s.usb_paused && !s.storage_stopped) ||
            usb_locked(now)!=expected || (!fixed && expected!=D1_USB_ACTIVE) ||
            (fixed && (s.session!=resume || s.seq || !drained_locked(now))) ||
            (resume && (expected!=s.grant_source || s.last.ma!=s.grant_ma ||
                        (s.last.r9 & CC_DIR)!=s.grant_dir)) ||
            s.state != OFF || s.cleanup || !MANUAL_POWER_ALLOWED || check_locked(now) != NONE
            || fb() || s.last.fb != 0) {
            portEXIT_CRITICAL(&mux);
            return ESP_ERR_INVALID_STATE;
        }
        s.managed=fixed;
        s.storage_stopped=s.usb_paused=false;
        s.grant_source = expected;
        s.grant_ma = s.last.ma;
        s.grant_dir = s.last.r9 & CC_DIR;
        s.bench_deadline = now + 12000000LL;
        s.state = INPUT;
        s.since = now;
        s.session++;
        REG_WRITE(GPIO_OUT1_W1TS_REG, 1u << (D1_GPIO_LED_IN_EN - 32));
    }
    uint32_t session = s.session, initial_faults = s.seq;
    portEXIT_CRITICAL(&mux);

    // A second task can always cancel. No pending request survives a failure.
    int64_t deadline = now + 1500000;
    for (;;) {
        portENTER_CRITICAL(&mux);
        now = esp_timer_get_time();
        bool success = on ? s.state == READY && fb() && check_locked(now) == NONE
                          : s.state == OFF || s.state == FAULT;
        // An already dark fault is idempotent. A *new* fault during OFF
        // means forced cutoff, not a successful discharge check.
        bool cancelled = session != s.session || (on && !energized(s.state))
                      || (!on && fixed && !s.storage_stopped && !s.usb_paused)
                      || (!on && s.seq != initial_faults);
        bool timeout = now >= deadline && !cancelled && !success;
        if (timeout) revoke_locked(COMMAND_TIMEOUT, now);
        portEXIT_CRITICAL(&mux);
        if (cancelled) return ESP_ERR_INVALID_STATE;
        if (timeout) return ESP_ERR_TIMEOUT;
        if (success) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

esp_err_t d1_power_request(bool on)
{
    return request_rails(on,false,D1_USB_ACTIVE,0);
}

esp_err_t d1_power_storage_stop(uint32_t session)
{
    return request_rails(false,true,D1_USB_UNKNOWN,session);
}

esp_err_t d1_power_start_greeting(d1_usb_state_t expected)
{
    if (expected!=D1_USB_ACTIVE && expected!=D1_USB_POWER_ONLY) return ESP_ERR_INVALID_STATE;
    return request_rails(true,true,expected,0);
}

// Called under the command lock after a retained storage stop or USB pause.
// A stale token, changed supply, or any recorded fault forbids it.
esp_err_t d1_power_resume_screen(d1_usb_state_t source, uint32_t previous)
{
    if (!previous || (source!=D1_USB_ACTIVE && source!=D1_USB_POWER_ONLY)) return ESP_ERR_INVALID_STATE;
    return request_rails(true,true,source,previous);
}
