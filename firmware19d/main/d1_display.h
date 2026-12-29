#pragma once
#include "d1_render.h"
#include "d1_play.h"
typedef struct {
    uint8_t frame[96];
    unsigned width, speed, on_count;
    bool right, force, paused, pending;
    bool cloud, selftest, overlay, overlay_busy;
    unsigned base_on_count;
    uint32_t content_id, committed_id;
    uint32_t incoming_id; // original text ID survives a dark-stop playhead restart
    const char *mode;
} d1_display_status_t;

bool d1_display_init(bool scanner_ready);
void d1_display_status(d1_display_status_t *out);
const char *d1_display_text(const char *str);
const char *d1_display_cloud_text(const uint8_t *utf8, size_t len);
const char *d1_display_bitmap(unsigned width, const uint8_t *pixels, size_t bytes);
// Copy out the base image, never the diagnostic pattern or current viewport.
bool d1_display_snapshot(uint8_t *dst, size_t capacity, unsigned *width, d1_render_motion_t *motion);
bool d1_display_local_busy(void);
const char *d1_display_restore(void);
const char *d1_display_test(const char *pattern);
void d1_display_motion(unsigned speed, bool right, bool force);
void d1_display_pause(bool paused);
void d1_display_marquee(unsigned gap);

// Temporary ownership for wired selftest. No power or brightness control.
bool d1_display_probe_begin(void);
bool d1_display_probe_submit(const uint8_t frame[96], uint32_t *ticket);
void d1_display_probe_end(void);

// Overlay metadata never replaces the underlying scene metadata. AP and
// mailbox frame bytes are deliberately blank in the public snapshot.
// overlay_busy includes withdrawal until a base frame is committed. The
// serialized controller must lower duty to <=8 before entering and must wait
// for overlay_busy == false before ever restoring higher duty.
typedef enum {
    D1_UI_NONE, D1_UI_BOOT, D1_UI_AP, D1_UI_CLOCK,
    D1_UI_WAIT, D1_UI_HOLD, D1_UI_TEXT, D1_UI_PREVIEW, D1_UI_GAME,
    D1_UI_MAILBOX
} d1_ui_kind_t;
// BOOT: values 1..3 for startup, Wi-Fi, cloud. 4 is offline step 3.
// AP takes "D1-xxxx" only. HOLD takes 1..100 percent. TEXT fits in 48 columns.
// MAILBOX takes a private 1..6 character ASCII prompt or a six-digit code.
// CLOCK: 0 shows --:--. Otherwise encode (local minute of day + 1) * 2
// plus the colon visibility bit. The clock never edits the message underneath.
// Strings are borrowed only during this call. NONE requests restoration.
bool d1_display_ui(d1_ui_kind_t kind, const char *a, const char *b, unsigned value);

// Typed business text and temporary view. A null preview payload replays
// the underlying scene using the requested settings, without exposing it.
bool d1_display_game(const uint8_t frame[96]);
bool d1_display_preview(const uint8_t *utf8,size_t n,const d1_play_t *play);
bool d1_display_play(const d1_play_t *play,bool pause);
const char *d1_display_incoming(const uint8_t *utf8,size_t n,const d1_play_t *play);
