/* Exercise the production game through its public API, without a controller.
   The same executable can stream frames to the keyboard-only simulator. */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "d1_snake.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) {fprintf(stderr,"%s:%d %s\n",__FILE__,__LINE__,#x);exit(1);} } while(0)
enum { U=1, R=2, D=4, L=8, A=16, MENU=32 };

static d1_snake_t fresh(uint32_t now)
{
    d1_snake_t g;
    d1_snake_init(&g,0,1);
    d1_snake_tick(&g,now-10,true,0);
    d1_snake_tick(&g,now,true,A);
    CHECK(g.length==3 && g.phase==D1_SNAKE_PLAY);
    return g;
}

static void render(const d1_snake_t *g, uint32_t now, uint8_t out[96])
{
    uint8_t buf[104];
    memset(buf,0xcc,sizeof(buf));
    d1_snake_draw(g,now,buf+4);
    for (int i=0;i<4;++i) CHECK(buf[i]==0xcc && buf[100+i]==0xcc);
    for (int i=0;i<16;++i) CHECK((buf[4+6*i+4]&0x80)==0);
    memcpy(out,buf+4,96);
}

static void compare(const d1_snake_t *g, const char *label, bool blink)
{
    uint8_t expected[96],actual[96];
    char fname[64];
    snprintf(fname,sizeof(fname),"A-%s-%d.bin",label,(int)blink);
    FILE *f=fopen(fname,"rb");
    CHECK(f && fread(expected,1,96,f)==96 && fgetc(f)==EOF);
    fclose(f);
    render(g,blink?550:0,actual);
    for(int i=0;i<96;++i) if(expected[i]!=actual[i]) {
        for(int bit=0;bit<8;++bit) if((expected[i]^actual[i])&(128>>bit)){
            fprintf(stderr,"%s at (%d,%d): expected %d, got %d\n",fname,(i%6)*8+bit,i/6,
                    (expected[i]>>(7-bit))&1,(actual[i]>>(7-bit))&1);
            exit(1);
        }
    }
}

static void artwork(void)
{
    d1_snake_t g;
    d1_snake_init(&g,58,42);
    compare(&g,"find",false); compare(&g,"find",true);
    static const uint8_t path[24]={17,18,19,20,21,37,53,52,51,50,66,82,98,99,100,101,102,103,104,105,106,90,74,58};
    memcpy(g.cells,path,sizeof(path)); g.length=24; g.food=45; g.linked=true;
    g.phase=D1_SNAKE_PLAY;
    compare(&g,"play",false); compare(&g,"play",true);
    d1_snake_pause(&g);
    compare(&g,"pause",false);
    d1_snake_tick(&g,60,false,0);
    compare(&g,"lost",false);
    g.phase=D1_SNAKE_OVER;g.linked=true;
    compare(&g,"over",false);
    g.phase=D1_SNAKE_WON; g.length=g.best=128;
    compare(&g,"won",false);
}

static unsigned readbits(const uint8_t *f, unsigned x, unsigned y, unsigned w)
{
    unsigned r=0;
    for (unsigned i=x;i<x+w;++i)
        r=(r<<1)|((f[6*y+i/8]>>(7-(i&7)))&1);
    return r;
}

static void numbers(void)
{
    uint8_t frame[96], normal[10][7], compact[10][7];
    d1_snake_t g=fresh(0);
    g.phase=D1_SNAKE_OVER;
    for (unsigned i=0;i<10;++i) {
        g.length=(uint8_t)i;
        g.best=(uint8_t)(100+i);
        render(&g,0,frame);
        for(unsigned y=0;y<7;++y){
            normal[i][y]=(uint8_t)readbits(frame,44,y,4);
            compact[i][y]=(uint8_t)readbits(frame,45,y+9,3);
        }
        for (unsigned j=0;j<i;++j) {
            CHECK(memcmp(normal[i],normal[j],7));
            CHECK(memcmp(compact[i],compact[j],7));
        }
    }
    for (unsigned v=0;v<=128;++v) {
        g.length=g.best=(uint8_t)v;
        render(&g,0,frame);
        for (unsigned row=0;row<7;++row) {
            unsigned digits=v<100?((unsigned)normal[v/10][row]<<5)|normal[v%10][row]
                :256u|((unsigned)compact[(v/10)%10][row]<<4)|compact[v%10][row];
            CHECK(readbits(frame,39,row,9)==digits);
            CHECK(readbits(frame,39,row+9,9)==digits);
        }
        for(unsigned y=0;y<16;++y) CHECK(!readbits(frame,38,y,1));
    }
    g.phase=D1_SNAKE_PLAY;
    g.length=1;g.food=71;
    for (int k=0;k<4;++k) {
        g.cells[0]=(uint8_t[]){0,15,112,127}[k];
        g.heading=(uint8_t)k;
        render(&g,0,frame);
        unsigned x=2u*(g.cells[0]&15),y=2u*(g.cells[0]>>4);
        unsigned mask=(readbits(frame,x,y,2)<<2)|readbits(frame,x,y+1,2);
        CHECK(mask==14 || mask==13 || mask==11 || mask==7);
        CHECK(readbits(frame,14,8,2)==3 && readbits(frame,14,9,2)==3);
    }
}

