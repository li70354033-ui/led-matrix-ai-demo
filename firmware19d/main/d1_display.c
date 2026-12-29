#include "d1_display.h"
#include "d1_pattern.h"
#include "d1_scan.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>
#include <stdlib.h>

static SemaphoreHandle_t lock;
static d1_render_image_t src;
static d1_render_motion_t motion;
_Static_assert(D1_RENDER_TEXT_STORAGE >= D1_RENDER_H * ((D1_RENDER_MAX_WIDTH+7)/8),
               "pixel buffer must also hold the largest local bitmap");
static uint8_t pixels[D1_RENDER_TEXT_STORAGE], last[96];
static int64_t epoch, paused_at;
static d1_pattern_t test;
static bool pending, use_scanner, from_cloud, probe;
static int64_t probe_at, saved_elapsed;
static bool saved_paused;
static uint32_t content_id, incoming_id;

/* The overlay owns neither the base pixels nor their time origin. Status and
 * snapshots keep inspecting the underlying content for autoplay safety. */
typedef struct {
    d1_ui_kind_t kind;
    int64_t start;
    d1_render_image_t label;
    uint8_t ink[D1_RENDER_FRAME_BYTES];
    uint8_t frame[D1_RENDER_FRAME_BYTES];
} overlay_t;
static overlay_t ui;
// The preview has its own immutable pixels. The normal playhead and the
// source image remain live even on a failed save, an exit or a timeout.
static uint8_t *preview_ink;
static d1_render_motion_t preview_motion;
static bool preview_matrix;
static d1_render_motion_t movie(unsigned width,const d1_play_t *p,bool matrix)
{
    return (d1_render_motion_t){.speed=p->speed,.right=p->right,.force=p->force || !matrix,
        .gap=matrix?(width<=48?6u:53u):5u};
}
static uint64_t playback_time(unsigned width,const d1_render_motion_t *m,uint64_t t)
{
    if (width<=48 && !m->force) return t;
    // Start with exactly one column entering the display. For forced short
    // messages compensate the renderer's centre margin and implicit gap.
    unsigned margin=width<48?(48-width)/2:0;
    unsigned offset=m->right?(54+width+53-margin)%(width+53):width+6+margin;
    return t+((uint64_t)offset*1000000+m->speed-1)/m->speed;
}
// The underlying content_id is intentionally stable. Require an actual row-0
// commit before returning to normal duty; IDs alone can't prove the UI is gone.
static bool returning, scrub;
static uint32_t return_ticket, scrub_ticket;

static void ui_zero(void *buf, size_t n)
{
    volatile uint8_t *p = buf;
    while (n--) *p++ = 0;
}

static bool ui_private(void)
{
    return ui.kind == D1_UI_AP || ui.kind == D1_UI_MAILBOX;
}

static bool ui_digits(const char *s, unsigned n)
{
    if (!s) return false;
    for (unsigned i = 0; i < n; ++i)
        if (s[i] < '0' || s[i] > '9') return false;
    return !s[n];
}

// 3 x 5 numerals, with a wider pitch on the hotspot name line.
// Row 0 is at the top, and column 0 occupies the most significant bit.
static void ui_dot(uint8_t *dst, unsigned x, unsigned y)
{
    if (x < 48 && y < 16) dst[6*y + (x >> 3)] |= (uint8_t)(0x80u >> (x & 7));
}
static void ui_tiny(uint8_t *dst, const char *s, unsigned x, unsigned y, unsigned pitch)
{
    static const char *const forms[] = {
        "75557","26227","71747","71717","55711",
        "74717","74757","71111","75757","75717"
    };
    for (; *s; ++s, x += pitch) {
        const char *g = *s == 'D' ? "65556" : *s == '-' ? "00700" :
                        *s == 'W' ? "55575" : *s == 'I' ? "72227" :
                        *s == 'F' ? "74744" :
                        *s >= '0' && *s <= '9' ? forms[*s - '0'] : "00000";
        for (unsigned j=0; j<5; ++j)
            for (unsigned i=0; i<3; ++i)
                if (((unsigned)g[j]-'0') & (4u >> i))
                    ui_dot(dst, x+i, y+j);
    }
}

