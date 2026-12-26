// Deterministic hardware boundary for the real ESP-IDF scanner. No host threads.
// Checks digital ordering, transfer boundaries and interlocks, not analogue timing.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "board_pins.h"
#ifdef _MSC_VER
#define __attribute__(x)
#define __atomic_load_n(p,m) (*(p))
#define __atomic_store_n(p,v,m) (*(p)=(v))
#endif
#define CONFIG_IDF_TARGET_ESP32S3 1
#define CONFIG_FREERTOS_UNICORE 0
#define IRAM_ATTR
#define DRAM_ATTR
enum { ESP_OK=0, ESP_FAIL=1, ESP_ERR_TIMEOUT, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_ARG, ESP_ERR_NO_MEM };
typedef int esp_err_t;
typedef int BaseType_t, portMUX_TYPE, SemaphoreHandle_t, TaskHandle_t;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) assert((*(p))++==0)
#define portEXIT_CRITICAL(p) assert(--(*(p))==0)
#define portENTER_CRITICAL_ISR portENTER_CRITICAL
#define portEXIT_CRITICAL_ISR portEXIT_CRITICAL
#define portENTER_CRITICAL_SAFE portENTER_CRITICAL
#define portEXIT_CRITICAL_SAFE portEXIT_CRITICAL
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define configMAX_PRIORITIES 25
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(x) (x)
static bool oom, no_task, boot_timeout;
#define xSemaphoreCreateMutex() (oom ? 0 : 1)
#define xSemaphoreCreateBinary() 2
static int xSemaphoreTake(int sem,int timeout){
    (void)timeout;
    return sem!=0 && !(boot_timeout && sem==2);
}
#define xSemaphoreGive(p) ((void)(p))
#define vTaskNotifyGiveFromISR(p,w) ((void)(p),*(w)=pdTRUE)
#define vTaskDelete(x) ((void)(x))
static jmp_buf start_context;
#define ulTaskNotifyTake(x,y) longjmp(start_context,1)
static int xTaskCreatePinnedToCore(void (*fn)(void*), const char *name, int stack,
                                  void *arg, int priority, int *task, int core)
{
    assert(name && stack>=4096 && core==1 && priority==configMAX_PRIORITIES-1);
    if(no_task)return 0;
    *task = 10;
    if(boot_timeout)return pdPASS;
    if (!setjmp(start_context)) fn(arg);
    return pdPASS;
}

enum { GPIO_MODE_OUTPUT,GPIO_PULLUP_DISABLE,GPIO_PULLDOWN_DISABLE,GPIO_INTR_DISABLE,
       SPI2_HOST,SPI_DMA_DISABLED,GPTIMER_CLK_SRC_DEFAULT,GPTIMER_COUNT_UP };
typedef struct { unsigned pin_bit_mask; int mode,pull_up_en,pull_down_en,intr_type; } gpio_config_t;
typedef struct { int mosi_io_num,sclk_io_num,miso_io_num,quadwp_io_num,quadhd_io_num,
                     data4_io_num,data5_io_num,data6_io_num,data7_io_num,max_transfer_sz; } spi_bus_config_t;
