// D1, ESP32-S3 only. The power supervisor owns all supply, ARM and fault pins.
// Timer and SPI initialization happen on CPU1. Only tasks use the SPI API.
#include "d1_scan.h"
#include "board_pins.h"

#include <string.h>
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || CONFIG_FREERTOS_UNICORE
#error "D1 scanning requires a dual-core ESP32-S3"
#endif

enum {
    ROWS = 16, STRIDE = 6, FRAME = ROWS * STRIDE, TICKS_US = 10,
    TIMER_HZ = 1000000 * TICKS_US, NORMAL_HZ = 10000000, LA_HZ = 2000000,
    GUARD = 4 * TICKS_US, DEADLINE_MARGIN = 10 * TICKS_US,
    MAX_LEVEL = 8, BINS = 128, STALE_US = 3000,
};
#define PIN(n) (1U << D1_GPIO_##n)
#define HIGH_PIN(n) (1U << (D1_GPIO_##n - 32))
#define ADDR_BITS (PIN(ROW_A0) | PIN(ROW_A1) | PIN(ROW_A2) | PIN(ROW_A3))
#define DISPLAY_BITS (PIN(COL_OE_N) | PIN(ROW_BLANK) | PIN(COL_LE) | ADDR_BITS | \
                      PIN(DBG_TRIG) | PIN(DBG_ISR) | PIN(DBG_MARK))
#define HIGH(bits) REG_WRITE(GPIO_OUT_W1TS_REG, (bits))
#define LOW(bits)  REG_WRITE(GPIO_OUT_W1TC_REG, (bits))
_Static_assert(D1_GPIO_ROW_A0 == 4 && ADDR_BITS == 0xf0, "Check D1 address pins");
_Static_assert(FRAME == 96, "D1 frame size");

typedef struct {
    uint64_t row_sum, spi_sum;
    uint32_t row_samples, spi_samples, row_min, row_max, spi_max, max_jitter;
    uint32_t histogram[BINS];
    uint32_t frames, missed, swaps, clipped;
} counters_t;

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t bus_mutex, boot_done;
static TaskHandle_t worker;
static spi_device_handle_t spi;
static gptimer_handle_t timer;
static esp_err_t boot_result;
static uint32_t cut;  // lock-free revocation signal, even when the other core owns lock
enum { MARK_SWAP, MARK_RENDER, MARK_HTTPD, MARK_CONSOLE, MARK_OFF };
static const char *const mark_names[] = {"swap", "render", "httpd", "console", "off"};

// Shared state, including both frames, stays in internal RAM. No PSRAM access
// or flash constants in the alarm path.
static DRAM_ATTR struct {
    uint8_t frame[2][FRAME];
    uint8_t front, read_slot, row, level, misses;
    bool boot_attempted, initialized, running, fault, pending, frozen, loaded, off_phase;
    uint32_t hz, period, spi_hz;
    uint32_t next_ticket, committed_ticket, pending_id, committed_id;
    uint8_t mark;
    uint16_t activity[MARK_OFF];
    uint64_t next_row, last_count;
    int64_t heartbeat_us;
    counters_t stats;
} s = { .hz = 200, .period = TIMER_HZ / (ROWS * 200), .spi_hz = NORMAL_HZ };

static inline __attribute__((always_inline)) void blank(void)
{
    HIGH(PIN(COL_OE_N));
    HIGH(PIN(ROW_BLANK));
}

static inline __attribute__((always_inline)) bool permitted(void)
{
    const uint32_t in = HIGH_PIN(PWR_PG) | HIGH_PIN(ARM_FB);
    const uint32_t out = HIGH_PIN(LED_IN_EN) | HIGH_PIN(DISPLAY_ARM);
    return !__atomic_load_n(&cut, __ATOMIC_ACQUIRE) &&
           (REG_READ(GPIO_IN1_REG) & in) == in &&
           (REG_READ(GPIO_OUT1_REG) & out) == out &&
           (REG_READ(GPIO_OUT_REG) & PIN(LED_PWR_EN)) != 0;
}

static void IRAM_ATTR inhibit_locked(void)
{
    blank();
    s.fault = true;
    s.running = false;
    s.level = 0;
}

