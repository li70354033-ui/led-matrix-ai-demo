#include "d1_pattern.h"
#include <string.h>

enum { ALL=1, OFF, CHECKER, INVERSE, BORDER, CORNERS, CALIB, DIAG,
       EVEN_ROWS, EVEN_COLS, ROW, COL, PIXEL, ROWS_SEQ, COLS_SEQ, WALK };

static bool coord(const char **p, unsigned bound, unsigned *val)
{
    unsigned a = 0;
    if (**p != ' ') return false;
    while (**p == ' ') ++(*p);
    if (**p < '0' || **p > '9') return false;
    while (**p >= '0' && **p <= '9') {
        a = a * 10 + (unsigned)(*(*p)++ - '0');
        if (a >= bound) return false;
    }
    *val = a;
    return true;
}
bool d1_pattern_parse(const char *name, d1_pattern_t *out)
{
    static const char *const names[] = {NULL, "all","off","checker","checker_inv","border",
        "corners","calib","diag","rows_even","cols_even","row","col","pixel","rows_seq","cols_seq","walk"};
    if (!name || !out) return false;
    size_t n = strcspn(name," ");
    const char *p = name+n;
    for (unsigned k=1; k<=WALK; k++) {
        if (strlen(names[k])!=n || memcmp(name,names[k],n)) continue;
        d1_pattern_t sel = {.id=k};
        if ((k==COL || k==PIXEL) && !coord(&p,48,&sel.x)) return false;
        if ((k==ROW || k==PIXEL) && !coord(&p,16,&sel.y)) return false;
        if (*p) return false;
        *out=sel;
        return true;
    }
    return false;
}

void d1_pattern_frame(d1_pattern_t p, uint64_t us, uint8_t frame[96])
{
    if (p.id==ROWS_SEQ) { p.id=ROW; p.y=(us/300000)%16; }
    if (p.id==COLS_SEQ) { p.id=COL; p.x=(us/300000)%48; }
    if (p.id==WALK) {
        unsigned n=(us/30000)%768;
        p.id=PIXEL; p.x=n%48; p.y=n/48;
    }
    memset(frame,0,96);
    for (unsigned y=0; y<16; y++) for (unsigned x=0; x<48; x++) {
        bool edge_x=x==0 || x==47, edge_y=y==0 || y==15;
        bool bit=false;
        switch(p.id) {
            case ALL: bit=true; break;
            case CHECKER: bit=!((x+y)&1); break;
            case INVERSE: bit=(x+y)&1; break;
            case BORDER: bit=edge_x || edge_y; break;
            case CORNERS: bit=edge_x && edge_y; break;
            case CALIB: bit=(edge_x && edge_y) || (x==2 && y==0); break;
            case DIAG: bit=x/3==y; break;
            case EVEN_ROWS: bit=!(y&1); break;
            case EVEN_COLS: bit=!(x&1); break;
            case ROW: bit=y==p.y; break;
            case COL: bit=x==p.x; break;
            case PIXEL: bit=x==p.x && y==p.y; break;
            default: break;
        }
        if (bit) frame[6*y+x/8] |= 0x80u>>(x%8);
    }
}