typedef struct { int mode,clock_speed_hz,spics_io_num,queue_size; } spi_device_interface_config_t;
typedef struct { unsigned length; const void *tx_buffer; uint32_t override_freq_hz; } spi_transaction_t;
typedef int spi_device_handle_t,gptimer_handle_t;
typedef struct { int clk_src,direction,resolution_hz,intr_priority; } gptimer_config_t;
typedef struct { uint64_t alarm_count; } gptimer_alarm_config_t;
typedef struct { uint64_t count_value,alarm_value; } gptimer_alarm_event_data_t;
typedef struct { bool (*on_alarm)(gptimer_handle_t,const gptimer_alarm_event_data_t*,void*); } gptimer_event_callbacks_t;
static unsigned GPIO_OUT_REG, GPIO_OUT1_REG, GPIO_IN1_REG;
#define GPIO_OUT_W1TS_REG 1
#define GPIO_OUT_W1TC_REG 0
#define REG_READ(reg) (reg)
#define REG_WRITE(reg,bits) write_pins(reg,bits)
static void write_pins(int set, unsigned bits);
static int spi_device_polling_transmit(int dev,spi_transaction_t *tr);
static uint64_t clock_ticks,deadline,wall;
static bool bad_spi,cut_during_tx,bad_alarm,enabled;
static void esp_rom_delay_us(unsigned us){clock_ticks+=10*us;wall+=us;}
static int64_t esp_timer_get_time(void){return (int64_t)wall;}
static int gpio_config(const gpio_config_t *p){assert(p->mode==GPIO_MODE_OUTPUT);return 0;}
static int spi_bus_initialize(int host,const spi_bus_config_t *p,int dma){
    assert(host==SPI2_HOST && dma==SPI_DMA_DISABLED && p->mosi_io_num==11 && p->sclk_io_num==12);
    return 0;
}
static int spi_bus_add_device(int host,const spi_device_interface_config_t *p,int *handle){
    assert(host==SPI2_HOST && p->mode==0 && p->spics_io_num==-1 && p->clock_speed_hz==10000000);
    *handle=1; return 0;
}
static int spi_device_get_actual_freq(int dev,int *freq){assert(dev);*freq=10000;return 0;}
static int gptimer_new_timer(const gptimer_config_t *p,int *handle){
    assert(p->resolution_hz==10000000 && p->direction==GPTIMER_COUNT_UP);*handle=1; return 0;
}
static int gptimer_get_resolution(int t,uint32_t *hz){assert(t);*hz=10000000;return 0;}
static int gptimer_register_event_callbacks(int t,const gptimer_event_callbacks_t *cb,void *p){
    assert(t && cb->on_alarm && !p);return 0;
}
static int gptimer_enable(int t){assert(t);return 0;}
static int gptimer_get_raw_count(int t,uint64_t *v){assert(t);*v=clock_ticks;return 0;}
static int gptimer_set_raw_count(int t,uint64_t v){assert(t);clock_ticks=v;return 0;}
static int gptimer_set_alarm_action(int t,const gptimer_alarm_config_t *cfg){
    assert(t);if(bad_alarm && cfg)return ESP_FAIL; deadline=cfg?cfg->alarm_count:0;return 0;
}
static int gptimer_start(int t){assert(t);enabled=true;return 0;}
static int gptimer_stop(int t){assert(t);enabled=false;return 0;}

#include "d1_scan.c"

