/* Matrix 19 extends Matrix 16 with 62 D1 glyphs. See ../font/{README.md,
 * OFL-1.1.txt} for author attribution and license. Embed matrix16.bin as binary. */
#include "d1_render.h"

#include <string.h>

enum { RECORD_SIZE = 35, GLYPHS = 7016, FONT_BYTES = RECORD_SIZE * GLYPHS };

const d1_render_motion_t d1_render_default_motion = {60, 16, false, false};

const char *d1_render_reason(d1_render_result_t result)
{
    static const char *const names[] = {
        "ok", "argument", "too_long", "bad_utf8", "control", "empty",
        "missing_glyph", "font_integrity", "width", "length", "capacity",
        "speed", "gap"
    };
    return (unsigned)result < sizeof(names) / sizeof(names[0]) ? names[result] : "unknown";
}

static const uint8_t *matrix16(void)
{
#ifdef D1_RENDER_HOST_TEST
    /* Test executable supplies the exact same file bytes without the IDF linker. */
    extern const uint8_t *d1_test_matrix16;
    extern size_t d1_test_matrix16_bytes;
    return d1_test_matrix16_bytes == FONT_BYTES ? d1_test_matrix16 : NULL;
#else
    extern const uint8_t _binary_matrix16_bin_start[];
    extern const uint8_t _binary_matrix16_bin_end[];
    const uintptr_t start = (uintptr_t)_binary_matrix16_bin_start;
    const uintptr_t end = (uintptr_t)_binary_matrix16_bin_end;
    return end >= start && end - start == FONT_BYTES ? _binary_matrix16_bin_start : NULL;
#endif
}

/* The unaligned 35-byte records are big-endian, including the two-byte key. */
static size_t glyph_index(const uint8_t *font, uint32_t cp)
{
    size_t lo = 0, hi = GLYPHS;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const uint8_t *p = font + mid * RECORD_SIZE;
        const uint32_t key = ((uint32_t)p[0] << 8) | p[1];
        if (cp == key) {
            return mid;
        }
        if (cp < key) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return GLYPHS;
}

/* The caller guarantees at least one byte. Consume only complete scalar values.
 * Valid four-byte UTF-8 is decoded before lookup so it reports missing_glyph. */
static bool next_scalar(const uint8_t *s, size_t len, size_t *offset, uint32_t *out)
{
    const uint32_t lead = s[(*offset)++];
    unsigned extra;
    uint32_t cp, minimum;
    if (lead < 0x80) {
        *out = lead;
        return true;
    } else if (lead >= 0xc2 && lead <= 0xdf) {
        cp = lead & 0x1f;
        extra = 1;
        minimum = 0x80;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        cp = lead & 0x0f;
        extra = 2;
        minimum = 0x800;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        cp = lead & 0x07;
        extra = 3;
        minimum = 0x10000;
    } else {
        return false;
    }
    if (len - *offset < extra) {
        return false;
    }
    for (unsigned n = 0; n < extra; ++n) {
        const uint8_t b = s[(*offset)++];
        if ((b & 0xc0) != 0x80) {
            return false;
        }
        cp = (cp << 6) | (b & 0x3f);
    }
    if (cp < minimum || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) {
        return false;
    }
    *out = cp;
    return true;
}

static bool is_blank(uint32_t cp)
{
    /* Python str.strip() whitespace remaining after rejecting controls. */
    return cp == 0x20 || cp == 0xa0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) ||
           cp == 0x202f || cp == 0x205f || cp == 0x3000;
}

/* Validate and measure first. A second pass over immutable input costs a
 * lookup per glyph, but no stack space proportional to message length. */