void IRAM_ATTR d1_scan_emergency_blank(void)
{
    __atomic_store_n(&cut, 1U, __ATOMIC_RELEASE);
    blank();
    portENTER_CRITICAL_SAFE(&lock);
    inhibit_locked();
    portEXIT_CRITICAL_SAFE(&lock);
}

static inline __attribute__((always_inline)) void latch(void)
{
    HIGH(PIN(COL_LE));
    esp_rom_delay_us(1);
    LOW(PIN(COL_LE));
}

// Only commit the pending frame after row zero was completely shifted AND
// latched. At most one task owns SPI and no writes target a frozen buffer.
static void IRAM_ATTR prepare_locked(uint8_t row)
{
    s.row = row;
    s.loaded = false;
    s.frozen = (row == 0 && s.pending);
    s.read_slot = s.front ^ (uint8_t)s.frozen;
}

static bool IRAM_ATTR alarm_at(uint64_t when)
{
    const gptimer_alarm_config_t a = { .alarm_count = when };
    return gptimer_set_alarm_action(timer, &a) == ESP_OK;
}

static void IRAM_ATTR note_row(uint64_t now)
{
    counters_t *c = &s.stats;
    if (s.last_count != 0) {
        uint32_t elapsed = (uint32_t)(now - s.last_count);
        uint32_t err = elapsed > s.period ? elapsed - s.period : s.period - elapsed;
        if (!c->row_samples || elapsed < c->row_min) c->row_min = elapsed;
        if (elapsed > c->row_max) c->row_max = elapsed;
        if (err > c->max_jitter) c->max_jitter = err;
        c->row_sum += elapsed;
        c->row_samples++;
        c->histogram[err < BINS ? err : BINS-1]++;
    }
    s.last_count = now;
}

static bool IRAM_ATTR on_alarm(gptimer_handle_t t, const gptimer_alarm_event_data_t *ev, void *arg)
{
    (void)arg;
    HIGH(PIN(DBG_ISR));
    HIGH(PIN(COL_OE_N));
    BaseType_t wake = pdFALSE;
    bool notify = false;
    portENTER_CRITICAL_ISR(&lock);
    if (!s.running) {
        blank();
        goto done;
    }
    if (!permitted()) goto fail;
    // B is a one-shot OE cutoff. A always uses the original absolute grid.
    if (s.off_phase) {
        s.off_phase = false;
        if (ev->count_value + DEADLINE_MARGIN >= s.next_row || !alarm_at(s.next_row)) goto fail;
        goto done;
    }
    HIGH(PIN(ROW_BLANK));
    s.next_row = ev->alarm_value + s.period;
    if (ev->count_value + DEADLINE_MARGIN >= s.next_row) goto fail;
    if (!s.loaded) {
        // Do not strobe LE or advance address. A pending transaction may
        // finish by the next slot. Prolonged starvation needs new permission.
        s.stats.missed++;
        if (++s.misses >= 3 || !alarm_at(s.next_row)) goto fail;
        goto done;
    }
    s.misses = 0;
    // Measure intervals between actual row latches. A missed slot extends
    // that interval and must not count as a successfully displayed row.
    note_row(ev->count_value);
    esp_rom_delay_us(1);             // old gate release
    latch();                         // LE high for 1 us with SCLK idle low
    LOW(ADDR_BITS);
    HIGH((uint32_t)s.row << D1_GPIO_ROW_A0);
    const bool swap = s.frozen;
    if (s.row == 0) {
        s.stats.frames++;
        if (swap) {
            s.front = s.read_slot;
            s.pending = false;
            s.committed_ticket = s.next_ticket;
            s.committed_id = s.pending_id;
            s.stats.swaps++;
        }
    }
    esp_rom_delay_us(1);             // address dead time with both gates off
    if (!permitted()) goto fail;
    LOW(PIN(ROW_BLANK));
    const uint32_t mark = swap && s.mark == MARK_SWAP ? PIN(DBG_MARK) : 0;
    if (s.row == 0) HIGH(PIN(DBG_TRIG) | mark);
    esp_rom_delay_us(1);             // settle new row gate before enabling OE
    LOW(PIN(DBG_TRIG) | mark);

    uint64_t now;
    if (gptimer_get_raw_count(t, &now) != ESP_OK ||
        now + DEADLINE_MARGIN >= s.next_row) goto fail;
    // At 15/15 the next A interrupt is the cutoff. It always blanks OE before
    // touching LE or the row address. Arm first, fail dark on a missing deadline.
    if (s.level == 15) {
        if (!alarm_at(s.next_row) || !permitted()) goto fail;
        LOW(PIN(COL_OE_N));
    } else if (s.level) {
        uint32_t ticks = ((s.period - GUARD) * s.level + 7U) / 15U;
        const uint64_t limit = s.next_row - DEADLINE_MARGIN;
        if (now + ticks > limit) {
            ticks = (uint32_t)(limit - now);
            s.stats.clipped++;
        }
        // Arm cutoff before exposing a single pixel. Reserve time on both
        // sides of the alarm so a late callback cannot relight a stale row.
        if (ticks > 2 * TICKS_US) {
            if (!alarm_at(now + ticks)) goto fail;
            s.off_phase = true;
            if (!permitted()) goto fail;
            LOW(PIN(COL_OE_N));
        }
    }
    if (s.level != 15 && !s.off_phase && !alarm_at(s.next_row)) goto fail;
    s.heartbeat_us = esp_timer_get_time();
    prepare_locked((s.row + 1U) & 15U);
    notify = true;
    goto done;
fail:
    inhibit_locked();
done:
    portEXIT_CRITICAL_ISR(&lock);
    if (notify) vTaskNotifyGiveFromISR(worker, &wake);
    LOW(PIN(DBG_ISR));
    return wake == pdTRUE;
}

