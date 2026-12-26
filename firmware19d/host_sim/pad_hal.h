#pragma once
// A single-threaded test shim. It supplies events, not protocol decisions.
#include <assert.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#ifdef _MSC_VER
typedef bool atomic_bool;
typedef int atomic_int;
#define atomic_store(p,v) (*(p)=(v))
#define atomic_load(p) (*(p))
static inline bool atomic_exchange(bool *p,bool v){bool old=*p;*p=v;return old;}
static inline bool atomic_compare_exchange_strong(int *p,int *v,int n)
{if(*p!=*v){*v=*p;return false;}*p=n;return true;}
#endif
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
enum {BLE_HS_EDONE=1,BLE_HS_EREJECT,BLE_HS_ETIMEOUT,BLE_HS_EBADDATA,
BLE_ERR_REM_USER_CONN_TERM,BLE_HS_EALREADY,BLE_GAP_REPEAT_PAIRING_IGNORE,
BLE_GAP_EVENT_DISC,BLE_GAP_EVENT_DISC_COMPLETE,BLE_GAP_EVENT_CONNECT,
BLE_GAP_EVENT_ENC_CHANGE,BLE_GAP_EVENT_REPEAT_PAIRING,BLE_GAP_EVENT_DISCONNECT,
BLE_GAP_EVENT_NOTIFY_RX,BLE_HS_IO_NO_INPUT_OUTPUT,BLE_HS_ENOMEM};
#define BLE_GATT_CHR_PROP_NOTIFY 16
#define BLE_SM_PAIR_KEY_DIST_ENC 1
#define BLE_SM_PAIR_KEY_DIST_ID 2
#define pdPASS 1
#define pdMS_TO_TICKS(t) (t)
static int64_t clock_us;
static bool scanning,enc;
static int attempts,bonds,unpairs;
struct os_mbuf{uint16_t len;uint8_t *data;};
#define OS_MBUF_PKTLEN(m) ((m)->len)
#define os_mbuf_copydata(m,o,n,b) (memcpy((b),(m)->data+(o),(n)),0)
typedef struct {uint8_t type,val[6];} ble_addr_t;
static ble_addr_t paired={0,{1,2,3,4,5,6}};
struct ble_gatt_error{int status;};
struct ble_gatt_attr{struct os_mbuf*om;};
struct ble_gatt_dsc{struct{uint16_t u;}uuid;uint16_t handle;};
struct ble_gatt_chr{struct{uint16_t u;}uuid;uint16_t def_handle,val_handle;int properties;};
struct ble_gatt_svc{uint16_t start_handle,end_handle;};
struct ble_gap_conn_desc{struct{bool encrypted;}sec_state;uint16_t conn_handle;};
struct ble_hs_adv_fields{const uint8_t*name;uint8_t name_len;};
struct ble_gap_disc_desc{const uint8_t*data;uint8_t length_data;ble_addr_t addr;};
struct ble_gap_event{int type;struct ble_gap_disc_desc disc;
struct{int reason;}disc_complete;struct{int status;uint16_t conn_handle;}connect,enc_change;
struct{struct ble_gap_conn_desc conn;int reason;}disconnect;
struct{uint16_t attr_handle,conn_handle;struct os_mbuf*om;}notify_rx;};
struct ble_gap_disc_params{int passive,filter_duplicates,itvl,window;};
struct ble_npl_event{int foo;};
static struct {void(*reset_cb)(int);void(*sync_cb)(void);int sm_io_cap,sm_bonding,
sm_sc,sm_mitm,sm_our_key_dist,sm_their_key_dist,store_status_cb;} ble_hs_cfg;
#define ble_store_util_status_rr 1
#define esp_timer_get_time() clock_us
#define ble_gap_disc_cancel() (scanning=false,0)
#define ble_gap_terminate(h,r) 0
#define ble_gap_conn_cancel() 0
#define ble_gattc_write_flat(c,h,b,n,cb,a) ((void)(cb),assert((h)==23 && (b)[0]==1 && (b)[1]==0),0)
#define ble_gattc_read(c,h,cb,a) ((void)(cb),0)
#define ble_gattc_disc_all_dscs(c,start,end,cb,a) ((void)(cb),0)
#define ble_gattc_disc_all_chrs(c,start,end,cb,a) ((void)(cb),0)
#define ble_gattc_disc_svc_by_uuid(c,u,cb,a) ((void)(cb),0)
#define ble_gattc_read_by_uuid(c,start,end,u,cb,a) ((void)(cb),0)
#define ble_uuid_u16(p) (*(p))
#define ble_gap_conn_find(c,d) ((d)->sec_state.encrypted=enc,0)
#define ble_hs_adv_parse_fields(f,d,n) ((f)->name=(d),(f)->name_len=(n),0)
#define ble_gap_security_initiate(c) 0
#define ble_store_util_bonded_peers(p,n,s) ((p)[0]=paired,*(n)=bonds,0)
#define ble_gap_conn_active() 0
#define ble_gap_unpair(p) (++unpairs,bonds=0,0)
#define ble_gap_connect(o,d,t,p,c,a) (++attempts,0)
#define ble_gap_disc_active() scanning
#define ble_gap_disc(o,t,p,c,a) ((void)(p),scanning=true,0)
#define ble_hs_util_ensure_addr(x) 0
#define ble_hs_id_infer_auto(x,y) 0
#define nimble_port_run() ((void)0)
#define nimble_port_freertos_deinit() ((void)0)
#define nimble_port_init() 0
#define ble_svc_gap_init() ((void)0)
#define ble_svc_gatt_init() ((void)0)
#define ble_svc_gap_device_name_set(s) 0
void ble_store_config_init(void) {}
#define ble_npl_event_init(p,c,a) ((void)(c),(void)(p))
#define nimble_port_freertos_init(t) ((void)(t))
#define vTaskDelay(n) ((void)(n))
#define d1_control_pad_dark() false
#define d1_control_pad_release() ((void)0)
#define vTaskDelete(p) ((void)0)
#define ble_npl_eventq_put(q,e) ((void)(e))
#define xTaskCreatePinnedToCore(t,n,s,a,r,h,c) ((void)(t),pdPASS)

#define BLE_ATT_ERR_ATTR_NOT_FOUND 10
#define BLE_HS_ATT_ERR(x) (0x100+(x))