// Pixel designs shared with the accepted D1-18 48 x 16 interaction prototype.
static const uint8_t numeral[10][7]={
    {14,17,17,17,17,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14}
};

static void ui_progress(uint8_t *dst,bool hold,unsigned value)
{
    static const uint16_t strokes[8][12]={
        {0x080,0x040,0x3fe,0x202,0x202,0x3fe,0x200,0x2fe,0x282,0x482,0x8fe,0x000}, // 启
        {0x008,0x788,0x008,0x03e,0xf8a,0x20a,0x20a,0x492,0x492,0xfa2,0x04c,0x000}, // 动
        {0x000,0x7fc,0x000,0x000,0xffe,0x080,0x100,0x210,0x408,0x7fc,0x002,0x000}, // 云
        {0x410,0xe92,0x092,0xafe,0xa00,0xafe,0x420,0x4fe,0x6aa,0xcaa,0x0aa,0x000}, // 端
        {0x040,0xffe,0x514,0x4e4,0x514,0x7fc,0x080,0xffe,0x922,0xbf2,0x80e,0x000}, // 离
        {0x210,0x414,0x51e,0xae8,0xf08,0x41e,0x4e8,0xf0c,0x018,0x366,0xc82,0x000}, // 线
        {0x438,0x228,0x028,0xe4e,0x280,0x27c,0x244,0x228,0x310,0x26c,0x082,0x000}, // 设
        {0x7fc,0x4a4,0x7fc,0x040,0xffe,0x040,0x3f8,0x208,0x3f8,0x208,0xffe,0x000}, // 置
    };
    static const uint32_t wifi[9]={0x414fa,0x41080,0x41482,0x49482,0x494f2,0x49482,0x49482,0x2a482,0x14482};
    static const unsigned row[9]={0,1,1,2,3,4,5,5,6};
    unsigned step=hold?value/20:value==4?3:value;
    unsigned count=hold?5:3;
    for (unsigned y=0;y<9;++y) {
        for (unsigned x=0;x<5;++x) {
            if (numeral[step][row[y]] & (16u>>x)) ui_dot(dst,1+x,2+y);
            if (numeral[count][row[y]] & (16u>>x)) ui_dot(dst,14+x,2+y);
        }
        ui_dot(dst,11-y/2,2+y);
    }
    if (!hold && value==2) {
        for (unsigned y=0;y<9;++y)
            for (unsigned x=0;x<19;++x)
                if (wifi[y]&(1u<<(18-x))) ui_dot(dst,24+x,y+2);
    } else {
        unsigned idx=hold?6:value==1?0:value==3?2:4;
        for (unsigned y=0;y<12;++y)
            for (unsigned x=0;x<24;++x)
                if (strokes[idx+x/12][y] & (2048u>>(x%12))) ui_dot(dst,22+x,1+y);
    }
    unsigned bar=hold?(46*value+50)/100:(46*step+1)/3;
    for (unsigned x=1;x<=bar || x==1;++x) {ui_dot(dst,x,14);ui_dot(dst,x,15);}
}

static void ui_block(uint8_t *dst,unsigned x,unsigned y)
{
    ui_dot(dst,x,y);ui_dot(dst,x+1,y);
    ui_dot(dst,x,y+1);ui_dot(dst,x+1,y+1);
}

static void ui_clock(uint8_t *dst,unsigned value)
{
    static const unsigned origin[4]={1,12,26,37};
    unsigned minute=value ? value/2-1 : 0;
    unsigned num[4]={minute/600,(minute/60)%10,(minute%60)/10,minute%10};
    for (unsigned n=0;n<4;++n) {
        if (!value) {
            for (unsigned x=1;x<9;x+=2) ui_block(dst,origin[n]+x,7);
            continue;
        }
        for (unsigned y=0;y<7;++y)
            for (unsigned x=0;x<5;++x)
                if (numeral[num[n]][y] & (16u>>x)) ui_block(dst,origin[n]+2*x,1+2*y);
    }
    if (!value || (value&1)) {ui_block(dst,23,5);ui_block(dst,23,10);}
}