// 8-byte backing avoids partial-word reads at the end of a six-byte row.
static esp_err_t shift(const uint8_t *payload, unsigned bits, uint32_t hz)
{
    uint32_t tx[2] = {0};
    memcpy(tx, payload, (bits + 7) / 8);
    spi_transaction_t tr = { .length = bits, .tx_buffer = tx, .override_freq_hz = hz };
    return spi_device_polling_transmit(spi, &tr);
}

static esp_err_t clear_columns(void)
{
    const uint8_t zeros[STRIDE] = {0};
    blank();
    LOW(ADDR_BITS | PIN(COL_LE));
    esp_err_t rc = shift(zeros, 48, NORMAL_HZ);
    if (rc == ESP_OK) latch();
    return rc;
}

static esp_err_t configure_red(void)
{
    // SPI mode 0, MSB first. 44 low-LE clocks then the four remaining bits
    // (high nibble of B0) under LE. U3.SDO is not routed for readback.
    const uint8_t red[] = {0x7d, 0x6b, 0x7d, 0x6b, 0x7d, 0x6b};
    const uint8_t last = (uint8_t)(red[5] << 4);
    blank();
    LOW(PIN(COL_LE));
    esp_err_t rc = shift(red, 44, NORMAL_HZ);
    if (rc != ESP_OK) return rc;
    HIGH(PIN(COL_LE));
    rc = shift(&last, 4, NORMAL_HZ);
    LOW(PIN(COL_LE));
    return rc == ESP_OK ? clear_columns() : rc;
}

static bool requests_low(void)
{
    return !(REG_READ(GPIO_OUT1_REG) & (HIGH_PIN(LED_IN_EN) | HIGH_PIN(DISPLAY_ARM))) &&
           !(REG_READ(GPIO_OUT_REG) & PIN(LED_PWR_EN)) &&
           !(REG_READ(GPIO_IN1_REG) & HIGH_PIN(ARM_FB));
}

