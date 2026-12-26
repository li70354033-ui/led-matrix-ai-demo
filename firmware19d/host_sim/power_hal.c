// Deterministic test of the production C task. Fibers preserve its local
// variables and let a blocking request yield to a virtual 5-ms scheduler.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOUSER
#include <windows.h>
#else
#define _XOPEN_SOURCE 700
#include <ucontext.h>
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "board_pins.h"

#define CONFIG_IDF_TARGET_ESP32S3 1
#define CONFIG_FREERTOS_HZ 1000
#define IRAM_ATTR
typedef int esp_err_t, portMUX_TYPE, TickType_t;
enum { ESP_OK=0, ESP_FAIL, ESP_ERR_INVALID_STATE, ESP_ERR_NO_MEM, ESP_ERR_TIMEOUT,
       ESP_INTR_FLAG_IRAM, GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_PULLUP_DISABLE,
       GPIO_PULLDOWN_DISABLE, GPIO_INTR_NEGEDGE, GPIO_OUT1_W1TC_REG, GPIO_OUT_W1TC_REG,
       GPIO_OUT1_W1TS_REG, GPIO_OUT_W1TS_REG, I2C_NUM_0, I2C_CLK_SRC_DEFAULT,
       I2C_ADDR_BIT_LEN_7, pdFALSE=0, pdPASS=1 };
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) assert((*(m))++==0)
#define portEXIT_CRITICAL(m) assert(--(*(m))==0)
#define portENTER_CRITICAL_ISR portENTER_CRITICAL
#define portEXIT_CRITICAL_ISR portEXIT_CRITICAL
#define pdMS_TO_TICKS(ms) (ms)
static int64_t clock_us = 1000;
static int64_t esp_timer_get_time(void) { return clock_us; }
static int xTaskGetTickCount(void) { return (int)(clock_us/1000); }
static void (*task_fn)(void *);
#define xTaskCreatePinnedToCore(fn,n,z,a,p,t,core) (task_fn=(fn),pdPASS)
static int xTaskDelayUntil(int *next, int ticks);
static void vTaskDelay(int ticks);

typedef struct { uint64_t pin_bit_mask; int mode,pull_up_en,pull_down_en,intr_type; } gpio_config_t;
typedef int i2c_master_bus_handle_t, i2c_master_dev_handle_t;
typedef struct {
    int i2c_port,sda_io_num,scl_io_num,clk_source,glitch_ignore_cnt;
    struct { bool enable_internal_pullup; } flags;
} i2c_master_bus_config_t;
typedef struct { int dev_addr_length,device_address,scl_speed_hz; } i2c_device_config_t;
static bool pins[49] = {[8]=true,[39]=true};
static void (*handlers[49])(void *);
static int gpio_get_level(int pin) { return pins[pin]; }
static int gpio_config(const gpio_config_t *c) {
    if (c->mode==GPIO_MODE_INPUT) {
        assert(c->pin_bit_mask==((1ULL<<8)|(1ULL<<39)|(1ULL<<35)));
        assert(c->pull_up_en==GPIO_PULLUP_DISABLE && c->pull_down_en==GPIO_PULLDOWN_DISABLE);
        assert(c->intr_type==GPIO_INTR_NEGEDGE);
    } else assert(c->pin_bit_mask==((1ULL<<16)|(1ULL<<47)|(1ULL<<48)));
    return ESP_OK;
}
static int gpio_install_isr_service(int flags) { assert(flags==ESP_INTR_FLAG_IRAM); return ESP_OK; }
static int gpio_isr_handler_add(int pin,void (*handler)(void *),void *arg) {
    assert((intptr_t)arg==pin); handlers[pin]=handler; return ESP_OK;
}
static bool scanning, scan_bad, no_feedback, bad_start, no_adc, bad_id;
static int64_t input_at, buck_at;
static int starts, acks;
static void REG_WRITE(int reg,unsigned bits) {
    bool high = reg==GPIO_OUT1_W1TS_REG || reg==GPIO_OUT_W1TS_REG;
    bool upper = reg==GPIO_OUT1_W1TS_REG || reg==GPIO_OUT1_W1TC_REG;
    for(int bit=0;bit<32;bit++) if(bits & (1u<<bit)) {
        int pin=bit+(upper?32:0);
        if(high && pin==47) { assert(!pins[16] && !pins[48]); input_at=clock_us; }
        if(high && pin==16) { assert(pins[47] && clock_us-input_at>=20000); buck_at=clock_us; }
        if(high && pin==48) assert(!scanning && pins[16] && clock_us-buck_at>=100000);
        if(!high) assert(!scanning);
        pins[pin]=high;
        if(pin==48) pins[35]=high && !no_feedback;
    }
}
static int i2c_new_master_bus(const i2c_master_bus_config_t *c,int *out) {
    assert(c->sda_io_num==17 && c->scl_io_num==18 && !c->flags.enable_internal_pullup);
    *out=1; return ESP_OK;
}
static int i2c_master_bus_add_device(int b,const i2c_device_config_t *c,int *d) {
    assert(b==1 && c->dev_addr_length==I2C_ADDR_BIT_LEN_7 && c->scl_speed_hz==100000);
    *d=c->device_address; return ESP_OK;
}
static int i2c_master_probe(int b,int addr,int time) {
    assert(b==1 && (addr==0x47 || addr==0x40) && time>0);
    return addr==0x40 && no_adc ? ESP_FAIL : ESP_OK;
}
static uint8_t u7_mem[]={0x30,0x32,0x33,0x42,0x53,0x55,0x54,0,0x30,0x85};
static unsigned ptr7;
static int adc_mv=3300, adc_raw=20, residual_raw, residual_mv, cfg, flags=2;
static int64_t shot;
static int i2c_master_transmit(int d,const uint8_t *p,size_t n,int time) {
    assert(time>0);
    if(d==0x47) {
        ptr7=p[0];
        if(n==2) {
            assert(!pins[16] && !pins[48] && !scanning);
            assert(ptr7==9 && p[1]==((u7_mem[9]&7)|0x10));
            ++acks; u7_mem[9]&=0xef; pins[8]=true;
        } else assert(n==1);
        return ESP_OK;
    }
    assert(d==0x40 && n==3 && p[0]==0 && p[1]==9 && p[2]==0x9b);
    cfg=p[1]*256+p[2]; shot=clock_us;
    return no_adc ? ESP_FAIL : ESP_OK;
}
static int i2c_master_receive(int d,uint8_t *p,size_t n,int time) {
    assert(d==0x47 && time>0 && ptr7+n<=sizeof(u7_mem));
    memcpy(p,u7_mem+ptr7,n);
    if(ptr7==0 && bad_id) p[0]=0;
    return ESP_OK;
}
static int i2c_master_transmit_receive(int d,const uint8_t *p,size_t n,uint8_t *r,size_t len,int time) {
    assert(d==0x40 && n==1 && len==2 && time>0 && clock_us-shot>=1172);
    if(no_adc) return ESP_FAIL;
    assert(*p<=2);
    int raw= *p==0 ? cfg : *p==1 ? (pins[16]?adc_raw:residual_raw) : ((pins[16]?adc_mv:residual_mv)/4)*8+flags;
    r[0]=(uint8_t)(raw>>8); r[1]=(uint8_t)raw;
    return ESP_OK;
}
#include "d1_power.c"  // Actual task, ISR, I2C helpers, requests and public diagnostics.

