#pragma once
#include <stdint.h>

// The scanner expects six MSB-first bytes per row. Sprites may cross an edge.
static inline void gi_pixel(uint8_t frame[96], int x, int y)
{
    if ((unsigned)x < 48 && (unsigned)y < 16)
        frame[y * 6 + x / 8] |= (uint8_t)(0x80u >> (x & 7));
}

static inline void gi_box(uint8_t frame[96], int x, int y, int w, int h)
{
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) gi_pixel(frame, x+i, y+j);
}

static inline void gi_text(uint8_t frame[96], int x, int y, const char *text)
{
    static const uint8_t glyph[][5] = {
        {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
        {7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},{7,5,7,5,7},{7,5,7,1,7},
        {2,5,7,5,5},{6,5,6,5,6},{7,4,4,4,7},{6,5,5,5,6},{7,4,6,4,7},
        {7,4,6,4,4},{7,4,5,5,7},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,7},
        {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{5,7,7,7,5},{2,5,5,5,2},
        {6,5,6,4,4},{2,5,5,7,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
        {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
        {7,1,2,4,7},{0,2,0,2,0},{0,0,7,0,0},{0,0,0,0,2}
    };
    for (; *text; ++text, x+=4) {
        char c = *text;
        int idx = c >= '0' && c <= '9' ? c-'0' :
                  c >= 'A' && c <= 'Z' ? c-'A'+10 :
                  c == ':' ? 36 : c == '-' ? 37 : c == '.' ? 38 : -1;
        if (idx < 0) continue;
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < 3; ++i)
                if (glyph[idx][j] & (4u >> i)) gi_pixel(frame, x+i, y+j);
    }
}

static inline void gi_num(uint8_t frame[96], int x, int y, unsigned n)
{
    char digits[11] = {0};
    unsigned k = 10;
    do { digits[--k] = (char)('0' + n % 10); n /= 10; } while (n && k);
    gi_text(frame, x, y, digits+k);
}