static void controls(void)
{
    d1_snake_t g=fresh(0);
    g.food=0;
    d1_snake_tick(&g,30,true,L);       // reverse
    d1_snake_tick(&g,60,true,U|D);     // opposite axes
    d1_snake_tick(&g,80,true,0);
    d1_snake_tick(&g,100,true,L|U);    // ambiguous digital diagonal
    d1_snake_tick(&g,120,true,0);
    CHECK(!g.pending && g.heading==1);
    d1_snake_tick(&g,130,true,U);
    d1_snake_tick(&g,150,true,U|L);    // left rising, up held
    d1_snake_tick(&g,170,true,D);      // queue full
    CHECK(g.pending==2 && g.turns[0]==0 && g.turns[1]==3);
    d1_snake_tick(&g,299,true,D);
    CHECK(g.cells[2]==70);
    d1_snake_tick(&g,300,true,D);
    CHECK(g.cells[2]==54 && g.heading==0);
    d1_snake_tick(&g,600,true,D);
    CHECK(g.cells[2]==53 && g.heading==3);
    d1_snake_tick(&g,900,true,D);
    CHECK(g.cells[2]==52 && g.heading==3 && !g.pending);
    d1_snake_tick(&g,90000,true,0);
    d1_snake_tick(&g,90020,true,0);
    CHECK(g.cells[2]==51); // no catch-up
    g=fresh(UINT32_MAX-60);
    d1_snake_tick(&g,238,true,0);
    CHECK(g.cells[2]==70);
    d1_snake_tick(&g,239,true,0);
    CHECK(g.cells[2]==71);
}

static void recovery(void)
{
    d1_snake_t g;
    d1_snake_init(&g,255,0);
    CHECK(!g.best);
    d1_snake_tick(&g,0,true,A);
    CHECK(g.phase==D1_SNAKE_READY && !g.length);
    d1_snake_tick(&g,1,true,0);
    d1_snake_tick(&g,5,true,A);
    d1_snake_tick(&g,100,true,U);
    CHECK(g.pending==1);
    d1_snake_tick(&g,305,true,MENU);
    CHECK(g.phase==D1_SNAKE_PAUSE && !g.pending);
    d1_snake_tick(&g,6000,true,MENU);
    CHECK(g.phase==D1_SNAKE_PAUSE);
    d1_snake_tick(&g,6010,true,0);
    d1_snake_tick(&g,6020,true,MENU);
    CHECK(g.phase==D1_SNAKE_PLAY);
    for(unsigned i=0;i<20;++i) {
        uint32_t t=7000+i*20000;
        uint8_t food=g.food;
        d1_snake_tick(&g,t,false,A);
        CHECK(g.phase==D1_SNAKE_LOST && !g.linked && !g.pending);
        d1_snake_tick(&g,t+10000,true,A|U);
        d1_snake_tick(&g,t+10010,true,A);
        d1_snake_tick(&g,t+10020,true,0);
        d1_snake_tick(&g,t+10030,true,MENU);
        CHECK(g.phase==D1_SNAKE_PAUSE && g.linked);
        d1_snake_tick(&g,t+10040,true,0);
        d1_snake_tick(&g,t+10050,true,A);
        d1_snake_tick(&g,t+10349,true,0);
        CHECK(g.phase==D1_SNAKE_PLAY && g.cells[2]==70 && g.food==food && g.heading==1);
        d1_snake_pause(&g);
        d1_snake_tick(&g,t+11000,true,A);
        CHECK(g.phase==D1_SNAKE_PAUSE);
    }
}

static void collisions(void)
{
    d1_snake_t g=fresh(0);
    g.food=0;g.length=4;
    const uint8_t loop[]={17,18,34,33};
    memcpy(g.cells,loop,4);g.heading=3;
    d1_snake_tick(&g,300,true,U);
    CHECK(g.cells[3]==17 && g.cells[0]==18 && g.phase==D1_SNAKE_PLAY);
    const uint8_t knot[]={16,17,18,34,33};
    memcpy(g.cells,knot,5);
    g.length=5;g.heading=3;
    d1_snake_tick(&g,310,true,0);
    d1_snake_tick(&g,601,true,U);
    CHECK(g.phase==D1_SNAKE_OVER && g.length==5 && g.best==5);
    d1_snake_tick(&g,3020,false,0);
    CHECK(d1_snake_finished(&g) && g.best==5);
    d1_snake_tick(&g,3050,true,0);d1_snake_tick(&g,3051,true,A);
    CHECK(g.phase==D1_SNAKE_PLAY && g.length==3 && g.best==5);
    g.food=0;
    for(unsigned i=1;i<=10;++i)d1_snake_tick(&g,3051+300*i,true,0);
    CHECK(d1_snake_finished(&g) && g.length==3 && g.best==5 && g.cells[2]==79);
}

