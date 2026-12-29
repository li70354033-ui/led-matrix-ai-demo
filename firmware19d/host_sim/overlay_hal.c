// Real font, renderer and overlay. The test double swaps only on explicit
// commit(), can reject a submission and can wrap the scan ticket counter.
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define D1_RENDER_HOST_TEST 1
typedef int esp_err_t, SemaphoreHandle_t, TickType_t;
enum { ESP_OK=0, ESP_FAIL, pdPASS=1, portMAX_DELAY=100 };
static int locked;
#define xSemaphoreCreateMutex() 1
#define xSemaphoreTake(m,t) assert((m) && !locked++)
#define xSemaphoreGive(m) assert((m) && --locked==0)
static void (*task_ptr)(void *);
#define xTaskCreatePinnedToCore(fn,n,z,p,h,t,c) (task_ptr=(fn),pdPASS)
static int64_t clock_us=1000;
static int64_t esp_timer_get_time(void) { return clock_us; }
static void vTaskDelay(int ticks) { clock_us += ticks*1000; }
const uint8_t *d1_test_matrix16;
size_t d1_test_matrix16_bytes;
#include "d1_render.c"
#include "d1_pattern.c"
#include "d1_display.c"

static uint8_t slots[2][96], blank[96];
static unsigned front;
static uint32_t sent, published, req_id, active_id;
static bool frozen;
static d1_scan_stats_t stats={.running=true,.brightness=4,.refresh_hz=200};
void d1_scan_get_stats(d1_scan_stats_t *out) { assert(!locked); *out=stats; }
void d1_scan_mark(const char *tag, bool on) { (void)tag; (void)on; }
esp_err_t d1_scan_submit_tagged(const uint8_t frame[96], uint32_t id, uint32_t *ticket)
{
    assert(locked || !task_ptr);
    if (frozen) return ESP_FAIL;
    memcpy(slots[front^1],frame,96);
    if (++sent==0) ++sent;
    req_id=id;
    if (ticket) *ticket=sent;
    return ESP_OK;
}
uint32_t d1_scan_committed(uint32_t *id)
{
    if (id) *id=active_id;
    return published;
}
static void commit(void)
{
    if (frozen || published==sent) return;
    front^=1;
    published=sent;
    active_id=req_id;
}
static d1_display_status_t read_status(void)
{
    d1_display_status_t result;
    memset(&result,0xa5,sizeof(result));
    d1_display_status(&result);
    return result;
}
static void update(int64_t us)
{
    clock_us+=us;
    xSemaphoreTake(lock,portMAX_DELAY);
    assert(publish()==!frozen);
    xSemaphoreGive(lock);
    commit();
}
static bool dot(const uint8_t *f,unsigned x,unsigned y)
{
    return (f[y*6+x/8] & (0x80u>>(x%8)))!=0;
}
static void glyph(unsigned x,unsigned y,const char *rows,unsigned scale)
{
    for (unsigned j=0;j<5;++j)
        for (unsigned i=0;i<3;++i)
            for (unsigned k=0;k<scale;++k)
                assert(dot(slots[front],x+i,y+j*scale+k)==!!((rows[j]-'0')&(4u>>i)));
}
static void private_status(void)
{
    d1_display_status_t s=read_status();
    assert(s.overlay && s.overlay_busy && !s.on_count);
    assert(!memcmp(s.frame,blank,96) && memcmp(slots[front],blank,96));
}
static void animation(void)
{
    d1_display_status_t base=read_status();
    assert(!d1_display_ui(D1_UI_BOOT,NULL,NULL,0));
    assert(!d1_display_ui(D1_UI_BOOT,NULL,NULL,5));
    for(unsigned v=1;v<=4;++v){
        assert(d1_display_ui(D1_UI_BOOT,NULL,NULL,v));
        commit();
        unsigned fill=v==1?15:v==2?31:46;
        for(unsigned y=14;y<16;++y)
            for(unsigned x=0;x<48;++x)
                assert(dot(slots[front],x,y)==(x>0&&x<=fill));
        assert(read_status().on_count>fill*2+20);
        uint32_t before=published;
        update(950000);
        assert(before==published);
    }
    assert(d1_display_ui(D1_UI_CLOCK,NULL,NULL,0));
    commit();
    assert(read_status().on_count==72); // four horizontal bars and a colon
    assert(!d1_display_ui(D1_UI_CLOCK,NULL,NULL,1));
    assert(!d1_display_ui(D1_UI_CLOCK,NULL,NULL,2882));
    for(unsigned minute=0;minute<1440;minute++){
        assert(d1_display_ui(D1_UI_CLOCK,NULL,NULL,2*(minute+1)+1));
        commit();
        unsigned dots=read_status().on_count;
        assert(dots>72&&dot(slots[front],23,5)&&dot(slots[front],23,10));
        assert(d1_display_ui(D1_UI_CLOCK,NULL,NULL,2*(minute+1)));
        commit();
        assert(read_status().on_count==dots-8&&!dot(slots[front],23,5)&&!dot(slots[front],23,10));
    }
    assert(d1_display_ui(D1_UI_WAIT,NULL,NULL,0));
    commit();
    unsigned dots=read_status().on_count;
    update(200000); assert(read_status().on_count==dots+4);
    update(200000); assert(read_status().on_count==dots+8);
    update(200000); assert(read_status().on_count==dots);
    for (unsigned v=1;v<=100;++v) {
        assert(d1_display_ui(D1_UI_HOLD,NULL,NULL,v));
        commit();
        unsigned fill=(46*v+50)/100;
        if(!fill)fill=1;
        for (unsigned x=0;x<48;++x) for(unsigned y=14;y<16;++y)
            assert(dot(slots[front],x,y)==(x>0&&x<=fill));
    }
    assert(d1_display_ui(D1_UI_TEXT,"已联网",NULL,0));
    commit();
    assert(read_status().on_count>0);
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    commit();
    d1_display_status_t end=read_status();
    assert(!end.overlay_busy && end.content_id==base.content_id);
    assert(!memcmp(slots[front],base.frame,96));
}
static void private_prompts(void)
{
    static const char *const digits[]={
        "75557","26227","71747","71717","55711","74717","74757","71111","75757","75717"
    };
    d1_display_status_t base=read_status();
    char name[]="D1-0042";
    assert(d1_display_ui(D1_UI_AP,name,NULL,0));
    memset(name,0,sizeof(name)); // no borrowing
    commit();
    private_status();
    assert(read_status().base_on_count==base.on_count);
    glyph(4,1,"65556",1);glyph(10,1,digits[1],1);glyph(16,1,"00700",1);
    glyph(22,1,digits[0],1);glyph(28,1,digits[0],1);
    glyph(34,1,digits[4],1);glyph(40,1,digits[2],1);
    static const char address[]="192.168.4.1";
    for(unsigned n=0;n<11;++n){
        if(address[n]=='.')glyph(2+4*n,10,"00002",1);
        else glyph(2+4*n,10,digits[address[n]-'0'],1);
    }
    assert(!d1_display_ui(D1_UI_AP,"D1-000",NULL,0));
    assert(!d1_display_ui(D1_UI_AP,"D1-0042","123456789012",0));
    assert(!d1_display_ui(D1_UI_AP,"D1-00A2",NULL,0));
    assert(!d1_display_ui(D1_UI_TEXT,"字数太多",NULL,0));
    assert(!d1_display_ui(D1_UI_HOLD,NULL,NULL,101));
    assert(ui.kind==D1_UI_AP);
    private_status();
    assert(d1_display_ui(D1_UI_TEXT,"成功",NULL,0));
    commit();
    update(17000); // force the old front out of the idle back buffer
    assert(!memcmp(slots[0],slots[1],96));
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    assert(!memcmp(blank,ui.frame,96) && !ui.label.pixels);
    commit();
    assert(!read_status().overlay_busy && !memcmp(slots[front],base.frame,96));
    assert(!d1_display_ui(D1_UI_MAILBOX,"TOO-LONG",NULL,0));
    assert(!d1_display_ui(D1_UI_MAILBOX,"松手",NULL,0));
    assert(!d1_display_ui(D1_UI_MAILBOX,"12AB56",NULL,0));
    assert(!d1_display_ui(D1_UI_MAILBOX,"12345",NULL,0));
    assert(d1_display_ui(D1_UI_MAILBOX,"OFF",NULL,0));
    assert(ui.label.width==48);
    assert(d1_display_ui(D1_UI_MAILBOX,"RETRY",NULL,0));
    assert(ui.label.width==48);
    assert(d1_display_ui(D1_UI_MAILBOX,"WAIT",NULL,0));
    assert(ui.label.width==48);
    commit();
    private_status();
    assert(d1_display_ui(D1_UI_MAILBOX,"001234",NULL,0));
    commit();
    private_status();
    assert(ui.label.width==48 && !memcmp(slots[front],ui.ink,96));
    for (unsigned i=0;i<6;i++) {
        unsigned lit=0;
        for (unsigned y=0;y<16;y++) lit|=slots[front][6*y+i];
        assert(lit);
    }
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    commit();
    update(17000);
    assert(!memcmp(slots[0],base.frame,96) && !memcmp(slots[1],base.frame,96));
    assert(!memcmp(blank,ui.frame,96) && !memcmp(blank,ui.ink,96));
}
static void commit_guard(void)
{
    d1_display_status_t orig=read_status();
    sent=published=UINT32_MAX-1;
    assert(d1_display_ui(D1_UI_AP,"D1-0001",NULL,0));
    commit();
    assert(published==UINT32_MAX);
    frozen=true;
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    assert(!memcmp(blank,ui.frame,96));
    d1_display_status_t wait=read_status();
    assert(wait.overlay_busy && !wait.overlay && wait.pending);
    assert(!memcmp(wait.frame,orig.frame,96));
    assert(!d1_display_probe_begin() && d1_display_test("border"));
    update(16000);
    frozen=false;
    xSemaphoreTake(lock,portMAX_DELAY);
    assert(publish());
    xSemaphoreGive(lock);
    assert(sent==1 && read_status().overlay_busy);
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0)); // idempotent
    assert(read_status().overlay_busy && !read_status().pending);
    commit();
    assert(!read_status().overlay_busy);
    update(16000);
    assert(!memcmp(slots[0],orig.frame,96) && !memcmp(slots[1],orig.frame,96));
    // The base may change before its first submission is latched.
    assert(d1_display_ui(D1_UI_AP,"D1-1234",NULL,0));
    commit();
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    assert(!d1_display_text("ok"));
    assert(read_status().overlay_busy && sent!=return_ticket);
    commit();
    assert(!read_status().overlay_busy);
    update(17000);
    assert(!memcmp(slots[0],slots[1],96));
}
static void guards(void)
{
    stats.brightness=15;
    assert(!d1_display_ui(D1_UI_BOOT,NULL,NULL,1));
    assert(!d1_display_ui(D1_UI_CLOCK,NULL,NULL,2));
    stats.brightness=8;
    stats.faulted=true;
    assert(!d1_display_ui(D1_UI_TEXT,"失败",NULL,0));
    stats.faulted=false;
    assert(d1_display_probe_begin());
    assert(!d1_display_ui(D1_UI_WAIT,NULL,NULL,0));
    d1_display_probe_end();
    assert(!d1_display_test("border"));
    assert(!d1_display_ui(D1_UI_WAIT,NULL,NULL,0));
    assert(!d1_display_restore());
    assert(d1_display_ui(D1_UI_WAIT,NULL,NULL,0));
    assert(!d1_display_probe_begin() && d1_display_test("border"));
}
static void playhead(void)
{
    const uint8_t msg[]="欢迎您进入AI时代";
    assert(!d1_display_cloud_text(msg,sizeof(msg)-1));
    update(700000);
    d1_display_status_t base=read_status();
    assert(base.cloud && !base.paused && base.width>48);
    uint8_t orig[256],hidden[256];
    unsigned w1,w2;
    d1_render_motion_t m1,m2;
    assert(d1_display_snapshot(orig,sizeof(orig),&w1,&m1));
    int64_t start=epoch;
    assert(d1_display_ui(D1_UI_AP,"D1-1234",NULL,0));
    uint32_t first_ap=sent;
    update(1600000);
    assert(sent==first_ap);
    private_status();
    assert(d1_display_snapshot(hidden,sizeof(hidden),&w2,&m2));
    assert(w1==w2 && !memcmp(orig,hidden,w1*2));
    assert(m1.gap==m2.gap && m1.speed==m2.speed && m1.right==m2.right && m1.force==m2.force);
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    commit();
    d1_display_status_t done=read_status();
    assert(done.cloud && !done.paused && done.content_id==base.content_id && epoch==start);
    assert(memcmp(base.frame,done.frame,96));
    d1_display_pause(true);
    d1_display_status_t held=read_status();
    assert(d1_display_ui(D1_UI_WAIT,NULL,NULL,0));
    update(1600000);
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    commit();
    done=read_status();
    assert(done.paused && !memcmp(held.frame,done.frame,96));
    assert(d1_display_ui(D1_UI_AP,"D1-0042",NULL,0));
    commit();
    assert(!d1_display_cloud_text((const uint8_t *)"ok",2));
    update(17000);
    private_status();
    assert(d1_display_ui(D1_UI_NONE,NULL,NULL,0));
    commit();
    done=read_status();
    assert(done.cloud && done.width==16 && done.content_id!=base.content_id);
    assert(!done.overlay_busy && done.on_count && !memcmp(done.frame,slots[front],96));
}
// Emit the simulated scan front buffer rather than the redacted serial fb.
static void emit_frame(d1_ui_kind_t kind,unsigned value)
{
    assert(d1_display_ui(kind,kind==D1_UI_AP?"D1-1234":NULL,NULL,value));
    commit();
    for (unsigned i=0;i<96;i++)printf("%02x",(unsigned)slots[front][i]);
    putchar('\n');
}
static void prototype(void)
{
    for(unsigned i=1;i<=4;i++)emit_frame(D1_UI_BOOT,i);
    for(unsigned i=1;i<=100;i++)emit_frame(D1_UI_HOLD,i);
    emit_frame(D1_UI_CLOCK,0);
    for(unsigned i=2;i<=2881;i++)emit_frame(D1_UI_CLOCK,i);
    emit_frame(D1_UI_AP,0);
}

int main(int argc,char **argv)
{
    static uint8_t font[245560];
    FILE *f=fopen("matrix16.bin","rb");
    assert(argc==2 && f);
    d1_test_matrix16_bytes=fread(font,1,sizeof(font),f);
    fclose(f);
    d1_test_matrix16=font;
    assert(d1_display_init(true));
    commit();
    if (!strcmp(argv[1],"animation")) animation();
    else if (!strcmp(argv[1],"private")) private_prompts();
    else if (!strcmp(argv[1],"commit")) commit_guard();
    else if (!strcmp(argv[1],"guards")) guards();
    else if (!strcmp(argv[1],"motion")) playhead();
    else if (!strcmp(argv[1],"prototype")) prototype();
    else return 2;
    assert(!locked);
    return 0;
}