static esp_err_t init_hardware(void)
{
    blank();
    LOW(DISPLAY_BITS & ~(PIN(COL_OE_N) | PIN(ROW_BLANK)));
    const gpio_config_t output = {
        .pin_bit_mask = DISPLAY_BITS, .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t rc = gpio_config(&output);
    if (rc != ESP_OK) return rc;
    blank();
    if (!requests_low()) return ESP_ERR_INVALID_STATE;
    const spi_bus_config_t bus = {
        .mosi_io_num = D1_GPIO_SPI_SDI, .sclk_io_num = D1_GPIO_SPI_CLK,
        .miso_io_num = -1, .quadwp_io_num = -1, .quadhd_io_num = -1,
        .data4_io_num = -1, .data5_io_num = -1, .data6_io_num = -1, .data7_io_num = -1,
        .max_transfer_sz = 8,
    };
    const spi_device_interface_config_t dev = {
        .mode = 0, .clock_speed_hz = NORMAL_HZ, .spics_io_num = -1, .queue_size = 1,
    };
    rc = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
    if (rc != ESP_OK) return rc;
    rc = spi_bus_add_device(SPI2_HOST, &dev, &spi);
    if (rc != ESP_OK) return rc;
    int khz = 0;
    rc = spi_device_get_actual_freq(spi, &khz);
    if (rc != ESP_OK || khz != NORMAL_HZ / 1000) return ESP_ERR_INVALID_STATE;
    rc = configure_red();
    if (rc != ESP_OK) return rc;
    const gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP,
        .resolution_hz = TIMER_HZ, .intr_priority = 2,
    };
    const gptimer_event_callbacks_t cb = { .on_alarm = on_alarm };
    rc = gptimer_new_timer(&cfg, &timer);
    if (rc != ESP_OK) return rc;
    uint32_t rate = 0;
    rc = gptimer_get_resolution(timer, &rate);
    if (rc != ESP_OK || rate != TIMER_HZ) return ESP_ERR_INVALID_STATE;
    rc = gptimer_register_event_callbacks(timer, &cb, NULL);
    if (rc != ESP_OK) return rc;
    return gptimer_enable(timer);
}

static void send_next(void)
{
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    portENTER_CRITICAL(&lock);
    if (s.running && !permitted()) inhibit_locked();
    bool needed = s.running && !s.loaded;
    const uint8_t *row = s.frame[s.read_slot] + s.row * STRIDE;
    uint32_t hz = s.spi_hz;
    portEXIT_CRITICAL(&lock);
    if (needed) {
        int64_t begin = esp_timer_get_time();
        esp_err_t rc = shift(row, 48, hz);
        uint32_t us = (uint32_t)(esp_timer_get_time() - begin);
        portENTER_CRITICAL(&lock);
        if (s.running) {
            if (rc == ESP_OK && permitted()) {
                s.loaded = true;
                s.stats.spi_sum += us;
                s.stats.spi_samples++;
                if (us > s.stats.spi_max) s.stats.spi_max = us;
            } else {
                inhibit_locked();
            }
        }
        portEXIT_CRITICAL(&lock);
    }
    xSemaphoreGive(bus_mutex);
}

static void scan_task(void *arg)
{
    (void)arg;
    boot_result = init_hardware();
    xSemaphoreGive(boot_done);
    if (boot_result != ESP_OK) {
        vTaskDelete(NULL);
        return;
    }
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        send_next();
    }
}

esp_err_t d1_scan_init(void)
{
    // Only the caller can accept a successful boot. A late worker completion
    // after timeout cannot publish ready, even if stop() is called for cleanup.
    portENTER_CRITICAL(&lock);
    if (s.boot_attempted) {
        portEXIT_CRITICAL(&lock);
        return ESP_ERR_INVALID_STATE;
    }
    s.boot_attempted = true;
    blank();
    portEXIT_CRITICAL(&lock);
    bus_mutex = xSemaphoreCreateMutex();
    boot_done = xSemaphoreCreateBinary();
    esp_err_t rc = ESP_ERR_NO_MEM;
    if (bus_mutex && boot_done &&
        xTaskCreatePinnedToCore(scan_task, "disp_scan", 4096, NULL, configMAX_PRIORITIES-1,
                                &worker, 1) == pdPASS) {
        rc = xSemaphoreTake(boot_done, pdMS_TO_TICKS(2000)) == pdTRUE ?
             boot_result : ESP_ERR_TIMEOUT;
    }
    portENTER_CRITICAL(&lock);
    if (rc == ESP_OK && (s.fault || !requests_low() || __atomic_load_n(&cut, __ATOMIC_ACQUIRE))) {
        rc = ESP_ERR_INVALID_STATE;
    }
    s.initialized = rc == ESP_OK;
    if (!s.initialized) inhibit_locked();
    portEXIT_CRITICAL(&lock);
    return rc;
}