static void full(void)
{
    for (unsigned trial=0;trial<100;++trial) {
        d1_snake_t g;
        d1_snake_init(&g,0,trial);
        d1_snake_tick(&g,0,true,0);d1_snake_tick(&g,0,true,A);
        g.cells[0]=0;g.cells[1]=1;g.cells[2]=2;
        for(unsigned i=3;i<128;++i) {
            unsigned row=i/16, x=(row&1) ? 15-(i%16) : i%16;
            if (i==127) CHECK(g.food==112);
            g.food=(uint8_t)(row*16+x);
            uint8_t dir=(uint8_t)(i%16==0 ? D : (row&1) ? L : R);
            d1_snake_tick(&g,300*(i-2),true,dir);
            CHECK(g.length==i+1);
            if(i!=127) {
                CHECK(g.phase==D1_SNAKE_PLAY && g.best==0 && g.food<128);
                CHECK(!memchr(g.cells,g.food,g.length));
            }
        }
        CHECK(g.length==128 && g.phase==D1_SNAKE_WON && g.best==128 && d1_snake_finished(&g));
        d1_snake_tick(&g,39000,true,0);
        d1_snake_tick(&g,39020,true,A);
        CHECK(g.length==3 && g.best==128);
    }
}

static void stress(void)
{
    d1_snake_t g=fresh(0);
    uint32_t rng=17, now=0;
    unsigned games=0, eaten=0;
    for(unsigned i=0;i<100000;++i) {
        rng=rng*1664525u+1013904223u;
        if (d1_snake_finished(&g)) {
            d1_snake_tick(&g,now+1,true,0);d1_snake_tick(&g,now+2,true,A);
            now+=2;++games;
        }
        if(i%157==0) {
            d1_snake_tick(&g,now+4,false,0); now+=10000;
            d1_snake_tick(&g,now,true,0);d1_snake_tick(&g,++now,true,A);
        }
        d1_snake_tick(&g,now+10,true,0);
        d1_snake_t old=g;
        uint8_t dir=(uint8_t)((rng>>28)&3);
        int heading=((old.heading^dir)&1)?dir:old.heading;
        int h=old.cells[old.length-1], x=h%16, y=h/16;
        if(heading==0)--y;
        if(heading==1)++x;
        if(heading==2)++y;
        if(heading==3)--x;
        int next=16*y+x;
        bool lost=x<0||x>15||y<0||y>7;
        for(int j=1;j<old.length;++j)if(old.cells[j]==next)lost=true;
        bool grow=!lost && old.food==next;
        now+=i%31?300:9000;
        d1_snake_tick(&g,now,true,(uint8_t)(1u<<dir));
        CHECK((g.phase==D1_SNAKE_OVER)==lost);
        CHECK(g.length==old.length+(int)grow && g.length>=3 && g.length<=128);
        if(grow)++eaten;
        if (!lost) {
            CHECK(g.cells[g.length-1]==next);
            CHECK(!memcmp(g.cells,old.cells+(grow?0:1),g.length-1));
            CHECK(!memchr(g.cells,g.food,g.length));
        }
        bool seen[128]={false};
        for (unsigned k=0;k<g.length;++k) {
            CHECK(g.cells[k]<128 && !seen[g.cells[k]]);
            seen[g.cells[k]]=true;
        }
        CHECK(g.best==(lost && g.length>old.best ? g.length:old.best));
        uint8_t image[96];
        render(&g,now,image);
    }
    CHECK(games>500 && eaten>100);
    printf("100000 turns, %u restarts, %u pickups\n",games,eaten);
}

static void keyboard(void)
{
    d1_snake_t g;
    d1_snake_init(&g,0,19);
    unsigned now,link,buttons;
    while (scanf("%u %u %u",&now,&link,&buttons)==3) {
        d1_snake_tick(&g,now,link!=0,(uint8_t)buttons);
        uint8_t out[96];
        render(&g,now,out);
        printf("%s %u %u ",d1_snake_state(&g),(unsigned)g.length,(unsigned)g.best);
        for (unsigned i=0;i<96;++i) printf("%02x",(unsigned)out[i]);
        putchar('\n');
        fflush(stdout);
    }
}

int main(int argc,char **argv)
{
    CHECK(argc==2);
    if(!strcmp(argv[1],"artwork"))artwork();
    else if(!strcmp(argv[1],"numbers"))numbers();
    else if(!strcmp(argv[1],"controls"))controls();
    else if(!strcmp(argv[1],"recovery"))recovery();
    else if(!strcmp(argv[1],"collisions"))collisions();
    else if(!strcmp(argv[1],"full"))full();
    else if(!strcmp(argv[1],"stress"))stress();
    else if(!strcmp(argv[1],"keyboard"))keyboard();
    else return 2;
    return 0;
}