static d1_usb_state_t usb=D1_USB_ACTIVE;
static void run(void) { task_fn(NULL); abort(); }
#ifdef _WIN32
static LPVOID caller,worker;
static VOID WINAPI entry(LPVOID arg) { (void)arg; run(); }
static void scheduler_init(void) {
    caller=ConvertThreadToFiber(NULL); worker=CreateFiber(0,entry,NULL); assert(caller && worker);
}
static void step(void) { SwitchToFiber(worker); }
static void pause_task(void) { SwitchToFiber(caller); }
#else
static ucontext_t caller,worker;
static unsigned char stack[128*1024];
static void scheduler_init(void) {
    assert(getcontext(&worker)==0); worker.uc_stack.ss_sp=stack;
    worker.uc_stack.ss_size=sizeof(stack); worker.uc_link=&caller;
    makecontext(&worker,run,0);
}
static void step(void) { assert(swapcontext(&caller,&worker)==0); }
static void pause_task(void) { assert(swapcontext(&worker,&caller)==0); }
#endif
static int xTaskDelayUntil(int *next,int ticks) {
    assert(ticks==5 && !mux); *next+=ticks; pause_task(); return 1;
}
static void tick(int n) {
    while(n-->0) {
        clock_us+=5000;
        d1_power_set_usb_state(usb);
        step();
    }
}
static void vTaskDelay(int ticks) { assert(ticks==5 && !mux); tick(1); }
void d1_scan_emergency_blank(void) { scanning=false; scan_bad=true; }
void d1_scan_stop(void) { assert(!scanning && !pins[16] && !pins[48]); scan_bad=false; }
bool d1_scan_running(void) { return scanning; }
void d1_scan_get_stats(d1_scan_stats_t *out) {
    *out=(d1_scan_stats_t){.faulted=scan_bad,.running=scanning};
}
esp_err_t d1_scan_start(void) {
    assert(!mux && !scan_bad && pins[8] && pins[39] && pins[35] && pins[48] && pins[16] && pins[47]);
    ++starts; scanning=!bad_start; return scanning ? ESP_OK : ESP_FAIL;
}
static d1_power_status_t status(void) { d1_power_status_t p; d1_power_get_status(&p); return p; }
static void falling(int pin) {
    pins[pin]=false; assert(handlers[pin]); handlers[pin]((void *)(intptr_t)pin);
}
static void dark(void) {
    assert(!pins[47] && !pins[16] && !pins[48] && !scanning);
    assert(!status().ledpwr);
    if (status().fault_latched) assert(!d1_power_wifi_allowed() && !d1_power_ota_allowed());
}
static void open_panel(void) {
    assert(d1_power_request(true)==ESP_OK && scanning);
    assert(status().ledpwr && status().i_led_ua==4000 && status().v_led_mv==3300);
    assert(d1_power_wifi_allowed() && !d1_power_ota_allowed() && pins[48] && pins[16] && pins[47]);
}
static void locked(const char *reason) {
    dark();
    d1_power_status_t p=status();
    assert(p.fault_latched && p.reason && !strcmp(p.reason,reason));
    assert(d1_power_request(true)!=ESP_OK && d1_power_reset()!=ESP_OK);
    d1_power_fault_t f;
    assert(d1_power_next_fault(p.fault_count-1,&f) && !strcmp(f.reason,reason));
    assert(f.sample_ms<=f.time_ms && !d1_power_next_fault(p.fault_count,&f));
}
static void clear_fault(void) {
    unsigned count=status().fault_count;
    tick(125); dark();
    assert(status().fault_latched && d1_power_reset()==ESP_OK);
    assert(!status().fault_latched && status().fault_count==count);
    assert(d1_power_request(true)!=ESP_OK);  // a new pair is required
    tick(3); dark();
}