static void ui_animate(uint64_t us)
{
    uint8_t *dst=ui.frame;
    memset(dst,0,D1_RENDER_FRAME_BYTES);
    ui_tiny(dst,"WIFI",16,1,4);
    for (unsigned i=0;i<=(us/200000)%3;++i) ui_block(dst,17+6*i,10);
}

static bool ui_ticket_passed(uint32_t actual, uint32_t wanted)
{
    // Committed frames can skip superseded submissions. Ticket zero is reserved.
    return actual && wanted && (uint32_t)(actual - wanted) < UINT32_C(0x80000000);
}

static void ui_handoff(uint32_t committed)
{
    if (returning && ui_ticket_passed(committed, return_ticket)) {
        returning = false;
        return_ticket = 0;
    }
    if (scrub && ui_ticket_passed(committed, scrub_ticket)) {
        // The replacement has reached the front. Overwrite the former front,
        // which may still contain a private prompt, even for a static next scene.
        scrub = false;
        scrub_ticket = 0;
        pending = true;
    }
}

static void changed(void)
{
    if (++content_id == 0) ++content_id;
    pending=true;
}

static void begin(void)
{
    epoch=esp_timer_get_time();
    paused_at=0;
    changed();
}

static bool publish(void)
{
    if (probe) return true;
    uint64_t elapsed=(paused_at ? paused_at : esp_timer_get_time())-epoch;
    uint8_t frame[96];
    if (test.id) d1_pattern_frame(test,elapsed,frame);
    else {
        if (from_cloud && motion.gap==(src.width<=48?6u:53u))
            elapsed=playback_time(src.width,&motion,elapsed);
        if (d1_render_frame(&src,&motion,elapsed,frame)!=D1_RENDER_OK) return false;
    }
    if (memcmp(last,frame,96)) {
        memcpy(last,frame,96);
        // Keep the hidden playhead current without re-submitting a static overlay
        // for each scrolled column. A new content_id always sets pending.
        if (ui.kind == D1_UI_NONE) pending=true;
    }
    // A pending transfer can span the row-15 handoff. Never modify a buffer
    // owned by the scanner. A newer complete frame may replace an old request.
    const uint8_t *transfer = last;
    if (ui.kind != D1_UI_NONE) {
        if (ui.kind==D1_UI_PREVIEW) {
            uint64_t t=esp_timer_get_time()-ui.start;
            if (preview_matrix) t=playback_time(ui.label.width,&preview_motion,t);
            if (d1_render_frame(&ui.label,&preview_motion,t,frame)!=D1_RENDER_OK) return false;
            if (memcmp(ui.frame,frame,sizeof(frame))) {
                memcpy(ui.frame,frame,sizeof(frame)); pending=true;
            }
        } else if (ui.kind == D1_UI_WAIT) {
            memcpy(frame, ui.frame, sizeof(frame));
            ui_animate((uint64_t)(esp_timer_get_time()-ui.start));
            if (memcmp(frame, ui.frame, sizeof(frame))) pending = true;
        }
        transfer = ui.frame;
    }
    if (!use_scanner) return true; // logical display remains queryable if hardware init failed
    if (returning || scrub) ui_handoff(d1_scan_committed(NULL));
    if (pending) {
        uint32_t sent = 0;
        pending = d1_scan_submit_tagged(transfer,content_id,&sent) != ESP_OK;
        if (!pending) {
            if (returning && !return_ticket) return_ticket = sent;
            if (scrub && !scrub_ticket) scrub_ticket = sent;
        }
    }
    return !pending;
}

