#include "sdkconfig.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_reg.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "board_pins.h"
#include "version.h"
#include "d1_scan.h"
#include "d1_mailbox.h"
#include "d1_power.h"
#include "d1_source.h"
#include "d1_display.h"
#include "d1_console.h"
#include "d1_control.h"
#include "d1_store.h"
#include "d1_web.h"
#include "d1_setup.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || !CONFIG_SPIRAM_MODE_QUAD || !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#error D1 requires ESP32-S3 N8R2 quad PSRAM and the USB-Serial-JTAG console
#endif
#if CONFIG_FREERTOS_UNICORE || CONFIG_FREERTOS_HZ != 1000
#error D1 requires a 1 kHz tick and two cores
#endif
_Static_assert(D1_GPIO_ARM_FB == 35 && D1_GPIO_ROW_A3 == 7 && D1_GPIO_ROW_A0 == 4, "D1 pin map");

static void safe_outputs(void)
{
    // Preload output latches before enabling the pads. External pulls keep
    // both gates closed during ROM boot, including on application failure.
    const int low[] = {D1_GPIO_DISPLAY_ARM, D1_GPIO_LED_PWR_EN, D1_GPIO_LED_IN_EN,
        D1_GPIO_NET_LED, D1_GPIO_STATUS_LED, D1_GPIO_COL_LE, D1_GPIO_SPI_CLK,
        D1_GPIO_SPI_SDI, D1_GPIO_ROW_A0, D1_GPIO_ROW_A1, D1_GPIO_ROW_A2, D1_GPIO_ROW_A3};
    uint64_t mask = (1ULL << D1_GPIO_ROW_BLANK) | (1ULL << D1_GPIO_COL_OE_N);
    ESP_ERROR_CHECK(gpio_set_level(D1_GPIO_ROW_BLANK, 1));
    ESP_ERROR_CHECK(gpio_set_level(D1_GPIO_COL_OE_N, 1));
    for (unsigned i = 0; i < sizeof(low)/sizeof(low[0]); i++) {
        ESP_ERROR_CHECK(gpio_set_level(low[i], 0));
        mask |= 1ULL << low[i];
    }
    const gpio_config_t outputs = {.pin_bit_mask=mask, .mode=GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&outputs));
    const gpio_config_t inputs = {.pin_bit_mask=(1ULL<<D1_GPIO_ARM_FB) | (1ULL<<D1_GPIO_PWR_PG)
                                   | (1ULL<<D1_GPIO_NET_KEY_N), .mode=GPIO_MODE_INPUT};
    ESP_ERROR_CHECK(gpio_config(&inputs));
}

static unsigned sof_fresh, sof_conflicts, sof_edge;
unsigned d1_sof_edge(void){return __atomic_load_n(&sof_edge,__ATOMIC_RELAXED);}
void d1_sof_counts(unsigned *confirmed,unsigned *conflicts)
{
    *confirmed=__atomic_load_n(&sof_fresh,__ATOMIC_RELAXED);
    *conflicts=__atomic_load_n(&sof_conflicts,__ATOMIC_RELAXED);
}

// Independent heartbeat. Cold power-only is never reported as USB active.
static void monitor(void *arg)
{
    (void)arg;
    d1_source_monitor_t m={.started=esp_timer_get_time(), .cold_boot=esp_reset_reason()==ESP_RST_POWERON};
    d1_frame_monitor_t frames={0};
    d1_usb_state_t prior=D1_USB_UNKNOWN;
    int64_t next_status=0;
    for (;;) {
        int64_t now = esp_timer_get_time();
        unsigned index=REG_READ(USB_SERIAL_JTAG_FRAM_NUM_REG) & USB_SERIAL_JTAG_SOF_FRAME_INDEX;
        bool sdk=usb_serial_jtag_is_connected();
        bool active=d1_host_sample(&frames,now,sdk,index,prior==D1_USB_ACTIVE);
        prior=d1_source_step(&m,now,active);
        d1_power_set_usb_state(prior);
        __atomic_store_n(&sof_edge,frames.edge,__ATOMIC_RELAXED);
        __atomic_store_n(&sof_fresh,frames.confirmed,__ATOMIC_RELAXED);
        __atomic_store_n(&sof_conflicts,frames.conflicts,__ATOMIC_RELAXED);
        if (now>=next_status) {
            d1_power_status_t s;
            d1_power_get_status(&s);
            gpio_set_level(D1_GPIO_STATUS_LED, (now / (s.fault_latched ? 100000 : 500000)) & 1);
            next_status = now + 20000;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

void app_main(void)
{
    safe_outputs();
    ESP_ERROR_CHECK(d1_console_init() ? ESP_OK : ESP_FAIL);
    // Never erase NVS automatically on a version mismatch or a full partition.
    bool nvs_ok = nvs_flash_init() == ESP_OK;
    bool scan_ok=d1_scan_init()==ESP_OK && d1_scan_set_brightness(0)==ESP_OK;
    ESP_ERROR_CHECK(d1_display_init(scan_ok) ? ESP_OK : ESP_FAIL);
    bool power_ok=d1_power_init()==ESP_OK;
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(monitor, "d1_usb", 3584, NULL,
                         configMAX_PRIORITIES-1, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    vTaskDelay(pdMS_TO_TICKS(150));
    d1_power_status_t p;
    d1_power_get_status(&p);
    // Sensor discovery can lag USB-JTAG and software resets too. Wait only
    // with rails off and ARM low, before any power session. Never clear a
    // fault, retry a rail enable or accept a stale sample after the deadline.
    if (power_ok) {
        int64_t until=esp_timer_get_time()+1000000;
        while (!p.fault_latched && !p.led_in_en && !p.led_pwr_en && !p.display_arm &&
               !p.power_session && p.arm_fb==0 && (!p.ina219 || p.reg09<0 || p.pwr_pg!=1) &&
               esp_timer_get_time()<until) {
            vTaskDelay(pdMS_TO_TICKS(20));
            d1_power_get_status(&p);
        }
    }
    bool ok = nvs_ok && power_ok && scan_ok && esp_psram_is_initialized() && esp_psram_get_size() >= 2*1024*1024
              && !strcmp(esp_app_get_description()->version, FW_VERSION)
              && !p.led_in_en && !p.led_pwr_en && !p.display_arm && p.arm_fb == 0
              && p.pwr_pg == 1 && !p.fault_latched && p.ina219 && p.reg09 >= 0;
    d1_network_config_t cfg={0};
    bool settings=nvs_ok && d1_store_init(&cfg);
    // Network worker checks power independently, never infers it from a request.
    // Keep the diagnostic console accessible even if setup or board checks fail.
    if (ok && settings) {
        d1_setup_init();
        ok=d1_network_init(&cfg,d1_mailbox_mqtt,d1_control_save_config)==ESP_OK && d1_web_init();
        // A missing device identity leaves the original modes and wired setup available.
        if (ok && !d1_mailbox_init()) printf("D1 mailbox unavailable\n");
    } else ok=false;
    d1_wipe(&cfg,sizeof(cfg));
    esp_ota_img_states_t state;
    const esp_partition_t *slot = esp_ota_get_running_partition();
    if (slot && esp_ota_get_state_partition(slot, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY && ok) {
        ok = esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
    }
    // A failed diagnostic still permits wired inspection, never a power request.
    // This task also supervises the display session every 300 ms. A full
    // certificate handshake must not starve that poll or the wired console.
    // USB and sensor supervision still preempt us; keep the 2 s guard intact.
    vTaskPrioritySet(NULL, 6);
    d1_console_run(ok, settings, scan_ok, power_ok);
}