esp_err_t d1_scan_start(void)
{
    if (!bus_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(bus_mutex, pdMS_TO_TICKS(10)) != pdTRUE) return ESP_ERR_TIMEOUT;
    portENTER_CRITICAL(&lock);
    if (!s.initialized || s.running || s.fault || !permitted()) {
        portEXIT_CRITICAL(&lock);
        xSemaphoreGive(bus_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    blank();
    s.level = 0;
    s.last_count = 0;
    s.off_phase = false;
    s.misses = 0;
    prepare_locked(0);
    const uint8_t *row = s.frame[s.read_slot];
    uint32_t hz = s.spi_hz;
    portEXIT_CRITICAL(&lock);

    esp_err_t rc = shift(row, 48, hz);
    if (rc == ESP_OK) rc = gptimer_set_raw_count(timer, 0);
    portENTER_CRITICAL(&lock);
    if (rc == ESP_OK && (s.fault || !permitted())) rc = ESP_ERR_INVALID_STATE;
    if (rc == ESP_OK && !alarm_at(s.period)) rc = ESP_FAIL;
    if (rc == ESP_OK) {
        s.heartbeat_us = esp_timer_get_time();
        s.loaded = true;
        s.running = true;
        rc = gptimer_start(timer);
    }
    if (rc != ESP_OK) inhibit_locked();
    portEXIT_CRITICAL(&lock);
    xSemaphoreGive(bus_mutex);
    return rc;
}

void d1_scan_stop(void)
{
    // Inhibit first, even if a polling transfer has stalled. The worker
    // cannot promote a late completion after the stop.
    d1_scan_emergency_blank();
    if (!bus_mutex || xSemaphoreTake(bus_mutex, pdMS_TO_TICKS(10)) != pdTRUE) return;
    portENTER_CRITICAL(&lock);
    bool initialized = s.initialized;
    if (initialized) __atomic_store_n(&cut, 0U, __ATOMIC_RELEASE);
    portEXIT_CRITICAL(&lock);
    if (initialized) {
        esp_err_t rc = gptimer_stop(timer);
        if (rc == ESP_OK) rc = gptimer_set_alarm_action(timer, NULL);
        if (rc == ESP_OK) rc = clear_columns();
        portENTER_CRITICAL(&lock);
        s.loaded = s.frozen = s.off_phase = false;
        s.fault = rc != ESP_OK || __atomic_load_n(&cut, __ATOMIC_ACQUIRE);
        portEXIT_CRITICAL(&lock);
    }
    xSemaphoreGive(bus_mutex);
}

bool d1_scan_running(void)
{
    portENTER_CRITICAL(&lock);
    if (s.running && (!permitted() || esp_timer_get_time()-s.heartbeat_us > STALE_US)) {
        inhibit_locked();
    }
    bool running = s.running;
    portEXIT_CRITICAL(&lock);
    return running;
}

esp_err_t d1_scan_submit(const uint8_t frame[FRAME])
{
    return d1_scan_submit_tagged(frame, 0, NULL);
}

esp_err_t d1_scan_submit_tagged(const uint8_t frame[FRAME], uint32_t logical_id, uint32_t *ticket)
{
    if (!frame) return ESP_ERR_INVALID_ARG;
    // Avoid reading a caller's optional flash/PSRAM buffer under the ISR lock.
    uint8_t copy[FRAME];
    memcpy(copy, frame, FRAME);
    esp_err_t rc = ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&lock);
    if (s.initialized && !s.frozen) {
        memcpy(s.frame[s.front ^ 1U], copy, FRAME);
        if (++s.next_ticket == 0) ++s.next_ticket;
        s.pending_id = logical_id;
        if (ticket) *ticket = s.next_ticket;
        s.pending = true;
        rc = ESP_OK;
    }
    portEXIT_CRITICAL(&lock);
    for (unsigned i=0;i<FRAME;i++) ((volatile uint8_t *)copy)[i]=0;
    return rc;
}

uint32_t d1_scan_committed(uint32_t *logical_id)
{
    portENTER_CRITICAL(&lock);
    uint32_t id = s.committed_id, ticket = s.committed_ticket;
    portEXIT_CRITICAL(&lock);
    if (logical_id) *logical_id = id;
    return ticket;
}

esp_err_t d1_scan_set_brightness(uint8_t level)
{
    if (level > MAX_LEVEL && level != 15) return ESP_ERR_INVALID_ARG;
    esp_err_t rc = ESP_OK;
    portENTER_CRITICAL(&lock);
    if (level && (!s.running || !permitted())) {
        if (s.running) inhibit_locked();
        rc = ESP_ERR_INVALID_STATE;
    } else {
        s.level = level;
        if (level == 0) HIGH(PIN(COL_OE_N));
    }
    portEXIT_CRITICAL(&lock);
    return rc;
}

esp_err_t d1_scan_set_refresh(uint16_t hz)
{
    if (hz < 100 || hz > 400) return ESP_ERR_INVALID_ARG;
    uint32_t row_rate = ROWS * (uint32_t)hz;
    portENTER_CRITICAL(&lock);
    if (s.hz != hz) {
        s.stats.row_samples = s.stats.row_min = s.stats.row_max = s.stats.max_jitter = 0;
        s.stats.row_sum = 0;
        memset(s.stats.histogram, 0, sizeof s.stats.histogram);
        s.last_count = 0;
    }
    s.hz = hz;
    s.period = (TIMER_HZ + row_rate / 2) / row_rate;
    portEXIT_CRITICAL(&lock);
    return ESP_OK;
}

esp_err_t d1_scan_set_la(bool on)
{
    portENTER_CRITICAL(&lock);
    uint32_t hz = on ? LA_HZ : NORMAL_HZ;
    if (hz != s.spi_hz) {
        s.stats.spi_samples = s.stats.spi_max = 0;
        s.stats.spi_sum = 0;
        s.spi_hz = hz;
    }
    portEXIT_CRITICAL(&lock);
    return ESP_OK;
}

static int mark_index(const char *mode)
{
    if (mode) for (int i=0; i<=MARK_OFF; ++i) if (!strcmp(mode,mark_names[i])) return i;
    return -1;
}

static void update_mark_locked(void)
{
    if (!s.initialized) return;
    if (s.mark != MARK_SWAP && s.mark != MARK_OFF && s.activity[s.mark]) HIGH(PIN(DBG_MARK));
    else LOW(PIN(DBG_MARK));
}

const char *d1_scan_set_dbgpin(const char *mode)
{
    int i = mark_index(mode);
    if (i < 0) return "invalid dbgpin";
    portENTER_CRITICAL(&lock);
    bool ok = s.initialized;
    if (ok) {
        s.mark = (uint8_t)i;
        update_mark_locked();
    }
    portEXIT_CRITICAL(&lock);
    return ok ? NULL : "scanner unavailable";
}

const char *d1_scan_dbgpin(void)
{
    portENTER_CRITICAL(&lock);
    unsigned i = s.mark;
    portEXIT_CRITICAL(&lock);
    return mark_names[i];
}

void d1_scan_mark(const char *mode, bool active)
{
    int i = mark_index(mode);
    if (i <= MARK_SWAP || i >= MARK_OFF) return;
    portENTER_CRITICAL(&lock);
    if (active) {
        if (s.activity[i] != UINT16_MAX) ++s.activity[i];
    } else if (s.activity[i]) --s.activity[i];
    if (s.mark == i) update_mark_locked();
    portEXIT_CRITICAL(&lock);
}

void d1_scan_get_stats(d1_scan_stats_t *out)
{
    if (!out) return;
    counters_t c;
    d1_scan_stats_t r = {0};
    portENTER_CRITICAL(&lock);
    c = s.stats;
    r.refresh_hz = s.hz;
    r.spi_hz = s.spi_hz;
    r.brightness = s.level;
    r.running = s.running;
    r.faulted = s.fault;
    portEXIT_CRITICAL(&lock);
    r.frames = c.frames;
    r.missed_rows = c.missed;
    r.swaps = c.swaps;
    r.clipped_rows = c.clipped;
    if (c.row_samples) {
        r.row_us_min = (float)c.row_min / TICKS_US;
        r.row_us_avg = (float)c.row_sum / c.row_samples / TICKS_US;
        r.row_us_max = (float)c.row_max / TICKS_US;
        r.jitter_us_max = (float)c.max_jitter / TICKS_US;
        uint32_t n = 0;
        for (unsigned i=0; i<BINS; ++i) {
            n += c.histogram[i];
            if ((uint64_t)n * 100 >= (uint64_t)c.row_samples * 99) {
                // Conservatively report max when p99 lies in the overflow bin.
                r.jitter_us_p99 = (float)(i == BINS-1 ? c.max_jitter : i) / TICKS_US;
                break;
            }
        }
    }
    if (c.spi_samples) {
        r.spi_us_avg = (float)c.spi_sum / c.spi_samples;
        r.spi_us_max = (float)c.spi_max;
    }
    *out = r;
}