static bool set_overlay(d1_ui_kind_t kind, const char *a, const char *b, unsigned value, const uint8_t *game)
{
    if (!lock || (game ? kind!=D1_UI_GAME :
                  ((unsigned)kind>D1_UI_TEXT && kind!=D1_UI_MAILBOX))) return false;
    if (kind != D1_UI_NONE) {
        // The controller serializes all brightness transitions. In addition,
        // refuse a live high-duty start; never acquire a bus mutex under lock.
        d1_scan_stats_t st;
        d1_scan_get_stats(&st);
        if (st.brightness > 8 || st.faulted) return false;
    }
    if (b) return false; // Never accept a password or secondary line.
    const char *label = NULL;
    switch (kind) {
    case D1_UI_AP:
        if (!a || strncmp(a,"D1-",3) || !ui_digits(a+3,4)) return false;
        break;
    case D1_UI_TEXT:
        if (!a || !*a || strlen(a)>12) return false;
        label=a;
        break;
    case D1_UI_MAILBOX:
        // The font guarantees 8 columns per printable ASCII character.
        // Never convert to an integer: each position, including zero, matters.
        if (!a) return false;
        if (!strcmp(a,"WAIT")) label="取码中";
        else if (!strcmp(a,"OFF")) label="未联网";
        else if (!strcmp(a,"RETRY")) label="请重试";
        else if (ui_digits(a,6)) label=a;
        else return false;
        break;
    case D1_UI_GAME:
        if (!game) return false;
        break;
    case D1_UI_CLOCK:
        if (value==1 || value>2881) return false;
        break;
    case D1_UI_HOLD:
        if (!value || value>100) return false;
        break;
    case D1_UI_BOOT:
        if (!value || value>4) return false;
        break;
    default:
        break;
    }
    // Resolve labels before taking the display lock. Failed requests must not
    // erase an existing prompt or modify the base pixels.
    uint8_t ink[sizeof(ui.ink)];
    d1_render_image_t img = {0};
    if (label && (d1_render_text(&img, ink, sizeof(ink), (const uint8_t *)label,
                                 strlen(label)) != D1_RENDER_OK ||
                  img.width>48)) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (kind == D1_UI_NONE && ui.kind == D1_UI_NONE) {
        xSemaphoreGive(lock);
        return true;
    }
    if (probe || test.id) {
        if (kind==D1_UI_MAILBOX) ui_zero(ink,sizeof(ink));
        xSemaphoreGive(lock);
        return false;
    }
    if (kind==D1_UI_MAILBOX && ui.kind==kind && img.bytes==ui.label.bytes &&
        !memcmp(ink,ui.ink,img.bytes)) {
        ui_zero(ink,sizeof(ink));
        xSemaphoreGive(lock);
        return true;
    }
    if (game && ui.kind==D1_UI_GAME && !memcmp(ui.frame,game,96)) {
        xSemaphoreGive(lock);
        return true;
    }
    // Enter the visible message at its beginning after boot or a business switch.
    // Keep its playhead running behind fleeting notices or hotspot previews.
    if (kind==D1_UI_NONE && (ui.kind==D1_UI_BOOT || ui.kind==D1_UI_CLOCK || ui.kind==D1_UI_GAME) && !paused_at)
        epoch=esp_timer_get_time();
    if (ui_private()) {
        scrub = use_scanner;
        scrub_ticket = 0;
    }
    if (preview_ink) {
        ui_zero(preview_ink,ui.label.bytes);
        free(preview_ink);
        preview_ink=NULL;
    }
    ui_zero(&ui,sizeof(ui));
    ui.kind = kind;
    ui.start = esp_timer_get_time();
    returning = use_scanner && kind == D1_UI_NONE;
    return_ticket = 0;
    if (label) {
        memcpy(ui.ink, ink, img.bytes);
        if (kind==D1_UI_MAILBOX) ui_zero(ink,sizeof(ink));
        ui.label = img;
        ui.label.pixels = ui.ink;
    }
    if (game) {
        memcpy(ui.frame,game,96);
    } else if (kind == D1_UI_AP) {
        ui_tiny(ui.frame,a,4,1,6);
        ui_tiny(ui.frame,"192 168 4 1",2,10,4);
        ui_dot(ui.frame,15,14);ui_dot(ui.frame,31,14);ui_dot(ui.frame,39,14);
    } else if (kind == D1_UI_CLOCK) {
        ui_clock(ui.frame,value);
    } else if (kind == D1_UI_BOOT || kind == D1_UI_HOLD) {
        ui_progress(ui.frame,kind==D1_UI_HOLD,value);
    } else if (kind == D1_UI_TEXT || kind == D1_UI_MAILBOX) {
        (void)d1_render_frame(&ui.label,NULL,0,ui.frame);
    }
    pending = true;
    publish(); // On a frozen scanner handoff, the regular renderer retries.
    xSemaphoreGive(lock);
    return true;
}

