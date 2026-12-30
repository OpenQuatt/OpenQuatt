from pathlib import Path
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process


BLE = Path(__file__).resolve().parents[2] / "components/openquatt_ble"

# The transport records operations and hands callbacks back to the test. The
# production state machine runs unchanged, including its locks and timeouts.
NIMBLE = r"""
#include <cassert>
#include <cstring>
#include <mutex>
#include <cstdint>
#include <array>
uint32_t clock_ms;
uint32_t millis() { return clock_ms; }
struct ble_uuid128_t { int u; };
#define BLE_UUID128_INIT(...) {0}
constexpr uint16_t BLE_HS_CONN_HANDLE_NONE=0xffff, BLE_HS_EDONE=14, BLE_HS_ENOTCONN=7;
constexpr int BLE_GAP_EVENT_CONNECT=1, BLE_GAP_EVENT_DISCONNECT=2, BLE_HS_ETIMEOUT_HCI=9;
constexpr int BLE_GATT_CHR_PROP_READ=2, BLE_ADDR_PUBLIC=0, BLE_ERR_REM_USER_CONN_TERM=19;
struct ble_addr_t { uint8_t type, val[6]; };
struct ble_gap_event {
  int type;
  struct { int status; uint16_t conn_handle; } connect;
  struct {struct {uint16_t conn_handle;} conn;} disconnect;
};
struct ble_gatt_error {int status;};
struct ble_gatt_svc {uint16_t start_handle, end_handle;};
struct ble_gatt_chr {int properties; uint16_t val_handle;};
struct os_mbuf {size_t size; uint8_t data[5];};
struct ble_gatt_attr {uint16_t handle; os_mbuf* om;};
size_t OS_MBUF_PKTLEN(os_mbuf* m){return m->size;}
int os_mbuf_copydata(os_mbuf* m,int,size_t n,void* out){std::memcpy(out,m->data,n);return 0;}
int (*event_cb)(ble_gap_event*,void*);
int (*svc_cb)(uint16_t,const ble_gatt_error*,const ble_gatt_svc*,void*);
int (*chr_cb)(uint16_t,const ble_gatt_error*,const ble_gatt_chr*,void*);
int (*read_cb)(uint16_t,const ble_gatt_error*,ble_gatt_attr*,void*);
void* current_token;
int opens=0, services=0, reads=0, closes=0, cancels=0, resets=0, immediate=0;
int ble_hs_id_infer_auto(int,uint8_t*){return 0;}
void (*before_dispatch)()=nullptr;
int ble_gap_connect(int,ble_addr_t* peer,int timeout,void*,decltype(event_cb) cb,void* token){
  assert(timeout==12000 && peer->type==BLE_ADDR_PUBLIC && peer->val[0]==6 && peer->val[5]==1);
  if(before_dispatch) before_dispatch();
  event_cb=cb;current_token=token;++opens;return immediate;
}
int ble_gattc_disc_svc_by_uuid(uint16_t conn,const int*,decltype(svc_cb) cb,void* token){
  assert(conn==1 && token==current_token);svc_cb=cb;++services;return 0;
}
int ble_gattc_disc_chrs_by_uuid(uint16_t,uint16_t start,uint16_t end,const int*,decltype(chr_cb) cb,void* token){
  assert(start==10 && end==20 && token==current_token);chr_cb=cb;return 0;
}
int ble_gattc_read(uint16_t conn,uint16_t value,decltype(read_cb) cb,void* token){
  assert(conn==1 && value==15 && token==current_token);read_cb=cb;++reads;return 0;
}
int ble_gap_terminate(uint16_t conn,int){assert(conn==1);++closes;return 0;}
int ble_gap_conn_cancel(){++cancels;return 0;}
void ble_hs_sched_reset(int){++resets;}
"""