static d1_render_result_t inspect_text(const uint8_t *font, const uint8_t *utf8, size_t len,
                                       size_t *stride, unsigned *missing)
{
    if (!utf8 && len) {
        return D1_RENDER_ARGUMENT;
    }
    if (len > D1_RENDER_MAX_TEXT) {
        return D1_RENDER_TOO_LONG;
    }
    if (!font) {
        return D1_RENDER_FONT_INTEGRITY;
    }

    *stride = 0;
    *missing = 0;
    bool control = false, nonblank = false, displayable = false;
    for (size_t pos = 0; pos < len;) {
        uint32_t cp;
        if (!next_scalar(utf8, len, &pos, &cp)) {
            return D1_RENDER_BAD_UTF8;
        }
        control |= cp < 32 || (cp >= 127 && cp <= 159) || cp == 0x2028 || cp == 0x2029;
        const bool visible = !is_blank(cp);
        nonblank |= visible;
        const size_t i = glyph_index(font, cp);
        if (i == GLYPHS) {
            ++*missing;
            continue;
        }
        const unsigned width = font[i * RECORD_SIZE + 2];
        if ((width != 8 && width != 16) || (cp < 128 && width != 8)) {
            return D1_RENDER_FONT_INTEGRITY;
        }
        displayable |= visible;
        *stride += width / 8;
    }
    if (control) {
        return D1_RENDER_CONTROL;
    }
    if (!nonblank) {
        return D1_RENDER_EMPTY;
    }
    return displayable ? D1_RENDER_OK : D1_RENDER_MISSING_GLYPH;
}

d1_render_result_t d1_render_normalize(uint8_t *out, size_t *out_len,
                                      const uint8_t *utf8, size_t len, unsigned *replacements)
{
    if (!out || !out_len || !replacements) {
        return D1_RENDER_ARGUMENT;
    }
    const uint8_t *font = matrix16();
    size_t stride;
    unsigned missing;
    const d1_render_result_t rc = inspect_text(font, utf8, len, &stride, &missing);
    if (rc != D1_RENDER_OK) {
        return rc;
    }
    if (!missing) {
        memmove(out, utf8, len);
        *out_len = len;
    } else {
        const size_t fallback = glyph_index(font, '?');
        if (fallback == GLYPHS || font[fallback * RECORD_SIZE + 2] != 8) {
            return D1_RENDER_FONT_INTEGRITY;
        }
        /* Each replacement takes one byte. In-place compaction is safe. */
        size_t n = 0;
        for (size_t pos = 0; pos < len;) {
            const size_t start = pos;
            uint32_t cp;
            if (!next_scalar(utf8, len, &pos, &cp)) {
                return D1_RENDER_BAD_UTF8;
            }
            if (glyph_index(font, cp) == GLYPHS) {
                out[n++] = '?';
            } else {
                memmove(out + n, utf8 + start, pos - start);
                n += pos - start;
            }
        }
        *out_len = n;
    }
    *replacements = missing;
    return D1_RENDER_OK;
}

d1_render_result_t d1_render_text(d1_render_image_t *image, uint8_t *storage,
                                  size_t capacity, const uint8_t *utf8, size_t len)
{
    if (!image || !storage) {
        return D1_RENDER_ARGUMENT;
    }
    const uint8_t *font = matrix16();
    size_t stride;
    unsigned missing;
    const d1_render_result_t rc = inspect_text(font, utf8, len, &stride, &missing);
    if (rc != D1_RENDER_OK) {
        return rc;
    }
    if (missing) {
        return D1_RENDER_MISSING_GLYPH;
    }
    const size_t size = D1_RENDER_H * stride;
    if (size > capacity) {
        return D1_RENDER_CAPACITY;
    }
    size_t x = 0;
    for (size_t pos = 0; pos < len;) {
        uint32_t cp;
        if (!next_scalar(utf8, len, &pos, &cp)) {
            return D1_RENDER_BAD_UTF8;
        }
        const size_t index = glyph_index(font, cp);
        if (index == GLYPHS) {
            return D1_RENDER_MISSING_GLYPH;
        }
        const uint8_t *record = font + index * RECORD_SIZE;
        const size_t n = record[2] / 8;
        for (unsigned y = 0; y < D1_RENDER_H; ++y) {
            memcpy(storage + y * stride + x, record + 3 + 2 * y, n);
        }
        x += n;
    }
    image->pixels = storage;
    image->bytes = size;
    image->width = (unsigned)(8 * stride);
    return D1_RENDER_OK;
}

