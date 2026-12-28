// D1-19C: single Stadia BLE HID central. GAP and GATT transactions run on
// the NimBLE host event queue. Only pad_worker may wait for a dark rail.
#include "d1_pad.h"
#include "d1_stadia.h"
#ifndef D1_PAD_HOST_TEST
#include "d1_control.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#else
#include "pad_hal.h"
#endif
#include <stdatomic.h>
#include <string.h>

void ble_store_config_init(void);
enum { NO_LINK=0xffff, PAD_INPUT_LIMIT=8, HID_SERVICE=0x1812, DEVICE_INFO=0x180a, PNP_ID=0x2a50,
       HID_REPORT=0x2a4d, REPORT_REF=0x2908, CLIENT_CFG=0x2902 };
enum { IDLE, SCAN, WAIT_DARK, LINK, SECURE, IDENTITY, DIS, DIS_CHARS, DIS_READ, SERVICE, CHARS,
       DESCS, REF, SUBSCRIBE, READY, CLOSING, UNBIND };
enum { NO_GRANT, REQUESTED, GRANTED, DENIED };
static atomic_int grant;
static atomic_bool wanted, forget, started, synced, tick_queued, cancel;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static d1_pad_status_t status={.state="off"};
static struct ble_npl_event tick_evt;
static struct {
    int phase;
    uint16_t link, begin, end, input, cccd, ref, pnp_handle;
    uint16_t attr[PAD_INPUT_LIMIT], stop[PAD_INPUT_LIMIT];
    unsigned count, item;
    bool pnp, known, subscribed, series;
    uint8_t input_id;
    const char *blocked;
    unsigned malformed;
    ble_addr_t peer, candidate;
    uint8_t own;
    int64_t next, deadline, settled;
} h={.link=NO_LINK};
static int gap_cb(struct ble_gap_event *e, void *arg);
static int bond_list(ble_addr_t *one);
static int64_t ms(void) {return esp_timer_get_time()/1000;}
static void change(int phase, const char *state, int failure)
{
    h.phase=phase;
    portENTER_CRITICAL(&mux);
    status.state=state;
    if (failure) status.error=failure;
    status.searching=phase==SCAN;
    if (phase!=READY) {
        if (status.connected) ++status.disconnects;
        status.connected=false;
        status.buttons=0;
    }
    portEXIT_CRITICAL(&mux);
}
static void bond_status(bool bonded)
{
    portENTER_CRITICAL(&mux);
    status.bonded=bonded;
    portEXIT_CRITICAL(&mux);
}
void d1_pad_get(d1_pad_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&mux);
    *out=status;
    portEXIT_CRITICAL(&mux);
    if (!atomic_load(&wanted) || atomic_load(&cancel) || atomic_load(&forget)) {
        out->buttons=0;
        out->connected=false;
    }
}
void d1_pad_enable(bool enable)
{
    if (atomic_exchange(&wanted,enable) && !enable) atomic_store(&cancel,true);
}
bool d1_pad_forget(void)
{
    return atomic_load(&started) && atomic_load(&synced) && !atomic_exchange(&forget,true);
}
static bool allowed(void)
{
    return atomic_load(&wanted) && !atomic_load(&cancel) && !atomic_load(&forget);
}
static bool guarded(void) {return atomic_load(&grant)==GRANTED;}
static bool current(uint16_t conn, int phase)
{
    return h.link==conn && h.phase==phase && allowed() && guarded();
}
static void done(const char *reason, int error)
{
    h.link=NO_LINK;
    h.subscribed=false;
    h.next=ms()+(error?1800:450);
    if (h.blocked && atomic_load(&synced)) (void)bond_list(&h.peer);
    change(IDLE,h.blocked?h.blocked:reason,h.blocked?BLE_HS_EREJECT:error);
    atomic_store(&grant,NO_GRANT);
}
static void stop_link(int error)
{
    if (h.link==NO_LINK && h.phase!=LINK) {
        if (h.phase==SCAN) (void)ble_gap_disc_cancel();
        done(error?"retry":"off",error);
        return;
    }
    change(CLOSING,"closing",error);
    h.deadline=ms()+1100;
    if (h.link!=NO_LINK) (void)ble_gap_terminate(h.link,BLE_ERR_REM_USER_CONN_TERM);
    else (void)ble_gap_conn_cancel();
}
// Security may persist a bond before the peer's HID identity is available.
// Quarantine for this boot; never delete credentials as a side effect of
// validation, and never repeatedly darken the display for a rejected peer.
static void mismatch(const char *why)
{
    h.blocked=why;
    stop_link(BLE_HS_EREJECT);
}
static void check(int rc) {if (rc) stop_link(rc);}
static bool copy_attr(const struct ble_gatt_attr *attr, uint8_t *buf, uint16_t n)
{
    return attr && attr->om && OS_MBUF_PKTLEN(attr->om)==n &&
           os_mbuf_copydata(attr->om,0,n,buf)==0;
}
static void next_input(void);
static int subscribed(uint16_t c,const struct ble_gatt_error *err,struct ble_gatt_attr *attr,void *arg)
{
    (void)arg;(void)attr;
    if (!current(c,SUBSCRIBE)) return 0;
    if (err->status) {stop_link(err->status);return 0;}
    h.subscribed=true;
    h.settled=ms()+300;
    h.malformed=0;
    change(READY,"wait_input",0);
    return 0;
}
static int reference(uint16_t c,const struct ble_gatt_error *err,struct ble_gatt_attr *a,void *arg)
{
    (void)arg;
    if (!current(c,REF)) return 0;
    uint8_t buf[2];
    // A transient ATT failure proves nothing about the report layout.
    if (err->status) {stop_link(err->status);return 0;}
    bool read_ok=copy_attr(a,buf,2);
    if (read_ok) {
        portENTER_CRITICAL(&mux);
        status.report_id=buf[0]; status.report_type=buf[1];
        portEXIT_CRITICAL(&mux);
    }
    // The original controller uses ID 3. Only the measured Series alias
    // may report ID 1. In both cases require an input report descriptor.
    if (!read_ok || (h.series ? (buf[0]!=1 || buf[1]!=1) : !d1_stadia_ref(buf,2))) {
        next_input();return 0;
    }
    static const uint8_t notify[2]={1,0};
    h.input_id=buf[0];
    h.input=h.attr[h.item-1];
    change(SUBSCRIBE,"subscribe",0);
    check(ble_gattc_write_flat(c,h.cccd,notify,sizeof(notify),subscribed,NULL));
    return 0;
}
static int descriptor(uint16_t c,const struct ble_gatt_error *err,uint16_t value,
                      const struct ble_gatt_dsc *dsc,void *arg)
{
    (void)arg;(void)value;
    if (!current(c,DESCS)) return 0;
    if (!err->status && dsc) {
        uint16_t u=ble_uuid_u16(&dsc->uuid.u);
        if (u==CLIENT_CFG) h.cccd=dsc->handle;
        else if (u==REPORT_REF) h.ref=dsc->handle;
    } else if (err->status==BLE_HS_EDONE) {
        if (!h.cccd || !h.ref) next_input();
        else {
            change(REF,"report_ref",0);
            check(ble_gattc_read(c,h.ref,reference,NULL));
        }
    } else stop_link(err->status?err->status:BLE_HS_EBADDATA);
    return 0;
}
static void next_input(void)
{
    while (h.item<h.count) {
        unsigned i=h.item++;
        if (h.stop[i]<=h.attr[i]) continue;
        h.cccd=h.ref=0;
        change(DESCS,"descriptors",0);
        // NimBLE takes the characteristic VALUE handle and adds one itself.
        check(ble_gattc_disc_all_dscs(h.link,h.attr[i],h.stop[i],descriptor,NULL));
        return;
    }
    mismatch("bad_report");
}
static int characteristic(uint16_t c,const struct ble_gatt_error *err,
                          const struct ble_gatt_chr *ch,void *arg)
{
    (void)arg;
    if (!current(c,CHARS)) return 0;
    if (!err->status && ch) {
        if (h.count && h.stop[h.count-1]==h.end) h.stop[h.count-1]=ch->def_handle-1;
        if (ble_uuid_u16(&ch->uuid.u)==HID_REPORT && (ch->properties&BLE_GATT_CHR_PROP_NOTIFY)) {
            if (h.count>=PAD_INPUT_LIMIT) {mismatch("bad_report");return 1;}
            h.attr[h.count]=ch->val_handle;
            h.stop[h.count++]=h.end;
        }
    } else if (err->status==BLE_HS_EDONE) next_input();
    else stop_link(err->status?err->status:BLE_HS_EBADDATA);
    return 0;
}
static int hid_service(uint16_t c,const struct ble_gatt_error *err,
                       const struct ble_gatt_svc *svc,void *arg)
{
    (void)arg;
    if (!current(c,SERVICE)) return 0;
    if (!err->status && svc) {
        h.begin=svc->start_handle;h.end=svc->end_handle;
    } else if (err->status==BLE_HS_EDONE && h.begin && h.end>h.begin) {
        h.count=h.item=0;
        change(CHARS,"reports",0);
        check(ble_gattc_disc_all_chrs(c,h.begin,h.end,characteristic,NULL));
    } else if (err->status==BLE_HS_EDONE) mismatch("bad_report");
    else stop_link(err->status?err->status:BLE_HS_EREJECT);
    return 0;
}
static void start_hid(uint16_t c)
{
    h.begin=h.end=0;
    change(SERVICE,"hid",0);
    check(ble_gattc_disc_svc_by_uuid(c,BLE_UUID16_DECLARE(HID_SERVICE),hid_service,NULL));
}

