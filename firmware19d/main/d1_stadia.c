// Input layout checked against SDL's Stadia driver and testevdev.c
// https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_stadia.c
// https://github.com/libsdl-org/SDL/blob/main/test/testevdev.c
#include "d1_stadia.h"
#include <string.h>

bool d1_stadia_name(const uint8_t *s, size_t len)
{
    static const char a[]="Stadia", b[]="Google Stadia";
    if (!s || len>31) return false;
    return (len>=sizeof(a)-1 && !memcmp(s,a,sizeof(a)-1)) ||
           (len>=sizeof(b)-1 && !memcmp(s,b,sizeof(b)-1));
}
bool d1_stadia_pnp(const uint8_t *p, size_t len)
{
    // PnP ID value: source, VID, PID, revision. Little-endian 18d1:9400.
    return p && len==7 && (p[0]==1 || p[0]==2) &&
           p[1]==0xd1 && p[2]==0x18 && p[3]==0 && p[4]==0x94;
}
bool d1_stadia_series_pnp(const uint8_t *p, size_t len)
{
    return p && len==7 && p[0]==2 && p[1]==0x5e && p[2]==0x04 &&
           p[3]==0x13 && p[4]==0x0b;
}
bool d1_stadia_ref(const uint8_t *ref, size_t len)
{
    return ref && len==2 && ref[0]==3 && ref[1]==1;
}
static int magnitude(int n) {return n<0 ? -n : n;}
static uint8_t stick(uint8_t x, uint8_t y, uint8_t old)
{
    int dx=(int)x-128, dy=(int)y-128;
    int ax=magnitude(dx), ay=magnitude(dy);
    uint8_t horizontal=dx<0?D1_STADIA_LEFT:D1_STADIA_RIGHT;
    uint8_t vertical=dy<0?D1_STADIA_UP:D1_STADIA_DOWN;
    // Enter at 48/127, release at 32/127. Do not oscillate on a diagonal.
    if ((old&horizontal) && ax>=32 && ax+12>=ay) return horizontal;
    if ((old&vertical) && ay>=32 && ay+12>=ax) return vertical;
    if (ax<48 && ay<48) return 0;
    return ax>ay?horizontal:vertical;
}
// HOGP strips the Report ID. Series BLE has 16 payload bytes (ID 1).
// The hat uses 1..8, centred at 0. Sticks are unsigned LE16.
// Layout reference: SDL_hidapi_xboxone.c, Bluetooth packet handlers.
bool d1_stadia_series_decode(uint8_t id,const uint8_t *p,size_t len,uint8_t previous,uint8_t *out)
{
    if (!out) return false;
    *out=0;
    if (!p || id!=1 || len!=16 || p[12]>8) return false;
    uint8_t b;
    if (p[12]) {
        uint8_t hat=(uint8_t)(p[12]-1);
        uint8_t first=(uint8_t)(1u<<(hat>>1));
        uint8_t second=(uint8_t)(1u<<(((hat>>1)+1)&3));
        b=((hat&1) && (previous&second))?second:first;
    } else b=stick(p[1],p[3],previous);
    if (p[13]&0x01) b|=D1_STADIA_A;
    if (p[14]&0x08) b|=D1_STADIA_MENU;
    *out=b;
    return true;
}
bool d1_stadia_decode(uint8_t id, const uint8_t *p, size_t len, uint8_t previous, uint8_t *out)
{
    if (!out) return false;
    *out=0;
    // Wire lengths exclude ID. Never guess an in-band prefix from a hat of 3.
    if (!p || id!=3 || (len!=9 && len!=10)) return false;
    uint8_t hat=p[0];
    if (hat>8 && hat!=15) return false;
    uint8_t b=0;
    if (hat<8) {
        uint8_t first=(uint8_t)(1u<<(hat>>1));
        uint8_t second=(uint8_t)(1u<<(((hat>>1)+1)&3));
        b=((hat&1) && (previous&second))?second:first;
    } else {
        if (!p[3] || !p[4]) return false;
        b=stick(p[3],p[4],previous);
    }
    if (p[2]&0x40) b|=D1_STADIA_A;
    if (p[1]&0x20) b|=D1_STADIA_MENU;
    *out=b;
    return true;
}