bool d1_display_ui(d1_ui_kind_t kind, const char *a, const char *b, unsigned value)
{
    return set_overlay(kind,a,b,value,NULL);
}
bool d1_display_game(const uint8_t frame[96])
{
    return frame && set_overlay(D1_UI_GAME,NULL,NULL,0,frame);
}

bool d1_display_preview(const uint8_t *utf8,size_t n,const d1_play_t *play)
{
    if (!lock || !d1_play_valid(play) || (n && !utf8) || n>D1_RENDER_MAX_TEXT) return false;
    d1_scan_stats_t st;
    d1_scan_get_stats(&st);
    if (!st.running || st.brightness>8 || st.faulted) return false;
    uint8_t *buf=malloc(D1_RENDER_TEXT_STORAGE);
    if (!buf) return false;
    d1_render_image_t next={0};
    if (n && d1_render_text(&next,buf,D1_RENDER_TEXT_STORAGE,utf8,n)!=D1_RENDER_OK) {
        free(buf);return false;
    }
    xSemaphoreTake(lock,portMAX_DELAY);
    if (test.id || probe || (!n && (!src.pixels || src.bytes>D1_RENDER_TEXT_STORAGE))) {
        xSemaphoreGive(lock);ui_zero(buf,next.bytes);free(buf);return false;
    }
    if (!n) {
        next=src;
        memcpy(buf,src.pixels,src.bytes);
        next.pixels=buf;
    }
    if (preview_ink) {ui_zero(preview_ink,ui.label.bytes);free(preview_ink);}
    if (ui_private()) {scrub=use_scanner;scrub_ticket=0;}
    ui_zero(&ui,sizeof(ui));
    ui.kind=D1_UI_PREVIEW;
    ui.start=esp_timer_get_time();
    ui.label=next;
    preview_ink=buf;
    preview_matrix=n || from_cloud;
    preview_motion=movie(next.width,play,preview_matrix);
    returning=false;
    return_ticket=0;
    pending=true;
    publish();
    xSemaphoreGive(lock);
    return true;
}

bool d1_display_play(const d1_play_t *play,bool pause)
{
    if (!d1_play_valid(play) || !lock) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    bool ok=!test.id && !probe && src.pixels;
    if (ok) {
        motion=movie(src.width,play,from_cloud);
        begin();
        if (pause) paused_at=epoch;
        publish();
    }
    xSemaphoreGive(lock);
    return ok;
}

static void render_task(void *param)
{
    (void)param;
    int64_t next=esp_timer_get_time();
    for (;;) {
        xSemaphoreTake(lock,portMAX_DELAY);
        d1_scan_mark("render",true);
        bool ok=publish();
        unsigned rate=ui.kind==D1_UI_PREVIEW?preview_motion.speed:motion.speed;
        d1_scan_mark("render",false);
        xSemaphoreGive(lock);
        int64_t now=esp_timer_get_time();
        if (!ok) next=now+1000;
        else { next+=(rate>60?6000:16667); if (next<=now) next=now+1000; }
        vTaskDelay((TickType_t)((next-now+999)/1000));
    }
}

