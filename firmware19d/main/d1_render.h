#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure, reentrant task-level renderer. No GPIO, frame commits, timers or allocation.
 * Row 0 is the top row, x=0 is bit 7 of byte 0. Do not pass an active/frozen
 * display buffer as scratch space. The input image and output must not overlap. */
enum {
    D1_RENDER_W = 48, D1_RENDER_H = 16,
    D1_RENDER_ROW_BYTES = 6, D1_RENDER_FRAME_BYTES = 96,
    D1_RENDER_MAX_WIDTH = 4096, D1_RENDER_MAX_TEXT = 1024,
    D1_RENDER_TEXT_WIDTH = D1_RENDER_MAX_TEXT * 8,
    D1_RENDER_TEXT_STORAGE = D1_RENDER_H * D1_RENDER_MAX_TEXT
};

typedef enum {
    D1_RENDER_OK = 0, D1_RENDER_ARGUMENT, D1_RENDER_TOO_LONG,
    D1_RENDER_BAD_UTF8, D1_RENDER_CONTROL, D1_RENDER_EMPTY,
    D1_RENDER_MISSING_GLYPH, D1_RENDER_FONT_INTEGRITY,
    D1_RENDER_WIDTH, D1_RENDER_LENGTH, D1_RENDER_CAPACITY,
    D1_RENDER_SPEED, D1_RENDER_GAP
} d1_render_result_t;

/* The caller owns pixels for the entire lifetime of the image. Rows use
 * ceil(width/8) bytes, and unused low bits in the last byte are ignored. */
typedef struct {
    const uint8_t *pixels;
    size_t bytes;
    unsigned width;
} d1_render_image_t;

typedef struct {
    unsigned speed;  /* 30..120 columns per second */
    unsigned gap;    /* 0..4096 blank columns */
    bool right;
    bool force;
} d1_render_motion_t;

extern const d1_render_motion_t d1_render_default_motion;
const char *d1_render_reason(d1_render_result_t result);

/* Only for incoming cloud text. Replace unsupported glyphs in otherwise
 * displayable messages with '?'. out must hold D1_RENDER_MAX_TEXT bytes.
 * out may equal utf8 for in-place normalization, otherwise keep them disjoint.
 * Success returns a byte count, not a NUL terminator. Failures leave all
 * outputs unchanged, including all-unsupported or invalid UTF-8 messages. */
d1_render_result_t d1_render_normalize(uint8_t *out, size_t *out_len,
                                      const uint8_t *utf8, size_t len, unsigned *replacements);

/* Strict, length-delimited UTF-8. On any error, both image and storage retain
 * their previous values. D1_RENDER_TEXT_STORAGE bytes fit every valid message.
 * The returned image borrows storage, not the original UTF-8 bytes. */
d1_render_result_t d1_render_text(d1_render_image_t *image, uint8_t *storage,
                                  size_t capacity, const uint8_t *utf8, size_t len);

/* Validate and borrow a packed bitmap without copying up to 8192 bytes. */
d1_render_result_t d1_render_bitmap(d1_render_image_t *image, unsigned width,
                                    const uint8_t *pixels, size_t bytes);

/* Call at the render cadence with monotonic time since content start, minus
 * pauses. NULL motion selects the default. Errors leave out unchanged. */
d1_render_result_t d1_render_frame(const d1_render_image_t *image,
                                   const d1_render_motion_t *motion,
                                   uint64_t elapsed_us, uint8_t out[D1_RENDER_FRAME_BYTES]);

/* Render the 32-column boot greeting centered in a 48-column frame.
 * On failure, clear out to black. No large caller workspace needed. */
bool d1_render_welcome(uint8_t out[D1_RENDER_FRAME_BYTES]);

#ifdef __cplusplus
}
#endif