static bool valid_pnp(const struct ble_gatt_attr *a)
{
    uint8_t v[7]={0};
    uint16_t len=a && a->om ? OS_MBUF_PKTLEN(a->om) : 0;
    bool ok=copy_attr(a,v,sizeof(v));
    portENTER_CRITICAL(&mux);
    status.pnp_len=len;
    status.id_source=v[0];
    status.vid=(uint16_t)(v[1]|(v[2]<<8));
    status.pid=(uint16_t)(v[3]|(v[4]<<8));
    portEXIT_CRITICAL(&mux);
    h.series=ok && d1_stadia_series_pnp(v,sizeof(v));
    return ok && (h.series || d1_stadia_pnp(v,sizeof(v)));
}

// Read by handle has exactly one completion, unlike Read By Type.
static int dis_value(uint16_t c,const struct ble_gatt_error *err,struct ble_gatt_attr *a,void *arg)
{
    (void)arg;
    if (!current(c,DIS_READ)) return 0;
    portENTER_CRITICAL(&mux);
    status.read_rc=err->status;
    portEXIT_CRITICAL(&mux);
    if (err->status) stop_link(err->status);
    else if (!valid_pnp(a)) mismatch("bad_identity");
    else start_hid(c);
    return 0;
}
static int dis_characteristic(uint16_t c,const struct ble_gatt_error *err,
                              const struct ble_gatt_chr *ch,void *arg)
{
    (void)arg;
    if (!current(c,DIS_CHARS)) return 0;
    if (!err->status && ch) {
        if (ble_uuid_u16(&ch->uuid.u)==PNP_ID) {
            if (h.pnp_handle || ch->val_handle<=h.begin || ch->val_handle>h.end) {
                mismatch("bad_identity");return 1;
            }
            h.pnp_handle=ch->val_handle;
        }
    } else if (err->status==BLE_HS_EDONE && h.pnp_handle) {
        change(DIS_READ,"pnp_read",0);
        check(ble_gattc_read(c,h.pnp_handle,dis_value,NULL));
    } else if (err->status==BLE_HS_EDONE) mismatch("no_pnp");
    else stop_link(err->status?err->status:BLE_HS_EBADDATA);
    return 0;
}
static int dis_service(uint16_t c,const struct ble_gatt_error *err,
                       const struct ble_gatt_svc *svc,void *arg)
{
    (void)arg;
    if (!current(c,DIS)) return 0;
    if (!err->status && svc) {
        if (h.begin || !svc->start_handle || svc->start_handle>=svc->end_handle) {
            mismatch("bad_identity");return 1;
        }
        h.begin=svc->start_handle;h.end=svc->end_handle;
    } else if (err->status==BLE_HS_EDONE && h.begin) {
        change(DIS_CHARS,"pnp_chars",0);
        check(ble_gattc_disc_all_chrs(c,h.begin,h.end,dis_characteristic,NULL));
    } else if (err->status==BLE_HS_EDONE) mismatch("no_dis");
    else stop_link(err->status?err->status:BLE_HS_EBADDATA);
    return 0;
}
static int identity(uint16_t c,const struct ble_gatt_error *err,struct ble_gatt_attr *attr,void *arg)
{
    (void)arg;
    if (!current(c,IDENTITY)) return 0;
    if (!err->status && attr) {
        if (!valid_pnp(attr)) {
            mismatch("bad_identity");return 1;
        }
        h.pnp=true;
    } else if (err->status==BLE_HS_EDONE && h.pnp) {
        start_hid(c);
    } else if (!h.pnp && (err->status==BLE_HS_EDONE ||
                          err->status==BLE_HS_ATT_ERR(BLE_ATT_ERR_ATTR_NOT_FOUND))) {
        // Only a missing attribute triggers discovery. A returned wrong ID
        // always fails closed; do not let a different read override it.
        portENTER_CRITICAL(&mux);
        status.uuid_rc=err->status; status.by_handle=true;
        portEXIT_CRITICAL(&mux);
        h.begin=h.end=h.pnp_handle=0;
        change(DIS,"device_info",0);
        check(ble_gattc_disc_svc_by_uuid(c,BLE_UUID16_DECLARE(DEVICE_INFO),dis_service,NULL));
    } else stop_link(err->status?err->status:BLE_HS_EREJECT);
    return 0;
}
static void encrypted(uint16_t c)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(c,&desc) || !desc.sec_state.encrypted) {
        stop_link(BLE_HS_EREJECT);return;
    }
    if (!current(c,SECURE)) return;
    portENTER_CRITICAL(&mux);
    status.uuid_rc=status.read_rc=0;status.by_handle=false;
    status.pnp_len=status.vid=status.pid=status.report_len=0;
    status.id_source=status.report_id=status.report_type=0;
    portEXIT_CRITICAL(&mux);
    h.input_id=0;h.series=false;h.pnp=false;
    change(IDENTITY,"pnp",0);
    check(ble_gattc_read_by_uuid(c,1,0xffff,BLE_UUID16_DECLARE(PNP_ID),identity,NULL));
}
static void input(struct os_mbuf *om)
{
    uint8_t buf[16], buttons=0;
    uint16_t n=OS_MBUF_PKTLEN(om);
    uint16_t wire_length=n;
    if (n>sizeof(buf) || os_mbuf_copydata(om,0,n,buf)) n=0;
    portENTER_CRITICAL(&mux);
    status.report_len=wire_length;
    bool valid=h.series ? d1_stadia_series_decode(h.input_id,buf,n,status.buttons,&buttons) :
                          d1_stadia_decode(h.input_id,buf,n,status.buttons,&buttons);
    if (!valid) {
        ++status.rejected;
        ++h.malformed;
    } else {
        h.malformed=0;
        status.buttons=buttons;
        status.connected=true;
        status.state="connected";
        status.error=0;
        ++status.seq;
    }
    portEXIT_CRITICAL(&mux);
    if (h.malformed>=3) mismatch("bad_report");
}
static bool same_id(const ble_addr_t *a,const ble_addr_t *b)
{
    return (a->type&1)==(b->type&1) && !memcmp(a->val,b->val,6);
}
static void candidate(const struct ble_gap_disc_desc *d)
{
    if (h.phase!=SCAN || !allowed()) return;
    if (h.known) {
        if (!same_id(&h.peer,&d->addr)) return;
    } else {
        struct ble_hs_adv_fields adv={0};
        if (!d->length_data || ble_hs_adv_parse_fields(&adv,d->data,d->length_data) ||
            !d1_stadia_name(adv.name,adv.name_len)) return;
    }
    if (ble_gap_disc_cancel()) return;
    h.candidate=d->addr;
    change(WAIT_DARK,"prepare_link",0);
    atomic_store(&grant,REQUESTED);
}
static int gap_cb(struct ble_gap_event *e,void *arg)
{
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_DISC: candidate(&e->disc);break;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (h.phase==SCAN) done("retry",e->disc_complete.reason);
        break;
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) {
            done("link_failed",e->connect.status);break;
        }
        h.link=e->connect.conn_handle;
        if (!current(h.link,LINK)) {stop_link(0);break;}
        change(SECURE,"security",0);
        int rc=ble_gap_security_initiate(h.link);
        if (rc==BLE_HS_EALREADY) {
            struct ble_gap_conn_desc d;
            if (!ble_gap_conn_find(h.link,&d) && d.sec_state.encrypted) encrypted(h.link);
        } else check(rc);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (h.link==e->enc_change.conn_handle && h.phase!=CLOSING) {
            if (e->enc_change.status) stop_link(e->enc_change.status);
            else encrypted(h.link);
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // Never replace an existing bond implicitly; the user can forget it over USB.
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    case BLE_GAP_EVENT_DISCONNECT:
        if (e->disconnect.conn.conn_handle==h.link) done("disconnected",e->disconnect.reason);
        break;
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (h.link==e->notify_rx.conn_handle && h.phase==READY && h.subscribed &&
            e->notify_rx.attr_handle==h.input && e->notify_rx.om && allowed()) input(e->notify_rx.om);
        break;
    default:break;
    }
    return 0;
}