bool d1_display_init(bool scanner_ready)
{
    use_scanner=scanner_ready;
    lock=xSemaphoreCreateMutex();
    if (!lock) return false;
    const uint8_t greeting[]={0xe6,0xac,0xa2,0xe8,0xbf,0x8e};
    if (d1_render_text(&src,pixels,sizeof(pixels),greeting,sizeof(greeting))!=D1_RENDER_OK) return false;
    motion=d1_render_default_motion;
    begin();
    uint8_t expected[96];
    if (!publish() || !d1_render_welcome(expected) || memcmp(expected,last,96)) return false;
    return xTaskCreatePinnedToCore(render_task,"d1_render",4096,NULL,5,NULL,0)==pdPASS;
}

void d1_display_status(d1_display_status_t *out)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    out->mode=probe?"selftest":test.id?"test":(src.width>48 || motion.force)?"scroll":"static";
    out->selftest=probe;
    out->cloud=from_cloud && !probe && !test.id;
    out->content_id=probe ? 0 : content_id;
    out->incoming_id=out->cloud ? incoming_id : 0;
    ui_handoff(d1_scan_committed(&out->committed_id));
    out->paused=paused_at!=0;
    out->speed=motion.speed;
    out->force=motion.force;
    out->right=motion.right;
    out->width=test.id || probe ? 48 : src.width;
    out->overlay = ui.kind != D1_UI_NONE;
    out->overlay_busy = out->overlay || returning;
    out->pending=pending;
    if (ui_private()) memset(out->frame,0,sizeof(out->frame));
    else memcpy(out->frame,out->overlay ? ui.frame : last,sizeof(out->frame));
    out->base_on_count = 0;
    for (unsigned i=0;i<96;i++)
        for (unsigned b=last[i]; b; b&=b-1) ++out->base_on_count;
    xSemaphoreGive(lock);
    out->on_count=0;
    for (unsigned i=0;i<96;i++)
        for (unsigned b=out->frame[i]; b; b&=b-1) ++out->on_count;
}

static const char *set_text(const uint8_t *str, size_t len, bool cloud,const d1_play_t *play)
{
    if (!str || !len || len>D1_RENDER_MAX_TEXT || memchr(str,0,len)) return "invalid text";
    xSemaphoreTake(lock,portMAX_DELAY);
    if (probe || (cloud && test.id)) {
        xSemaphoreGive(lock);
        return "local test busy";
    }
    d1_render_result_t rc=d1_render_text(&src,pixels,sizeof(pixels),str,len);
    if (rc==D1_RENDER_OK) {
        if (cloud) motion=movie(src.width,play,true);
        else motion.gap=d1_render_default_motion.gap;
        test.id=0; from_cloud=cloud; begin();
        incoming_id=cloud ? content_id : 0;
        publish();
    }
    xSemaphoreGive(lock);
    return rc==D1_RENDER_OK?NULL:d1_render_reason(rc);
}

const char *d1_display_text(const char *str)
{
    return set_text((const uint8_t *)str,str ? strlen(str) : 0,false,NULL);
}

const char *d1_display_cloud_text(const uint8_t *utf8, size_t len)
{
    d1_play_t p=D1_PLAY_DEFAULT;
    return set_text(utf8,len,true,&p);
}

const char *d1_display_incoming(const uint8_t *utf8,size_t len,const d1_play_t *play)
{
    if (!d1_play_valid(play)) return "invalid_settings";
    return set_text(utf8,len,true,play);
}

const char *d1_display_bitmap(unsigned width, const uint8_t *data, size_t bytes)
{
    d1_render_image_t img;
    d1_render_result_t rc=d1_render_bitmap(&img,width,data,bytes);
    if (rc!=D1_RENDER_OK) return d1_render_reason(rc);
    xSemaphoreTake(lock,portMAX_DELAY);
    if (!probe) {
        memcpy(pixels,data,bytes);
        if (width&7) {
            unsigned stride=(width+7)/8;
            for (unsigned y=1;y<=16;y++) pixels[y*stride-1]&=(uint8_t)(0xffu<<(8-(width&7)));
        }
        src=img;
        motion.gap=d1_render_default_motion.gap;
        src.pixels=pixels;
        from_cloud=false;
        test.id=0;
        begin();
        publish();
    }
    bool busy=probe;
    xSemaphoreGive(lock);
    return busy?"local test busy":NULL;
}