static uint64_t shift_register,latched;
static unsigned clocks,qualified,latches,configs;
static uint32_t speed;
static bool first_load=true;
static void write_pins(int set,unsigned bits)
{
    unsigned prev=GPIO_OUT_REG;
    if(set) GPIO_OUT_REG |= bits;
    else GPIO_OUT_REG &= ~bits;
    unsigned changed=prev^GPIO_OUT_REG;
    if(changed & (ADDR_BITS|PIN(COL_LE))){
        assert(GPIO_OUT_REG & PIN(COL_OE_N));
        assert(GPIO_OUT_REG & PIN(ROW_BLANK));
    }
    if((changed & PIN(COL_LE)) && !set){
        if(first_load){
            assert(clocks==48 && qualified==4 && shift_register==UINT64_C(0x7D6B7D6B7D6B));
            configs++; first_load=false;
        }else{
            assert(!qualified);
            if(s.running) assert(clocks==48);
            latched=shift_register;latches++;
        }
        clocks=qualified=0;
    }
    if((changed & PIN(COL_OE_N)) && !set){
        assert(permitted() && !(GPIO_OUT_REG & PIN(ROW_BLANK)));
        assert(deadline>clock_ticks && s.level>0 && (s.level==15 ? (!s.off_phase && deadline==s.next_row) : s.off_phase));
    }
}
static int spi_device_polling_transmit(int dev,spi_transaction_t *tr)
{
    assert(dev && !lock && !(GPIO_OUT_REG & PIN(DBG_ISR)));
    if(cut_during_tx)d1_scan_emergency_blank();
    if(bad_spi)return ESP_FAIL;
    speed=tr->override_freq_hz;
    const uint8_t *p=(const uint8_t*)tr->tx_buffer;
    for(unsigned i=0;i<tr->length;i++){
        shift_register=((shift_register<<1)|((p[i/8]>>(7-i%8))&1U))&UINT64_C(0xffffffffffff);
        clocks++;
        if(GPIO_OUT_REG & PIN(COL_LE))qualified++;
    }
    esp_rom_delay_us(speed==2000000 ? 24 : 5);
    return 0;
}
static bool fire(uint32_t late_ticks){
    assert(enabled && deadline);
    gptimer_alarm_event_data_t ev={deadline+late_ticks,deadline};
    wall+=(ev.count_value-clock_ticks)/10;
    clock_ticks=ev.count_value;
    deadline=0;
    return on_alarm(timer,&ev,NULL);
}
static void expect_dark(void){
    assert((GPIO_OUT_REG & PIN(COL_OE_N)) && (GPIO_OUT_REG & PIN(ROW_BLANK)));
    assert(!d1_scan_running());
}
static void authorize(void){
    GPIO_OUT1_REG=HIGH_PIN(DISPLAY_ARM)|HIGH_PIN(LED_IN_EN);
    GPIO_IN1_REG=HIGH_PIN(ARM_FB)|HIGH_PIN(PWR_PG);
    GPIO_OUT_REG|=PIN(LED_PWR_EN);
}
static void reset_run(void){
    d1_scan_stop();expect_dark();
    assert(!latched && !s.fault && !s.level);
    authorize();
    assert(d1_scan_start()==ESP_OK);
    assert(d1_scan_set_brightness(4)==ESP_OK);
}
int main(int argc, char **argv){
    if(argc>1){
        if(!strcmp(argv[1],"bad_spi"))bad_spi=true;
        if(!strcmp(argv[1],"stuck_fb"))GPIO_IN1_REG=HIGH_PIN(ARM_FB);
        if(!strcmp(argv[1],"oom"))oom=true;
        if(!strcmp(argv[1],"no_task"))no_task=true;
        if(!strcmp(argv[1],"timeout"))boot_timeout=true;
        assert(d1_scan_init()!=ESP_OK);expect_dark();
        assert(!configs && d1_scan_start()!=ESP_OK);
        if(boot_timeout){
            boot_timeout=false;
            if(!setjmp(start_context))scan_task(NULL);
            assert(boot_result==ESP_OK && !s.initialized);
        }
        uint8_t frame[96]={0};
        d1_scan_emergency_blank();
        d1_scan_stop();
        d1_scan_stop();
        authorize();
        assert(d1_scan_init()!=ESP_OK && d1_scan_start()!=ESP_OK);
        assert(d1_scan_submit(frame)!=ESP_OK && d1_scan_set_brightness(1)!=ESP_OK);
        d1_scan_stats_t report;
        d1_scan_get_stats(&report);
        assert(report.faulted && !report.running && !enabled);
        expect_dark();
        return 0;
    }
    assert(d1_scan_init()==ESP_OK);
    assert(configs==1 && latches==1 && !latched); expect_dark();
    assert(d1_scan_init()==ESP_ERR_INVALID_STATE);
    assert(d1_scan_submit(NULL)==ESP_ERR_INVALID_ARG);
    assert(d1_scan_start()==ESP_ERR_INVALID_STATE);
    assert(d1_scan_set_brightness(1)==ESP_ERR_INVALID_STATE);
    assert(d1_scan_set_brightness(9)==ESP_ERR_INVALID_ARG);
    assert(d1_scan_set_refresh(99)==ESP_ERR_INVALID_ARG);
    assert(d1_scan_set_refresh(401)==ESP_ERR_INVALID_ARG);
    uint8_t a[96]={0},b[96]={0},c[96]={0};
    for(unsigned i=0;i<16;i++){
        a[i*6]=(uint8_t)(i+1);
        b[i*6+5]=(uint8_t)(i+1);
    }
    authorize();
    uint32_t ticket=0,logical_id=0;
    assert(!strcmp(d1_scan_dbgpin(),"swap"));
    assert(d1_scan_set_dbgpin("bogus") && d1_scan_set_dbgpin(NULL));
    assert(d1_scan_submit_tagged(a,101,&ticket)==ESP_OK && ticket);
    assert(d1_scan_committed(&logical_id)==0 && logical_id==0);
    assert(d1_scan_start()==ESP_OK);
    assert(d1_scan_start()==ESP_ERR_INVALID_STATE);
    assert(d1_scan_submit(b)==ESP_ERR_INVALID_STATE);
    for(unsigned i=0;i<32;i++){
        assert(fire(0));
        assert(((GPIO_OUT_REG&ADDR_BITS)>>4)==i%16);
        unsigned k=i%16+1;
        assert(latched==(i<16 ? (uint64_t)k<<40 : k));
        if(!i) {
            assert(d1_scan_committed(&logical_id)==ticket && logical_id==101);
            assert(d1_scan_submit_tagged(b,102,&ticket)==ESP_OK);
            assert(!d1_scan_set_dbgpin("render"));
            d1_scan_mark("httpd",true);
            assert(!(GPIO_OUT_REG&PIN(DBG_MARK)));
            d1_scan_mark("render",true);
        }
        if(i>0) assert(GPIO_OUT_REG&PIN(DBG_MARK)); // including the next swap
        if(i==15)assert(d1_scan_submit(c)==ESP_ERR_INVALID_STATE);
        if(i==15)assert(d1_scan_committed(&logical_id)!=ticket && logical_id==101);
        if(i==16)assert(s.stats.swaps==2 && d1_scan_committed(&logical_id)==ticket && logical_id==102);
        assert(GPIO_OUT_REG&PIN(COL_OE_N));
        send_next();
        assert(speed==10000000);
    }
    d1_scan_mark("render",false);
    assert(!(GPIO_OUT_REG&PIN(DBG_MARK)));
    assert(!d1_scan_set_dbgpin("httpd") && (GPIO_OUT_REG&PIN(DBG_MARK)));
    d1_scan_mark("httpd",true); d1_scan_mark("httpd",false);
    assert(GPIO_OUT_REG&PIN(DBG_MARK)); // another active request
    d1_scan_mark("httpd",false);
    assert(!(GPIO_OUT_REG&PIN(DBG_MARK)));
    assert(!d1_scan_set_dbgpin("console"));
    d1_scan_mark("console",true);
    assert(GPIO_OUT_REG&PIN(DBG_MARK));
    assert(!d1_scan_set_dbgpin("off") && !(GPIO_OUT_REG&PIN(DBG_MARK)));
    d1_scan_mark("console",false);
    assert(!d1_scan_set_dbgpin("swap"));
    d1_scan_stats_t stats;
    d1_scan_get_stats(&stats);
    assert(stats.row_us_avg==312.5f && stats.spi_us_avg==5 && stats.jitter_us_max==0);
    assert(stats.frames==2 && stats.swaps==2 && !stats.faulted);
    for(unsigned x=0;x<48;x++){
        memset(a,0,sizeof a);
        a[x/8]=(uint8_t)(0x80U>>(x%8));
        assert(d1_scan_submit(a)==ESP_OK);
        d1_scan_stop();
        assert(d1_scan_start()==ESP_OK && fire(0));
        assert(latched==(UINT64_C(1)<<(47-x)));
    }
    assert(d1_scan_set_la(true)==ESP_OK);
    for(unsigned hz=100;hz<=400;hz*=2){
        assert(d1_scan_set_refresh((uint16_t)hz)==ESP_OK);
        reset_run();
        for(unsigned level=1;level<=8;level++){
            assert(d1_scan_set_brightness((uint8_t)level)==ESP_OK);
            assert(fire(0));
            assert(!(GPIO_OUT_REG&PIN(COL_OE_N)));
            assert(deadline-clock_ticks==((s.period-GUARD)*level+7)/15);
            send_next();
            assert(speed==2000000 && !fire(0));
            assert((GPIO_OUT_REG&PIN(COL_OE_N)) && deadline==s.next_row);
        }
    }
    assert(d1_scan_set_la(false)==ESP_OK);
    assert(d1_scan_set_refresh(200)==ESP_OK);
    reset_run();
    for (int i=9; i<=14; ++i)assert(d1_scan_set_brightness(i)==ESP_ERR_INVALID_ARG);
    assert(d1_scan_set_brightness(16)==ESP_ERR_INVALID_ARG);
    assert(d1_scan_set_brightness(15)==ESP_OK);
    for(unsigned i=0;i<3200u;++i){
        assert(fire(i%2?125:0));
        assert(!s.off_phase && deadline==s.next_row && !(GPIO_OUT_REG&PIN(COL_OE_N)));
        assert(!s.stats.clipped && !s.stats.missed);
        send_next();
    }
    assert(d1_scan_set_brightness(0)==ESP_OK && (GPIO_OUT_REG&PIN(COL_OE_N)));
    assert(fire(0));send_next();
    assert(d1_scan_set_brightness(15)==ESP_OK);
    bad_alarm=true;assert(!fire(0));expect_dark();bad_alarm=false;
    reset_run();assert(d1_scan_set_brightness(15)==ESP_OK);assert(fire(0));send_next();
    GPIO_IN1_REG&=~HIGH_PIN(ARM_FB);assert(!fire(0));expect_dark();
    reset_run();assert(d1_scan_set_brightness(15)==ESP_OK);assert(fire(0));send_next();
    GPIO_IN1_REG&=~HIGH_PIN(PWR_PG);assert(!fire(0));expect_dark();
    reset_run();assert(d1_scan_set_brightness(15)==ESP_OK);assert(fire(0));
    d1_scan_emergency_blank();expect_dark();
    puts("PASS: B01 full duty 3200 row slots, timed cut and feedback faults");
    reset_run();
    assert(fire(0)); assert(!fire(0));
    unsigned prev=latches;
    assert(!fire(0) && s.running && s.stats.missed==1 && prev==latches);
    send_next();
    assert(fire(0) && ((GPIO_OUT_REG&ADDR_BITS)>>4)==1);
    assert(!fire(0));assert(!fire(0));assert(!fire(0));assert(!fire(0));expect_dark();
    assert(d1_scan_start()==ESP_ERR_INVALID_STATE);
    reset_run();assert(fire(0));d1_scan_emergency_blank();expect_dark();
    assert(d1_scan_start()==ESP_ERR_INVALID_STATE);
    reset_run();GPIO_IN1_REG&=~HIGH_PIN(ARM_FB);assert(!fire(0));expect_dark();
    reset_run();GPIO_IN1_REG&=~HIGH_PIN(PWR_PG);assert(!fire(0));expect_dark();
    reset_run();GPIO_OUT1_REG&=~HIGH_PIN(DISPLAY_ARM);assert(!fire(0));expect_dark();
    reset_run();GPIO_OUT_REG&=~PIN(LED_PWR_EN);assert(!fire(0));expect_dark();
    reset_run();GPIO_OUT1_REG&=~HIGH_PIN(LED_IN_EN);assert(!fire(0));expect_dark();
    reset_run();assert(fire(0));bad_spi=true;send_next();expect_dark();bad_spi=false;
    reset_run();assert(fire(0));cut_during_tx=true;send_next();expect_dark();cut_during_tx=false;
    reset_run();bad_alarm=true;assert(!fire(0));expect_dark();bad_alarm=false;
    reset_run();assert(!fire(s.period));expect_dark();
    reset_run();wall+=STALE_US+1;expect_dark();
    d1_scan_stop();cut_during_tx=true;assert(d1_scan_start()!=ESP_OK);expect_dark();
    puts("PASS: red/zero, 48 columns, double buffer, 100/200/400 Hz, both SPI rates, PWM, faults");
    return 0;
}