static int bond_list(ble_addr_t *one)
{
    ble_addr_t peers[2]={0};
    int n=0;
    int rc=ble_store_util_bonded_peers(peers,&n,2);
    if (rc || n<0 || n>1) return -1;
    if (n) *one=peers[0];
    bond_status(n!=0);
    return n;
}
static void run_tick(void)
{
    int64_t now=ms();
    if (!atomic_load(&synced)) return;
    if (h.phase==CLOSING) {
        if (now>=h.deadline) {
            if (h.link!=NO_LINK) {
                struct ble_gap_conn_desc desc;
                if (!ble_gap_conn_find(h.link,&desc)) {
                    (void)ble_gap_terminate(h.link,BLE_ERR_REM_USER_CONN_TERM);
                    h.deadline=now+800;return;
                }
            } else if (ble_gap_conn_active()) {
                (void)ble_gap_conn_cancel();h.deadline=now+800;return;
            }
            done("retry",BLE_HS_ETIMEOUT);
        }
        return;
    }
    if (h.phase==UNBIND) {
        if (atomic_load(&grant)==REQUESTED) return;
        if (!guarded()) {
            atomic_store(&forget,false);done("power_denied",BLE_HS_EREJECT);return;
        }
        int n=bond_list(&h.peer);
        int rc=n<0?BLE_HS_EREJECT:n==0?0:ble_gap_unpair(&h.peer);
        if (!rc && bond_list(&h.peer)!=0) rc=BLE_HS_EBADDATA;
        if (!rc) h.blocked=NULL;
        atomic_store(&forget,false);
        done(rc?"forget_failed":"forgotten",rc);
        return;
    }
    if (!allowed()) {
        if (h.phase!=IDLE) {stop_link(0);return;}
        atomic_store(&cancel,false);
        if (atomic_load(&forget)) {
            change(UNBIND,"forget",0);
            atomic_store(&grant,REQUESTED);
        } else change(IDLE,h.blocked?h.blocked:"off",0);
        return;
    }
    if (h.blocked) return;
    if (h.phase==READY) {
        if (guarded() && now>=h.settled) {
            // Security and report setup have completed; no storage is needed
            // for gameplay. Restore the display even if the pad is idle.
            h.known=bond_list(&h.peer)>0;
            atomic_store(&grant,NO_GRANT);
        }
        // A stationary pad may not notify until a physical button changes.
        return;
    }
    if (h.phase==WAIT_DARK) {
        if (atomic_load(&grant)==REQUESTED) return;
        if (!guarded()) {done("power_denied",BLE_HS_EREJECT);return;}
        change(LINK,"connecting",0);
        h.deadline=now+10500;
        int rc=ble_gap_connect(h.own,&h.candidate,4500,NULL,gap_cb,NULL);
        if (rc) done("link_failed",rc);
        return;
    }
    if (h.phase>=LINK && h.phase<=SUBSCRIBE) {
        if (!guarded() || now>=h.deadline) stop_link(BLE_HS_ETIMEOUT);
        return;
    }
    if (h.phase==SCAN) {
        if (!ble_gap_disc_active()) done("retry",0);
        return;
    }
    if (now<h.next) return;
    int n=bond_list(&h.peer);
    if (n<0) {done("bond_error",BLE_HS_EREJECT);return;}
    h.known=n!=0;
    struct ble_gap_disc_params scan={0};
    scan.passive=0;scan.filter_duplicates=1;
    scan.itvl=0x70;scan.window=0x30;
    change(SCAN,h.known?"reconnect":"pairing",0);
    int rc=ble_gap_disc(h.own,6500,&scan,gap_cb,NULL);
    if (rc) done("scan_failed",rc);
}
static void host_tick(struct ble_npl_event *ev)
{
    (void)ev;
    run_tick();
    atomic_store(&tick_queued,false);
}
static void on_reset(int reason)
{
    atomic_store(&synced,false);
    done("host_reset",reason);
    portENTER_CRITICAL(&mux);
    status.initialized=false;
    portEXIT_CRITICAL(&mux);
}
static void on_sync(void)
{
    int rc=ble_hs_util_ensure_addr(0);
    if (!rc) rc=ble_hs_id_infer_auto(0,&h.own);
    if (rc) {done("address_failed",rc);return;}
    h.next=ms()+450;
    change(IDLE,h.blocked?h.blocked:"idle",0);
    portENTER_CRITICAL(&mux);
    status.initialized=true;
    status.state=h.blocked?h.blocked:"idle";
    if (!h.blocked) status.error=0;
    portEXIT_CRITICAL(&mux);
    atomic_store(&synced,true);
}
static void report_sync_timeout(void)
{
    // The SDK's FreeRTOS host launcher has no task creation return value.
    // Leave the stack disabled until on_sync(), including after a late sync.
    // Never mutate h from the worker once host callbacks are possible.
    portENTER_CRITICAL(&mux);
    if (!status.initialized) {
        status.state="sync_timeout";
        status.error=BLE_HS_ETIMEOUT;
    }
    portEXIT_CRITICAL(&mux);
}
static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}
static int host_init(void)
{
    int rc=nimble_port_init();
    if (rc) return rc;
    ble_hs_cfg.reset_cb=on_reset;
    ble_hs_cfg.sync_cb=on_sync;
    ble_hs_cfg.sm_io_cap=BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding=1;
    ble_hs_cfg.sm_sc=1;
    ble_hs_cfg.sm_mitm=0;
    ble_hs_cfg.sm_our_key_dist=BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist=BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb=ble_store_util_status_rr;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    (void)ble_svc_gap_device_name_set("D1 Matrix");
    ble_store_config_init();
    ble_npl_event_init(&tick_evt,host_tick,NULL);
    nimble_port_freertos_init(host_task);
    return 0;
}
static void wait_ms(uint32_t n) {vTaskDelay(pdMS_TO_TICKS(n));}
static void pad_worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (!atomic_load(&wanted) && !atomic_load(&forget)) {wait_ms(60);continue;}
        change(IDLE,"starting",0);
        if (!d1_control_pad_dark()) {
            atomic_store(&forget,false);
            change(IDLE,"power_denied",BLE_HS_EREJECT);
            wait_ms(1600);continue;
        }
        int rc=host_init();
        int64_t timeout=ms()+5500;
        while (!rc && !atomic_load(&synced) && ms()<timeout) wait_ms(30);
        if (!rc && !atomic_load(&synced)) report_sync_timeout();
        d1_control_pad_release();
        if (rc) {
            // A partial host initialization is never retried in-place.
            change(IDLE,"init_failed",rc);
            atomic_store(&started,false);atomic_store(&forget,false);
            vTaskDelete(NULL);return;
        }
        break;
    }
    bool dark=false;
    int64_t expiry=0;
    for (;;) {
        if (dark && (atomic_load(&grant)!=GRANTED || ms()>=expiry)) {
            if (ms()>=expiry) {
                int state=GRANTED;
                atomic_compare_exchange_strong(&grant,&state,DENIED);
            }
            dark=false;
            d1_control_pad_release();
        }
        if (atomic_load(&grant)==REQUESTED && !dark) {
            dark=d1_control_pad_dark();
            expiry=ms()+13000;
            int state=REQUESTED;
            atomic_compare_exchange_strong(&grant,&state,dark?GRANTED:DENIED);
        }
        if (atomic_load(&synced) && !atomic_exchange(&tick_queued,true))
            ble_npl_eventq_put(nimble_port_get_dflt_eventq(),&tick_evt);
        wait_ms(40);
    }
}
bool d1_pad_init(void)
{
    if (atomic_exchange(&started,true)) return true;
    if (xTaskCreatePinnedToCore(pad_worker,"d1_pad",5120,NULL,4,NULL,0)!=pdPASS) {
        atomic_store(&started,false);
        change(IDLE,"task_failed",BLE_HS_ENOMEM);
        return false;
    }
    return true;
}
