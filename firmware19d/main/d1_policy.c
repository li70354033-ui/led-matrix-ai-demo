// Protocol validators used by the device and host-side regression tests.
#include "d1_policy.h"
#include <string.h>

void d1_wipe(void *ptr, size_t n)
{
    volatile unsigned char *p=ptr;
    while (n--) *p++=0;
}
bool d1_safe_equal(const uint8_t *a,const uint8_t *b,size_t n)
{
    volatile uint8_t diff=0;
    for (size_t i=0;i<n;i++) diff|=a[i]^b[i];
    return !diff;
}
static int nibble(unsigned char c)
{
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10;
    if (c>='A' && c<='F') return c-'A'+10;
    return -1;
}
bool d1_hex(const char *s, uint8_t *out, size_t bytes)
{
    if (!s || strlen(s)!=2*bytes) return false;
    for (size_t i=0;i<bytes;i++) {
        int a=nibble(s[2*i]), b=nibble(s[2*i+1]);
        if (a<0 || b<0) return false;
        out[i]=(uint8_t)(a*16+b);
    }
    return true;
}
bool d1_line_safe(const char *s,size_t n)
{
    if (!s || !n) return false;
    for (size_t i=0;i<n;i++) if ((unsigned char)s[i]<32 || s[i]==127) return false;
    return true;
}
bool d1_http_cmd_allowed(const char *s)
{
    // No rail controls, reboot, OTA grants or credential commands over HTTP.
    return !strcmp(s,"pause") || !strcmp(s,"resume") || !strcmp(s,"wifi sta")
        || !strcmp(s,"mode cloud") || !strncmp(s,"text ",5)
        || !strncmp(s,"bright ",7) || !strncmp(s,"scroll ",7);
}
static bool decode(char *dst,size_t cap,const char *s)
{
    size_t n=0;
    while (*s) {
        if (n+1>=cap) return false;
        unsigned char c=*s++;
        if (c=='+') c=' ';
        else if (c=='%') {
            if (!s[0] || !s[1]) return false;
            int a=nibble(s[0]),b=nibble(s[1]);
            if (a<0 || b<0) return false;
            c=(unsigned char)(a*16+b);
            s+=2;
        }
        if (c<32 || c==127) return false;
        dst[n++]=(char)c;
    }
    dst[n]=0;
    return true;
}
typedef struct {const char *key; char *dst; size_t n;} field_t;
#define FIELD(a,b) {a,b,sizeof(b)}
static int fields(char *s, const field_t *list, unsigned count)
{
    int seen=0;
    if (!s || !*s) return -1;
    for (;;) {
        char *next=strchr(s,'&');
        if (next) *next++=0;
        char *v=strchr(s,'=');
        if (!v || v==s) return -1;
        *v++=0;
        unsigned k=0;
        while (k<count && strcmp(s,list[k].key)) k++;
        if (k==count || (seen & (1<<k)) || !decode(list[k].dst,list[k].n,v)) return -1;
        seen |= 1<<k;
        if (!next) return seen;
        s=next;
    }
}
bool d1_form(char *s,d1_network_config_t *out)
{
    // A browser may never change the private AP password or use an account UID.
    memset(out,0,sizeof(*out));
    const field_t f[]={FIELD("ssid",out->ssid),FIELD("password",out->password),
        FIELD("host",out->host),FIELD("topic",out->topic),FIELD("appid",out->appid),
        FIELD("secret",out->secret)};
    int seen=fields(s,f,6);
    int cloud=!!*out->host + !!*out->topic + !!*out->appid + !!*out->secret;
    return seen>=0 && (seen&3)==3 && *out->ssid && *out->password && (cloud==0 || cloud==4);
}
static bool decimal(const char *s,unsigned max,unsigned *val)
{
    unsigned n=0;
    if (!*s) return false;
    while (*s) {
        if (*s<'0' || *s>'9') return false;
        n=n*10+(*s++-'0');
        if (n>max) return false;
    }
    *val=n;
    return true;
}
bool d1_scroll_query(char *q,size_t bytes,d1_scroll_params_t *p)
{
    char w[6]={0},speed[5]={0},dir[6]={0},force[2]="0";
    const field_t f[]={FIELD("w",w),FIELD("speed",speed),FIELD("dir",dir),FIELD("force",force)};
    int seen=fields(q,f,4);
    if (seen<0 || (seen&7)!=7 || !decimal(w,4096,&p->width) || !p->width
        || bytes!=16*((p->width+7)/8) || !decimal(speed,120,&p->speed) || p->speed<30
        || (strcmp(dir,"left") && strcmp(dir,"right")) || (strcmp(force,"1") && strcmp(force,"0"))) return false;
    p->force=force[0]=='1';
    p->right=!strcmp(dir,"right");
    return true;
}
static bool semver(const char *s,unsigned v[3])
{
    for (unsigned k=0;k<3;k++) {
        unsigned n=0;
        if (*s<'0' || *s>'9') return false;
        while (*s>='0' && *s<='9') {
            n=n*10+(*s++-'0');
            if (n>65535) return false;
        }
        v[k]=n;
        if (k<2 && *s++!='.') return false;
    }
    return !*s;
}
bool d1_app_prefix(const uint8_t *b,size_t n,const char *current)
{
    // ESP image header + first segment header + esp_app_desc_t.
    if (!b || n<288 || b[0]!=0xe9 || !b[1] || b[1]>16 || b[12]!=9 || b[13]!=0
        || memcmp(b+32,"\x32\x54\xcd\xab",4) || memcmp(b+80,"led_matrix_demo",16)
        || !memchr(b+48,0,32)) return false;
    unsigned a[3],c[3];
    if (!semver((const char *)b+48,a) || !semver(current,c)) return false;
    for (int i=0;i<3;i++) if (a[i]!=c[i]) return a[i]>c[i];
    return false;
}

bool d1_phone_form(char *s,d1_network_config_t *out)
{
    memset(out,0,sizeof(*out));
    const field_t f[]={FIELD("ssid",out->ssid),FIELD("password",out->password),
        FIELD("host",out->host),FIELD("topic",out->topic),FIELD("uid",out->uid)};
    int seen=fields(s,f,5);
    bool cloud=*out->uid && *out->host && *out->topic;
    if (seen==28) return cloud; // Existing router fields are added locally after authorization.
    return (seen==3 || (seen==31 && cloud)) && *out->ssid && *out->password;
}
