// Compile the production code together to exercise the actual GATT callbacks.
#define D1_PAD_HOST_TEST 1
#include "d1_stadia.c"
#include "d1_pad.c"

static void test_decoder(void)
{
    uint8_t p[10]={8,0,0,128,128,128,128,0,0,0},b;
    assert(!d1_stadia_name(NULL,6));
    assert(!d1_stadia_name((const uint8_t*)"Gamepad",7));
    assert(d1_stadia_name((const uint8_t*)"StadiaABCD-1001",15));
    assert(d1_stadia_name((const uint8_t*)"Google Stadia",13));
    assert(!d1_stadia_decode(3,NULL,9,0,&b) && b==0);
    assert(!d1_stadia_decode(3,p,9,0,NULL));
    assert(!d1_stadia_decode(2,p,9,0,&b) && b==0);
    for(size_t i=0;i<32;++i)
        assert(d1_stadia_decode(3,p,i,0,&b)==(i==9||i==10));
    for(int i=0;i<256;++i) {
        p[0]=(uint8_t)i;
        bool valid=d1_stadia_decode(3,p,9,0,&b);
        assert(valid==(i<9||i==15));
        if(i<8) {
            assert(b==(1u<<(i/2)));
            if(i&1) {
                uint8_t old=(uint8_t)(1u<<(((i/2)+1)&3));
                assert(d1_stadia_decode(3,p,10,old,&b) && b==old);
            }
        } else assert(!b);
    }
    p[0]=15;
    p[2]=0x40;
    assert(d1_stadia_decode(3,p,9,0,&b) && b==16);
    p[1]=0x20;
    assert(d1_stadia_decode(3,p,10,0,&b) && b==48);
    p[2]=0;
    assert(d1_stadia_decode(3,p,9,0,&b) && b==32);
    p[1]=0;
    p[3]=0;
    assert(!d1_stadia_decode(3,p,9,0,&b));
    p[3]=176;
    assert(d1_stadia_decode(3,p,9,0,&b) && b==2);
    p[3]=160;
    assert(d1_stadia_decode(3,p,9,b,&b) && b==2);
    p[3]=159;
    assert(d1_stadia_decode(3,p,9,b,&b) && !b);
    p[3]=40;p[4]=44;
    assert(d1_stadia_decode(3,p,9,1,&b) && b==1);
    assert(d1_stadia_decode(3,p,9,8,&b) && b==8);
    p[0]=4;
    assert(d1_stadia_decode(3,p,10,8,&b) && b==4);
    p[0]=8;
    for(int x=1;x<256;++x) for(int y=1;y<256;++y) {
        p[3]=(uint8_t)x;p[4]=(uint8_t)y;
        assert(d1_stadia_decode(3,p,9,0,&b));
        assert((b&(b-1))==0 && b<16);
    }
}
static void advance(int t)
{
    clock_us+=(int64_t)t*1000;
    run_tick();
}
static void disconnected(void)
{
    struct ble_gap_event e={.type=BLE_GAP_EVENT_DISCONNECT};
    e.disconnect.conn.conn_handle=7;
    e.disconnect.reason=BLE_ERR_REM_USER_CONN_TERM;
    gap_cb(&e,NULL);
    assert(h.phase==IDLE && !guarded() && !status.connected && !status.buttons);
}
static void connect_encrypted(bool pass)
{
    assert(h.phase==WAIT_DARK && !guarded());
    atomic_store(&grant,GRANTED);
    run_tick();
    assert(h.phase==LINK && guarded());
    struct ble_gap_event e={.type=BLE_GAP_EVENT_CONNECT};
    e.connect.conn_handle=7;
    gap_cb(&e,NULL);
    assert(h.phase==SECURE && !status.connected);
    enc=pass;
    e.type=BLE_GAP_EVENT_ENC_CHANGE;
    e.enc_change.conn_handle=7;
    gap_cb(&e,NULL);
    assert(h.phase==(pass?IDENTITY:CLOSING));
}
static void test_session(void)
{
    assert(!d1_pad_forget());
    assert(d1_pad_init());
    report_sync_timeout();
    assert(!status.initialized && !strcmp(status.state,"sync_timeout"));
    assert(!d1_pad_forget());
    on_sync();
    report_sync_timeout();
    assert(status.initialized && !strcmp(status.state,"idle") && !status.error);
    advance(1000);
    assert(!scanning && status.initialized);
    d1_pad_enable(true);
    run_tick();
    assert(scanning && status.searching && !h.known);
    struct ble_gap_disc_desc d={.data=(const uint8_t*)"Gamepad",.length_data=7};
    d.addr=paired;
    candidate(&d);
    assert(scanning);
    d.data=(const uint8_t*)"StadiaABCD";d.length_data=10;
    candidate(&d);
    run_tick();
    assert(!scanning && h.phase==WAIT_DARK && !attempts);
    atomic_store(&grant,DENIED);
    run_tick();
    assert(!attempts && !guarded() && h.phase==IDLE);
    advance(2000);candidate(&d);
    connect_encrypted(false);
    disconnected();
    const struct ble_gatt_error ok={0},end={BLE_HS_EDONE};
    advance(2000);candidate(&d);
    connect_encrypted(true);
    uint8_t pid[]={2,0xd1,0x18,0,0x93,1,0};
    struct os_mbuf om={7,pid};
    struct ble_gatt_attr a={&om};
    bonds=1;
    assert(identity(7,&ok,&a,NULL)==1 && h.phase==CLOSING);
    disconnected();
    advance(15000);
    assert(!scanning && status.bonded && !strcmp(status.state,"bad_identity"));
    d1_pad_enable(false);run_tick();d1_pad_enable(true);advance(10000);
    assert(!scanning && !unpairs);
    assert(d1_pad_forget());
    run_tick();
    atomic_store(&grant,GRANTED);
    run_tick();
    assert(!h.blocked && unpairs==1 && !status.bonded);
    unpairs=0;
    advance(2000);candidate(&d);
    connect_encrypted(true);
    pid[4]=0x94;
    identity(7,&ok,&a,NULL);
    identity(7,&end,NULL,NULL);
    assert(h.phase==SERVICE);
    struct ble_gatt_svc svc={1,40};
    hid_service(7,&ok,&svc,NULL);
    hid_service(7,&end,NULL,NULL);
    assert(h.phase==CHARS);
    struct ble_gatt_chr first={{HID_REPORT},10,11,16},second={{HID_REPORT},20,21,16};
    characteristic(7,&ok,&first,NULL);
    characteristic(7,&ok,&second,NULL);
    characteristic(7,&end,NULL,NULL);
    assert(h.phase==DESCS && h.count==2 && h.stop[0]==19 && h.stop[1]==40);
    for(uint16_t n=11;n<30;n+=10) {
        struct ble_gatt_dsc r={{REPORT_REF},(uint16_t)(n+1)},cc={{CLIENT_CFG},(uint16_t)(n+2)};
        descriptor(7,&ok,n,&r,NULL);
        descriptor(7,&ok,n,&cc,NULL);
        descriptor(7,&end,n,NULL,NULL);
        assert(h.phase==REF);
        uint8_t ref[]={3,(uint8_t)(n==11?2:1)};
        om.len=2;om.data=ref;
        reference(7,&ok,&a,NULL);
    }
    assert(h.phase==SUBSCRIBE && h.input==21 && !status.connected);
    subscribed(7,&ok,NULL,NULL);
    bonds=1;
    advance(400);
    advance(60000);
    assert(h.phase==READY && !guarded() && status.bonded && !status.connected);
    uint8_t p[]={6,0,0x40,128,128,128,128,0,0};
    om.len=9;om.data=p;
    struct ble_gap_event e={.type=BLE_GAP_EVENT_NOTIFY_RX};
    e.notify_rx.conn_handle=7;e.notify_rx.attr_handle=11;e.notify_rx.om=&om;
    gap_cb(&e,NULL);
    assert(!status.seq);
    e.notify_rx.attr_handle=21;
    om.len=8;
    gap_cb(&e,NULL);
    assert(status.rejected==1 && !status.connected);
    om.len=9;
    gap_cb(&e,NULL);
    assert(status.connected && status.seq==1 && status.buttons==24);
    d1_pad_enable(false);
    d1_pad_status_t s;
    d1_pad_get(&s);
    assert(!s.buttons && !s.connected);
    d1_pad_enable(true);
    run_tick();
    assert(h.phase==CLOSING && status.disconnects==1);
    disconnected();
    gap_cb(&e,NULL);
    assert(status.seq==1);
    run_tick();advance(2000);
    assert(scanning && h.known);
    d.addr.val[0]++;
    candidate(&d);
    assert(scanning);
    d.addr=paired;d.addr.type=2;d.length_data=0;
    candidate(&d);
    connect_encrypted(true);
    advance(10700);
    assert(h.phase==CLOSING);
    disconnected();
    assert(d1_pad_forget() && !d1_pad_forget());
    run_tick();
    assert(h.phase==UNBIND && !unpairs);
    atomic_store(&grant,GRANTED);
    run_tick();
    assert(unpairs==1 && !bonds && !status.bonded && !guarded());
    advance(2000);
    d.addr=paired;d.length_data=10;
    candidate(&d);
    connect_encrypted(true);
    om.len=7;om.data=pid;
    identity(7,&ok,&a,NULL);identity(7,&end,NULL,NULL);
    hid_service(7,&ok,&svc,NULL);hid_service(7,&end,NULL,NULL);
    characteristic(7,&end,NULL,NULL);
    assert(h.phase==CLOSING);
    disconnected();advance(20000);
    assert(!scanning && !strcmp(status.state,"bad_report"));
    assert(d1_pad_forget());
    run_tick();
    atomic_store(&grant,GRANTED);
    run_tick();advance(2000);
    assert(!h.blocked && scanning);
    candidate(&d);connect_encrypted(true);
    change(REF,"report_ref",0);
    const struct ble_gatt_error timeout={.status=BLE_HS_ETIMEOUT};
    reference(7,&timeout,NULL,NULL);
    assert(h.phase==CLOSING && !h.blocked);
    disconnected();advance(2000);
    assert(!h.blocked && scanning);
}
int main(void)
{
    test_decoder();
    test_session();
    return 0;
}