static d1_render_result_t borrow_image(d1_render_image_t *image, unsigned width,
                                       const uint8_t *pixels, size_t bytes, unsigned limit)
{
    if (!image || !pixels) {
        return D1_RENDER_ARGUMENT;
    }
    if (!width || width > limit) {
        return D1_RENDER_WIDTH;
    }
    if (bytes != D1_RENDER_H * ((width + 7) / 8)) {
        return D1_RENDER_LENGTH;
    }
    image->pixels = pixels;
    image->width = width;
    image->bytes = bytes;
    return D1_RENDER_OK;
}

d1_render_result_t d1_render_bitmap(d1_render_image_t *image, unsigned width,
                                    const uint8_t *pixels, size_t bytes)
{
    return borrow_image(image, width, pixels, bytes, D1_RENDER_MAX_WIDTH);
}

d1_render_result_t d1_render_frame(const d1_render_image_t *image,
                                   const d1_render_motion_t *motion,
                                   uint64_t elapsed_us, uint8_t out[D1_RENDER_FRAME_BYTES])
{
    if (!image || !out) {
        return D1_RENDER_ARGUMENT;
    }
    d1_render_image_t src;
    const d1_render_result_t result = borrow_image(&src, image->width, image->pixels,
                                                 image->bytes, D1_RENDER_TEXT_WIDTH);
    if (result != D1_RENDER_OK) {
        return result;
    }
    const d1_render_motion_t *m = motion ? motion : &d1_render_default_motion;
    if (m->speed < 30 || m->speed > 120) {
        return D1_RENDER_SPEED;
    }
    if (m->gap > D1_RENDER_MAX_WIDTH) {
        return D1_RENDER_GAP;
    }
    const unsigned stride = (src.width + 7) / 8;
    const bool small = src.width <= D1_RENDER_W;
    const unsigned margin = small ? (D1_RENDER_W - src.width) / 2 : 0;
    /* A short moving image needs 47 blank columns between copies so a window
     * never shows pieces of two copies. A static image has zero displacement. */
    const unsigned period = src.width + m->gap + (small ? D1_RENDER_W - 1 : 0);
    unsigned advance = 0;
    if (!small || m->force) {
        /* Avoid elapsed_us * speed overflow even at UINT64_MAX. */
        const uint64_t step = elapsed_us / 1000000 * m->speed
                            + elapsed_us % 1000000 * m->speed / 1000000;
        advance = (unsigned)(step % period);
        if (m->right) {
            advance = period - advance;
        }
    }
    unsigned col = (advance + period - margin) % period;
    memset(out, 0, D1_RENDER_FRAME_BYTES);
    for (unsigned x = 0; x < D1_RENDER_W; ++x) {
        if (col < src.width) {
            const uint8_t src_bit = (uint8_t)(0x80u >> (col & 7));
            const uint8_t dst_bit = (uint8_t)(0x80u >> (x & 7));
            for (unsigned y = 0; y < D1_RENDER_H; ++y) {
                if (src.pixels[y * stride + col / 8] & src_bit) {
                    out[y * D1_RENDER_ROW_BYTES + x / 8] |= dst_bit;
                }
            }
        }
        if (++col == period) {
            col = 0;
        }
    }
    return D1_RENDER_OK;
}

bool d1_render_welcome(uint8_t out[D1_RENDER_FRAME_BYTES])
{
    static const uint8_t welcome[] = {0xe6, 0xac, 0xa2, 0xe8, 0xbf, 0x8e};
    uint8_t storage[4 * D1_RENDER_H];
    d1_render_image_t image;
    if (!out) {
        return false;
    }
    if (d1_render_text(&image, storage, sizeof(storage), welcome, sizeof(welcome)) == D1_RENDER_OK
        && image.width == 32 && d1_render_frame(&image, NULL, 0, out) == D1_RENDER_OK) {
        return true;
    }
    memset(out, 0, D1_RENDER_FRAME_BYTES);
    return false;
}