#include "d1_source.h"
static void source_test(const char *which)
{
    d1_source_monitor_t m={.started=clock_us,.cold_boot=strcmp(which,"warm")!=0};
    bool host=strstr(which,"host_sleep")!=NULL;
    if(!strncmp(which,"15",2))u7_mem[8]=0x10;
    if(strstr(which,"flip"))u7_mem[9]=0xa5;
    if(strstr(which,"default"))u7_mem[8]=0;
    if(strstr(which,"highbits"))u7_mem[8]=0xc0;
    if(!strcmp(which,"reserved"))u7_mem[8]=0x20;
    if(!strcmp(which,"detached"))u7_mem[9]=0;
    if(!strcmp(which,"accessory"))u7_mem[9]=0xc5;
    for(int i=0;i<430;i++){
        if(!strcmp(which,"gap") && i==390)clock_us+=25000;
        bool sof=i==0 || host || (!strcmp(which,"short_sof") && i==120);
        usb=d1_source_step(&m,clock_us,sof);tick(1);
        if(i<404 && !host)assert(usb!=D1_USB_POWER_ONLY);
        dark();
    }
    if(host){
        if(strstr(which,"default"))assert(status().cc_ma==0);
        assert(usb==D1_USB_ACTIVE && status().greeting_allowed);
        assert(d1_power_start_greeting(usb)==ESP_OK);
        for(int j=0;j<50;j++){tick(60);assert(status().ledpwr && d1_power_keep_greeting(status().power_session));}
        // Managed playback goes completely dark just like a fault, but a
        // pure sleep with clean sensors is resumable on a qualified host.
        usb=d1_source_step(&m,clock_us,false);tick(1);dark();
        assert(status().usb_paused && !status().fault_count && !d1_power_wifi_allowed());
        assert(!d1_power_ota_allowed() && !status().greeting_allowed);
        for(int i=0;i<650;i++){
            usb=d1_source_step(&m,clock_us,false);tick(1);
            assert(usb==D1_USB_SUSPENDED);dark();
        }
        return;
    }
    assert(!d1_power_ota_allowed());
    assert(d1_power_request(true)!=ESP_OK);
    assert(d1_power_start_greeting(D1_USB_ACTIVE)!=ESP_OK);
    if(!strcmp(which,"warm") || !strcmp(which,"gap") || !strcmp(which,"short_sof")){
        assert(!d1_power_wifi_allowed());
        assert(usb!=D1_USB_POWER_ONLY && !status().greeting_allowed);
        assert(d1_power_start_greeting(D1_USB_POWER_ONLY)!=ESP_OK);dark();return;
    }
    assert(usb==D1_USB_POWER_ONLY);
    if(!strcmp(which,"reserved") || !strcmp(which,"detached") || !strcmp(which,"accessory")){
        assert(!d1_power_wifi_allowed());
        assert(!status().greeting_allowed && d1_power_start_greeting(usb)!=ESP_OK);
        dark();return;
    }
    assert(status().cc_ma==((u7_mem[8]&0x30)==0?0:(u7_mem[8]==0x10?1500:3000)));
    assert(d1_power_wifi_allowed() && !d1_power_ota_allowed());
    assert(status().greeting_allowed && d1_power_start_greeting(usb)==ESP_OK);
    assert(scanning && status().ledpwr && status().wifi_allowed && !d1_power_ota_allowed());
    uint32_t session=status().power_session;
    for(int i=0;i<80;i++){
        tick(60);assert(d1_power_keep_greeting(session));
        assert(d1_power_wifi_allowed() && !d1_power_ota_allowed());
        assert(status().ledpwr && status().usb_state==D1_USB_POWER_ONLY && !status().fault_count);
    }
    if(strstr(which,"cc_change")) {u7_mem[8]=0x10; tick(1); locked("cc_changed");}
    else if(strstr(which,"cc_irq")) {falling(8);locked("cc_changed");}
    else if(strstr(which,"pg")) {falling(39);locked("pg_low");}
    else if(!strcmp(which,"arm")) {falling(35);locked("arm_fell");}
    else if(strstr(which,"current")) {adc_raw=2400;tick(1);locked("current_fault");}
    else if(!strcmp(which,"volt")) {adc_mv=3500;tick(1);locked("rail_lost");}
    else if(strstr(which,"ina")) {no_adc=true;tick(1);locked("ina_invalid");}
    else if(!strcmp(which,"stale")) {clock_us+=101000;d1_power_set_usb_state(usb);locked("usb_unknown");}
    else if(!strcmp(which,"latehost")) {usb=d1_source_step(&m,clock_us,true);tick(1);locked("usb_unknown");}
    else {
        tick(399);assert(scanning);
        tick(1);assert(!scanning);tick(130);dark();
        assert(!status().fault_latched && !status().greeting_allowed);
    }
    assert(starts==1 && !d1_power_keep_greeting(session));
    assert(d1_power_start_greeting(D1_USB_POWER_ONLY)!=ESP_OK);dark();
}
// D1-16 deliberately drains the display before flash activity. A resume is
// tied to the previous power session, with full interlocks checked afresh.
static void resume_test(const char *which)
{
    usb=strstr(which,"host") ? D1_USB_ACTIVE : D1_USB_POWER_ONLY;
    const d1_usb_state_t source=usb;
    const d1_usb_state_t other=usb==D1_USB_ACTIVE ? D1_USB_POWER_ONLY : D1_USB_ACTIVE;
    const bool host=source==D1_USB_ACTIVE;
    tick(150);
    dark();
    assert(d1_power_wifi_allowed() && d1_power_ota_allowed()==host);
    assert(d1_power_resume_screen(source,0)!=ESP_OK);
    assert(d1_power_resume_screen(source,1)!=ESP_OK);
    assert(d1_power_start_greeting(source)==ESP_OK);
    uint32_t first=status().power_session;
    assert(first && scanning && starts==1 && d1_power_keep_greeting(first));
    assert(d1_power_resume_screen(source,first)!=ESP_OK);
    if(strstr(which,"fault")){
        falling(35);
        locked("arm_fell");
        assert(d1_power_resume_screen(source,first)!=ESP_OK);
        clear_fault();
        assert(status().fault_count==1 && !status().fault_latched);
        assert(d1_power_resume_screen(source,first)!=ESP_OK);
        assert(d1_power_start_greeting(source)!=ESP_OK);
        tick(150); dark(); assert(starts==1);
        return;
    }
    assert(d1_power_storage_stop(first)==ESP_OK);
    dark();
    assert(d1_power_wifi_allowed() && d1_power_ota_allowed()==host);
    assert(!d1_power_keep_greeting(first));
    assert(d1_power_start_greeting(source)!=ESP_OK);
    assert(d1_power_resume_screen(source,0)!=ESP_OK);
    assert(d1_power_resume_screen(source,first+1)!=ESP_OK);
    assert(d1_power_resume_screen(other,first)!=ESP_OK);
    assert(d1_power_resume_screen(D1_USB_UNKNOWN,first)!=ESP_OK);
    assert(d1_power_resume_screen(D1_USB_SUSPENDED,first)!=ESP_OK);
    if(strstr(which,"changed")){
        usb=other; tick(5);
        assert(status().usb_state==other);
        assert(status().fault_latched);
        assert(d1_power_resume_screen(source,first)!=ESP_OK);
        tick(150); dark(); assert(starts==1);
        return;
    }
    if (strstr(which,"requalify")) {
        usb=D1_USB_UNKNOWN;tick(10);dark();
        assert(!d1_power_wifi_allowed() && d1_power_resume_screen(source,first)!=ESP_OK);
        usb=source;tick(5);assert(!status().fault_count && d1_power_wifi_allowed());
    }
    if(strstr(which,"residual")){
        residual_mv=800; tick(2);
        assert(!d1_power_ota_allowed() && !d1_power_wifi_allowed());
        assert(d1_power_resume_screen(source,first)!=ESP_OK);
        tick(150); dark(); assert(starts==1);
        return;
    }
    tick(25); dark();
    assert(starts==1 && d1_power_resume_screen(source,first)==ESP_OK);
    uint32_t second=status().power_session;
    assert(second!=first && starts==2 && scanning && status().ledpwr);
    assert(!d1_power_keep_greeting(first) && d1_power_keep_greeting(second));
    assert(d1_power_wifi_allowed() && !d1_power_ota_allowed());
    assert(d1_power_storage_stop(second)==ESP_OK);
    assert(d1_power_resume_screen(source,first)!=ESP_OK);
    assert(d1_power_resume_screen(source,second)==ESP_OK);
    assert(starts==3 && scanning && status().ledpwr && !status().fault_count);
}
static void storage_test(const char *which)
{
    tick(150);
    assert(!d1_power_test_storage_suspend());
    if (!strcmp(which,"bench")) {
        open_panel();
        assert(!d1_power_test_storage_suspend());
        assert(d1_power_storage_stop(status().power_session)!=ESP_OK && scanning);
        usb=D1_USB_SUSPENDED; tick(1); locked("suspended"); return;
    }
    assert(d1_power_start_greeting(D1_USB_ACTIVE)==ESP_OK);
    uint32_t token=status().power_session;
    assert(d1_power_keep_greeting(token));
    assert(d1_power_storage_stop(0)!=ESP_OK && d1_power_storage_stop(token+1)!=ESP_OK);
    assert(scanning && starts==1);
    if (!strcmp(which,"manual")) {
        assert(d1_power_request(false)==ESP_OK);
        usb=D1_USB_SUSPENDED;tick(1);usb=D1_USB_ACTIVE;tick(180);
        assert(!status().usb_paused && !status().usb_pauses);
        assert(d1_power_resume_screen(usb,token)!=ESP_OK);dark();return;
    }
    if (!strcmp(which,"live")) {
        usb=D1_USB_SUSPENDED; tick(1);
        assert(d1_power_storage_stop(token)!=ESP_OK && status().usb_paused);
        tick(125);
    } else {
        bool veto=!strcmp(which,"veto") || !strcmp(which,"expire") || !strcmp(which,"reject");
        if (veto) {
            assert(d1_power_test_storage_suspend());
            assert(!d1_power_test_suspend() && !d1_power_test_storage_suspend());
            if (!strcmp(which,"expire")) tick(21);
            if (!strcmp(which,"reject")) assert(d1_power_storage_stop(token+1)!=ESP_OK);
        }
        int64_t before=clock_us;
        assert(d1_power_storage_stop(token)==ESP_OK);
        assert(clock_us-before>=600000 && !strcmp(status().power_state,"off"));
        dark();
        if (!strcmp(which,"veto")) {
            assert(status().usb_paused && status().usb_state==D1_USB_SUSPENDED);
            assert(s.test_veto_at==before+60000 && !status().wifi_allowed);
            tick(85);assert(status().usb_state==D1_USB_SUSPENDED);
            tick(10);assert(status().usb_state==D1_USB_ACTIVE);
        } else if (veto) {
            assert(!status().usb_paused && !status().usb_pauses);
            assert(d1_power_resume_screen(usb,token)==ESP_OK);return;
        } else if (!strcmp(which,"cancel")) {
            assert(d1_power_request(false)==ESP_OK);
            assert(d1_power_resume_screen(usb,token)!=ESP_OK);dark();return;
        } else if (!strcmp(which,"pg")) {
            falling(39);locked("pg_low");return;
        } else if (!strcmp(which,"cc")) {
            falling(8);locked("cc_changed");return;
        } else if (!strcmp(which,"orientation")) {
            u7_mem[9]^=0x20;tick(1);locked("cc_changed");return;
        } else if (!strcmp(which,"ina")) {
            no_adc=true;tick(1);locked("ina_invalid");return;
        } else {
            usb=D1_USB_SUSPENDED;tick(1);
        }
    }
    assert(status().usb_paused && status().usb_pauses==1 && !status().fault_count);
    dark();assert(!d1_power_wifi_allowed() && !d1_power_ota_allowed());
    assert(d1_power_resume_screen(D1_USB_ACTIVE,token)!=ESP_OK);
    if (!strcmp(which,"abort")) {
        assert(d1_power_request(false)==ESP_OK);
        usb=D1_USB_ACTIVE;tick(180);
        assert(!status().usb_paused && d1_power_resume_screen(usb,token)!=ESP_OK);
        dark();return;
    }
    usb=D1_USB_ACTIVE;tick(135);
    assert(!d1_power_wifi_allowed() && d1_power_resume_screen(usb,token)!=ESP_OK);
    tick(20);assert(d1_power_wifi_allowed() && status().usb_paused);
    assert(d1_power_resume_screen(usb,token+1)!=ESP_OK);
    assert(d1_power_resume_screen(usb,token)==ESP_OK);
    assert(starts==2 && status().ledpwr && !status().usb_paused && !status().fault_count);
    if (!strcmp(which,"veto")) assert(!d1_power_test_storage_suspend() && !d1_power_test_suspend());
}
int main(int argc,char **argv) {
    assert(d1_power_init()==ESP_OK); scheduler_init();
    const char *which=argc>1 ? argv[1] : "";
    if(!strncmp(which,"storage_",8)){storage_test(which+8);return 0;}
    if(!strncmp(which,"wake_",5)) {
        tick(140);
        assert(d1_power_start_greeting(D1_USB_ACTIVE)==ESP_OK);
        uint32_t token=status().power_session;
        assert(token && d1_power_keep_greeting(token));
        if(!strcmp(which,"wake_veto")){
            assert(d1_power_test_suspend());tick(1);dark();
            assert(status().usb_paused && !status().wifi_allowed && !d1_power_test_suspend());
            tick(199);dark();assert(!status().wifi_allowed);
            tick(160);dark();assert(status().wifi_allowed && status().usb_paused);
            assert(d1_power_resume_screen(D1_USB_ACTIVE,token)==ESP_OK);
            assert(status().ledpwr && !d1_power_test_suspend()); return 0;
        }
        usb=D1_USB_SUSPENDED;tick(1); dark();
        assert(!status().fault_count && status().usb_paused && status().usb_pauses==1);
        assert(!status().led_in_en && !status().wifi_allowed && !d1_power_ota_allowed());
        assert(d1_power_resume_screen(D1_USB_ACTIVE,token)!=ESP_OK);
        if(!strcmp(which,"wake_pulse")){
            residual_mv=1200; residual_raw=-120;tick(4);dark();
            assert(status().usb_paused && !status().fault_count);
            residual_mv=12; residual_raw=0;tick(150);dark();
            assert(status().drain_min_ua==-24000 && status().drain_min_mv==1200);
            assert(status().drain_end_mv==12 && !status().drain_end_ua);
        } else if(!strcmp(which,"wake_steady")){
            residual_raw=-35;tick(19);dark();assert(status().usb_paused);tick(1);locked("current_fault");return 0;
        } else if(!strcmp(which,"wake_max")){
            residual_raw=-2400;tick(1);locked("current_fault");return 0;
        } else if(!strcmp(which,"wake_fast")){usb=D1_USB_UNKNOWN;tick(10);usb=D1_USB_ACTIVE;tick(130);}
        else {tick(170);dark();assert(!d1_power_wifi_allowed());}
        if(!strcmp(which,"wake_pg")) {falling(39);locked("pg_low");}
        else if(!strcmp(which,"wake_cc")) {falling(8);locked("cc_changed");}
        else if(!strcmp(which,"wake_flip")) {u7_mem[9]^=0x20;tick(1);locked("cc_changed");}
        else if(!strcmp(which,"wake_changed")) {u7_mem[8]=0x10;tick(1);locked("cc_changed");}
        else if(!strcmp(which,"wake_rev")) {residual_raw=-50; tick(1);locked("current_fault");}
        else if(!strcmp(which,"wake_residual")) {residual_mv=700;tick(1);locked("not_discharged");}
        else if(!strcmp(which,"wake_ina")) {no_adc=true;tick(1);locked("ina_invalid");}
        else if(!strcmp(which,"wake_bad")) {usb=D1_USB_POWER_ONLY;tick(1);locked("usb_unknown");}
        else if(!strcmp(which,"wake_manual")) {
            assert(d1_power_request(false)==ESP_OK);
            usb=D1_USB_ACTIVE;tick(200);dark();assert(!status().usb_paused);
            assert(d1_power_resume_screen(usb,token)!=ESP_OK);dark();return 0;
        }
        else {
            assert(d1_power_resume_screen(D1_USB_ACTIVE,token)!=ESP_OK);
            usb=D1_USB_UNKNOWN;tick(10);usb=D1_USB_ACTIVE;tick(148);dark();
            assert(!status().wifi_allowed && !d1_power_ota_allowed());
            assert(d1_power_resume_screen(D1_USB_ACTIVE,token)!=ESP_OK);
            tick(7);dark();
            assert(status().usb_paused && status().wifi_allowed && !d1_power_ota_allowed());
            assert(d1_power_request(true)!=ESP_OK && d1_power_resume_screen(D1_USB_ACTIVE,token+1)!=ESP_OK);
            assert(d1_power_resume_screen(D1_USB_ACTIVE,token)==ESP_OK);
            assert(!status().usb_paused && status().usb_pauses==1 && starts==2);
            assert(status().ledpwr && !status().fault_count && status().power_session!=token);
            return 0;
        }
        usb=D1_USB_ACTIVE;tick(160);dark();
        assert(status().fault_latched && !status().usb_paused);
        assert(d1_power_resume_screen(D1_USB_ACTIVE,token)!=ESP_OK);
        return 0;
    }
    if(!strcmp(which,"sof_late")){
        // Continuous 1 ms bus frames, varied CPU tick jitter and wrap. Match the
        // installed IDF's accumulated SOF misses including the fourth negative.
        for(unsigned lag=610;lag<=980;lag+=10){
            d1_frame_monitor_t f={0};
            unsigned last=0,allowance=3;
            bool sdk=true;
            for(unsigned i=1;i<=10000;i++){
                unsigned t=i*1000+((i>=90 && !(i%5))?lag:0);
                unsigned idx=((t+500)/1000)&2047;
                if(last==idx && sdk) {if(allowance)--allowance;else sdk=false;}
                else if(last!=idx && !sdk) {sdk=true;allowance=3;}
                last=idx;
                assert(d1_host_sample(&f,t,sdk,idx,i>=70));
                if(i>95) {
                    d1_frame_monitor_t copy=f;
                    (void)d1_host_sample(&copy,t+1000,false,idx,true);
                    assert(!d1_host_sample(&copy,t+2000,false,idx,true));
                }
            }
            assert(f.conflicts>480 && !f.captured);
        }
        return 0;
    }
    if(!strcmp(which,"sof_cadence")){
        d1_frame_monitor_t f={0};
        // Host frames straddle tick boundaries. Occasional SDK negatives
        // coincide with a 0 delta one cycle after a +2 observation.
        for(unsigned i=1;i<=120000;i++){
            bool sdk=(i%40)!=1 || i<40;
            unsigned idx=(i&~1u)&2047u;
            assert(d1_host_sample(&f,1000LL*i,sdk,idx,true));
        }
        assert(f.conflicts==2999);
        unsigned last=f.index;
        assert(d1_host_sample(&f,120001000,false,last,true));
        assert(!d1_host_sample(&f,120002000,false,last,true));
        assert(!d1_host_sample(&f,120003000,true,last,true));
        return 0;
    }
    if(!strcmp(which,"sof_index")){
        d1_frame_monitor_t f={0};
        assert(d1_host_sample(&f,1000,true,2046,true));
        assert(d1_host_sample(&f,2000,true,2047,true));
        assert(d1_host_sample(&f,3000,false,0,true));
        assert(f.conflicts==1 && f.confirmed==2);
        d1_frame_monitor_t repeat=f;
        // Current host remains physically present through a missed poll.
        assert(d1_host_sample(&repeat,4000,false,0,true));
        assert(!d1_host_sample(&repeat,5000,false,0,true));
        uint32_t first_loss=repeat.edge;
        assert(repeat.captured && first_loss);
        d1_host_sample(&repeat,6000,true,1,true);
        d1_host_sample(&repeat,7000,false,2,true);
        assert(repeat.edge==first_loss);
        repeat=f;
        assert(!d1_host_sample(&repeat,4000,false,3,true));
        repeat=f;
        assert(!d1_host_sample(&repeat,4000,false,1,false));
        repeat=f;
        assert(!d1_host_sample(&repeat,4700,false,1,true));
        assert(d1_host_sample(&f,4002,false,1,true));
        assert(d1_host_sample(&f,5002,false,2,true));
        // Reproduce sustained edge aliasing, SDK disagreement bursts and
        // 11-bit wrap. Every possible stop point is tested on a copy.
        f=(d1_frame_monitor_t){0};
        for(unsigned i=1;i<=1200000;i++){
            bool sdk=i<16 || (i%32)>6;
            int64_t at=1000LL*i+((i%3)==0?48:-48);
            unsigned ix=(i<16 || i%80<40 ? i : (i&~1u))&2047u;
            assert(d1_host_sample(&f,at,sdk,ix,true));
            if (i>16) {
                repeat=f;
                (void)d1_host_sample(&repeat,at+1000,false,ix,true);
                assert(!d1_host_sample(&repeat,at+2000,false,ix,true));
                repeat=f;
                (void)d1_host_sample(&repeat,at+1000,true,ix,true);
                (void)d1_host_sample(&repeat,at+2000,true,ix,true);
                assert(!d1_host_sample(&repeat,at+3000,true,ix,true));
            }
        }
        f=(d1_frame_monitor_t){0};
        d1_host_sample(&f,1000,true,10,true);
        d1_host_sample(&f,2000,true,11,true);
        d1_host_sample(&f,3000,true,13,true);
        assert(d1_host_sample(&f,4000,false,13,true));
        d1_frame_monitor_t cadence=f;
        assert(d1_host_sample(&cadence,5000,false,14,true));
        assert(d1_host_sample(&cadence,6000,false,15,true));
        assert(d1_host_sample(&cadence,7000,false,15,true));
        assert(!d1_host_sample(&cadence,8000,false,15,true));
        cadence=f;
        assert(!d1_host_sample(&cadence,5000,false,13,true));
        cadence=f;
        assert(!d1_host_sample(&cadence,5000,false,14,false));
        cadence=f;
        assert(!d1_host_sample(&cadence,6400,false,14,true));
        assert(d1_host_sample(&f,5000,true,14,true));
        assert(d1_host_sample(&f,6000,true,14,true));
        assert(d1_host_sample(&f,7000,true,14,true));
        assert(!d1_host_sample(&f,8000,true,14,true));
        for(int i=0;i<6;i++){
            f=(d1_frame_monitor_t){0};
            d1_host_sample(&f,1000,true,10,true);
            d1_host_sample(&f,2000,true,i==5?10:11,true);
            unsigned idx[]={11,15,12,12,6,12};
            assert(!d1_host_sample(&f,i==2?4100:3000,false,idx[i],i!=3));
            assert(!f.conflicts);
        }
        // When SOFs cease in a live session the unchanged index cannot
        // mask a negative, and reconnect never unlatches the fault.
        tick(130);open_panel();
        f=(d1_frame_monitor_t){0};
        d1_host_sample(&f,2000,true,11,true);
        d1_host_sample(&f,3000,true,12,true);
        d1_host_sample(&f,4000,true,13,true);
        d1_host_sample(&f,5000,true,13,true);
        usb=d1_host_sample(&f,6000,false,13,true)?D1_USB_ACTIVE:D1_USB_SUSPENDED;
        tick(1);locked("suspended");
        usb=D1_USB_ACTIVE;tick(15);locked("suspended");return 0;
    }
    if(!strncmp(which,"d15_",4)) {source_test(which+4);return 0;}
    if(!strncmp(which,"resume_",7)) {resume_test(which+7);return 0;}
    bad_id=true; tick(4); dark();
    assert(status().reg08==-1 && d1_power_request(true)!=ESP_OK);
    bad_id=false; tick(18); dark();
    assert(status().ina219 && status().cc_ma==3000);
    if(!MANUAL_POWER_ALLOWED) {
        assert(d1_power_request(true)!=ESP_OK && !strcmp(status().reason,"not_authorized"));
        assert(!d1_power_wifi_allowed()); // still within initial discharge interval
        tick(130); dark(); assert(!starts);
        assert(d1_power_wifi_allowed() && d1_power_ota_allowed());
        assert(status().sample_time_us>0 && !status().power_session);
        u7_mem[8]=0; tick(2); assert(d1_power_wifi_allowed() && !status().greeting_allowed && status().cc_ma==0);
        u7_mem[8]=0x10; tick(2); assert(d1_power_wifi_allowed());
        residual_mv=800; tick(1); assert(!d1_power_ota_allowed());
        residual_mv=0; tick(1); assert(d1_power_ota_allowed());
        falling(39); assert(!d1_power_wifi_allowed()); pins[39]=true;
        tick(2); assert(d1_power_wifi_allowed());
        usb=D1_USB_UNKNOWN; tick(1); assert(!d1_power_wifi_allowed());
        usb=D1_USB_ACTIVE; tick(2); assert(d1_power_wifi_allowed());
        no_adc=true; tick(1); assert(!d1_power_wifi_allowed() && !d1_power_ota_allowed());
        dark(); return 0;
    }
    if(!strcmp(which,"autoplay")) {
        assert(!d1_power_keep_greeting(status().power_session));
        open_panel();
        uint32_t session=status().power_session;
        for(int i=0;i<80;i++){
            tick(60);assert(scanning && status().ledpwr);
            assert(!d1_power_keep_greeting(session+1));
            assert(d1_power_keep_greeting(session));
        }
        tick(399);assert(scanning);
        assert(!d1_power_keep_greeting(session+1));
        tick(1);assert(!scanning && !pins[16] && !pins[48]);
        assert(!d1_power_keep_greeting(session));
        tick(130);dark();assert(starts==1);
        return 0;
    }
    if(!strcmp(which,"bench_timeout")) {
        int64_t begin=clock_us;
        open_panel();
        while(clock_us-begin<11995000) tick(1);
        assert(scanning);
        tick(1); assert(!scanning && !pins[16] && !pins[48] && pins[47]);
        tick(130); dark();
        assert(!status().fault_latched && starts==1);
        tick(120); dark(); assert(starts==1);
        return 0;
    }
    if(!strcmp(which,"gate")) {
        usb=D1_USB_UNKNOWN; tick(2); assert(d1_power_request(true)!=ESP_OK);
        usb=D1_USB_SUSPENDED; tick(2); assert(d1_power_request(true)!=ESP_OK);
        usb=D1_USB_ACTIVE;
        const uint8_t bad[]={0xc2,0xf2,0x20};
        for(size_t i=0;i<sizeof(bad);++i) {
            u7_mem[8]=bad[i]; tick(2); assert(d1_power_request(true)!=ESP_OK); dark();
        }
        u7_mem[8]=0xd0; tick(1); assert(d1_power_request(true)!=ESP_OK);
        tick(1); assert(status().cc_ma==1500);
        open_panel(); tick(5); assert(starts==1 && d1_power_take_peak_ua()==4000);
        int64_t t=clock_us;
        assert(d1_power_request(false)==ESP_OK && clock_us-t>=600000 && !status().fault_count);
        falling(35); tick(2); dark(); assert(!status().arm_fall_count);
        open_panel(); residual_mv=720;
        assert(d1_power_request(false)==ESP_ERR_INVALID_STATE); locked("discharge_timeout");
        assert(d1_power_request(false)==ESP_OK); // idempotent with a pre-existing fault
        tick(125); assert(d1_power_reset()!=ESP_OK);
        residual_mv=0; clear_fault();
    } else if(!strcmp(which,"source")) {
        open_panel(); u7_mem[8]=0x10; tick(1); locked("cc_changed"); clear_fault();
        open_panel(); u7_mem[9]^=0x20; tick(1); locked("cc_changed"); clear_fault();
        open_panel(); u7_mem[9]|=0x10; falling(8); locked("cc_changed"); clear_fault();
        assert(acks==1 && (u7_mem[9]&7)==5);
        // Polling also revokes if the GPIO interrupt was missed.
        open_panel(); u7_mem[9]|=0x10; tick(1); locked("cc_changed"); clear_fault();
        assert(acks==2);
        open_panel(); usb=D1_USB_SUSPENDED; tick(1); locked("suspended");
        usb=D1_USB_ACTIVE; clear_fault(); open_panel(); falling(39); locked("pg_low");
        pins[39]=true; clear_fault();
        open_panel(); clock_us+=101000; d1_power_set_usb_state(usb); locked("usb_unknown");
        clear_fault();
        open_panel(); clock_us+=21000; step(); locked("ina_invalid");
    } else if(!strcmp(which,"arm")) {
        pins[35]=true; tick(1); locked("arm_stuck_high");
        pins[35]=false; clear_fault();
        no_feedback=true; assert(d1_power_request(true)!=ESP_OK); locked("arm_wait_timeout");
        no_feedback=false; clear_fault(); assert(!starts);
        for(int i=0;i<18;++i) {
            open_panel(); falling(35); pins[35]=true; locked("arm_fell");
            assert(status().arm_fall_count==(unsigned)(i+1));
            pins[35]=false; clear_fault();
        }
        d1_power_fault_t e;
        assert(d1_power_next_fault(0,&e) && e.seq==5 && e.sample_arm_fb==1 && e.sample_cc_ma==3000);
        assert(!strcmp(e.prior_state,"ready") && !strcmp(e.reason,"arm_fell"));
        open_panel(); pins[35]=false; tick(1); locked("arm_lost");
    } else if(!strcmp(which,"sensor")) {
        open_panel(); no_adc=true; tick(1); locked("ina_invalid"); assert(!status().ina219);
        no_adc=false; clear_fault();
        for(int i=0;i<2;i++) {
            open_panel(); flags=i?3:0; tick(1); locked("ina_invalid");
            flags=2; clear_fault();
        }
        open_panel(); adc_raw=2400; tick(1); locked("current_fault"); adc_raw=20; clear_fault();
        open_panel(); adc_mv=3100; tick(1); locked("rail_lost"); adc_mv=3300; clear_fault();
        adc_raw=100; assert(d1_power_request(true)!=ESP_OK); locked("ramping_timeout");
        adc_raw=20; clear_fault();
        bad_start=true; assert(d1_power_request(true)!=ESP_OK); locked("scan_stopped");
        bad_start=false; clear_fault(); open_panel(); scanning=false; tick(1); locked("scan_stopped");
    } else abort();
    return 0;
}