bool d1_display_snapshot(uint8_t *dst, size_t capacity, unsigned *width, d1_render_motion_t *m)
{
    if (!dst || !width || !m) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    bool ok=src.pixels && src.bytes<=capacity;
    if (ok) {
        memcpy(dst,src.pixels,src.bytes);
        *width=src.width;
        *m=motion;
    }
    xSemaphoreGive(lock);
    return ok;
}

bool d1_display_local_busy(void)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    bool busy=probe || test.id;
    xSemaphoreGive(lock);
    return busy;
}

const char *d1_display_test(const char *str)
{
    d1_pattern_t sel;
    if (!d1_pattern_parse(str,&sel)) return "invalid pattern";
    xSemaphoreTake(lock,portMAX_DELAY);
    if (probe || ui.kind != D1_UI_NONE || returning) {xSemaphoreGive(lock); return "local test busy";}
    if (!test.id) {
        saved_elapsed=(paused_at ? paused_at : esp_timer_get_time())-epoch;
        saved_paused=paused_at!=0;
    }
    test=sel; begin(); publish();
    xSemaphoreGive(lock);
    return NULL;
}

const char *d1_display_restore(void)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    if (probe) {xSemaphoreGive(lock); return "local test busy";}
    if (test.id) {
        test.id=0;
        int64_t now=esp_timer_get_time();
        epoch=now-saved_elapsed;
        paused_at=saved_paused ? now : 0;
        changed();
        publish();
    }
    xSemaphoreGive(lock);
    return NULL;
}

// Arm at phase zero under the display lock. The first visible column
// starts at x=47. The existing supervisor resumes after scan commit.
void d1_display_marquee(unsigned gap)
{
    if (gap>D1_RENDER_MAX_WIDTH) return;
    xSemaphoreTake(lock,portMAX_DELAY);
    if (!probe) {
        motion=(d1_render_motion_t){.speed=30,.gap=gap,.right=false,.force=true};
        test.id=0;
        begin();
        paused_at=epoch;
        publish();
    }
    xSemaphoreGive(lock);
}

void d1_display_motion(unsigned speed, bool right, bool force)
{
    if (speed<30 || speed>120) return;
    xSemaphoreTake(lock,portMAX_DELAY);
    if (probe) {xSemaphoreGive(lock); return;}
    motion.gap=d1_render_default_motion.gap;
    motion.speed=speed;
    motion.right=right;
    motion.force=force;
    test.id=0; begin(); publish();
    xSemaphoreGive(lock);
}
void d1_display_pause(bool pause)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    if (probe) {xSemaphoreGive(lock); return;}
    int64_t now=esp_timer_get_time();
    if (pause && !paused_at) paused_at=now;
    else if (!pause && paused_at) { epoch+=now-paused_at; paused_at=0; }
    publish();
    xSemaphoreGive(lock);
}

bool d1_display_probe_begin(void)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    bool ok=use_scanner && !probe && ui.kind==D1_UI_NONE && !returning;
    if (ok) {
        probe=true;
        probe_at=esp_timer_get_time();
    }
    xSemaphoreGive(lock);
    return ok;
}

bool d1_display_probe_submit(const uint8_t frame[96], uint32_t *ticket)
{
    if (!frame || !ticket) return false;
    xSemaphoreTake(lock,portMAX_DELAY);
    bool ok=probe && d1_scan_submit_tagged(frame,0,ticket)==ESP_OK;
    if (ok) {
        memcpy(last,frame,96);
        pending=false;
    }
    xSemaphoreGive(lock);
    return ok;
}

void d1_display_probe_end(void)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    if (probe) {
        probe=false;
        if (!paused_at) epoch+=esp_timer_get_time()-probe_at;
        pending=true;
        publish();
    }
    xSemaphoreGive(lock);
}