CHECKS = r"""
using namespace esphome::openquatt_ble;
int main() {
  constexpr uint64_t mac=0x010203040506ULL;
  XiaomiResult result{};
  auto start=[](uint16_t handle){return XiaomiClient::begin(mac,-52,handle,clock_ms);};
  auto advance=[&](){return XiaomiClient::poll(clock_ms,result);};
  ble_gap_event connected{BLE_GAP_EVENT_CONNECT,{0,1},{}};
  ble_gap_event gone{BLE_GAP_EVENT_DISCONNECT,{},{{1}}};
  ble_gatt_svc svc{10,20};
  ble_gatt_chr ch{BLE_GATT_CHR_PROP_READ,15};
  ble_gatt_error ok{0},done{BLE_HS_EDONE};
  os_mbuf m{5,{1,8,52,95,11}};
  ble_gatt_attr attr{15,&m};

  assert(start(0) && !start(0) && opens==1);
  auto first=current_token;
  event_cb(&connected,first);
  assert(!advance() && services==1);
  svc_cb(1,&ok,&svc,first);svc_cb(1,&done,nullptr,first);
  assert(!advance());
  chr_cb(1,&ok,&ch,first);chr_cb(1,&done,nullptr,first);
  assert(!advance() && reads==1);
  clock_ms=113;
  read_cb(1,&ok,&attr,first);
  assert(!advance() && closes==1);
  event_cb(&gone,first);
  assert(advance() && result.valid && result.received_at==113 && result.payload[2]==52);
  assert(result.mac==mac && result.rssi==-52 && result.handle==15 && !XiaomiClient::busy());

  // A reused connection number must not accept the previous attempt's callbacks.
  assert(start(15));
  event_cb(&connected,current_token);
  assert(!advance() && reads==2 && services==1);
  read_cb(1,&ok,&attr,first);
  event_cb(&gone,first);
  assert(!advance() && closes==1);
  m.size=3;
  read_cb(1,&ok,&attr,current_token);
  assert(!advance() && closes==2);
  event_cb(&gone,current_token);
  assert(advance() && !result.valid);

  // The host can complete a connect while the owner is cancelling it.
  assert(start(15));
  XiaomiClient::cancel();
  assert(!advance() && cancels==1);
  event_cb(&connected,current_token);
  assert(!advance() && closes==3 && reads==2);
  event_cb(&gone,current_token);
  assert(advance() && !result.valid && !XiaomiClient::busy());

  // A missing connect and missing cancel callbacks must not block scans forever.
  clock_ms=UINT32_MAX-5;
  assert(start(0));
  clock_ms+=12500;
  assert(!advance() && cancels==2);
  clock_ms+=5000;
  assert(!advance() && cancels==3);
  clock_ms+=5000;
  assert(!advance() && resets==1);
  XiaomiClient::reset();
  event_cb(&gone,current_token);
  assert(!XiaomiClient::busy());
  before_dispatch=XiaomiClient::reset;
  assert(!start(0) && resets==2 && !XiaomiClient::busy());
  event_cb(&connected,current_token);
  assert(!XiaomiClient::busy() && reads==2);
  before_dispatch=nullptr;
  immediate=1;
  assert(start(0) && advance() && !result.valid);
}
"""


class XiaomiRuntimeTest(unittest.TestCase):
    def test_connections_and_late_callbacks(self):
        cpp = (BLE / "xiaomi_client.cpp").read_text()
        source = NIMBLE + '#include "xiaomi_client.h"\n' + cpp[cpp.index("namespace esphome::"):] + CHECKS
        with tempfile.TemporaryDirectory(prefix="oq-xiaomi-") as directory:
            binary = Path(directory) / "fixture"
            cmd = compiler_command("-I", str(BLE), "-x", "c++", "-", "-o", str(binary))
            compile_result = run_process(cmd, input=source, text=True, capture_output=True,
                                         timeout=COMPILE_TIMEOUT_SECONDS)
            self.assertEqual(compile_result.returncode, 0, compile_result.stderr)
            result = run_process([str(binary)], text=True, capture_output=True, timeout=RUN_TIMEOUT_SECONDS)
            self.assertEqual(result.returncode, 0, result.stderr)
