from pathlib import Path
import json
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process

ROOT = Path(__file__).resolve().parents[2]
MQTT_CPP = (ROOT / "components/openquatt_mqtt_config/OpenQuattMqttConfig.cpp").read_text()
MQTT_H = (ROOT / "components/openquatt_mqtt_config/OpenQuattMqttConfig.h").read_text()
ENERGY_CPP = (ROOT / "components/openquatt_energy_history/OpenQuattEnergyHistory.cpp").read_text()
ENERGY_H = (ROOT / "components/openquatt_energy_history/OpenQuattEnergyHistory.h").read_text()
ARCHIVE_CPP = (ROOT / "components/openquatt_measurement_archive/OpenQuattMeasurementArchiveEndpoint.cpp").read_text()
HTTP_STATUS_HEADER = (ROOT / "components/openquatt_common/OpenQuattHttpStatus.h").read_text()
# Execute the real helper with the IDF adapters below; only its includes are supplied by the fixture.
HTTP_STATUS_HELPER = HTTP_STATUS_HEADER[HTTP_STATUS_HEADER.index("namespace esphome::openquatt_common {"):]


def section(text, start, end):
    begin = text.index(start)
    return text[begin:text.index(end, begin)]


HTTP_STUBS = r"""
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <charconv>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
using StringRef = std::string_view;
using esp_err_t = int;
[[maybe_unused]] constexpr int HTTP_GET=1, HTTP_POST=2, ESP_OK=0;
[[maybe_unused]] constexpr int HTTPD_RESP_USE_STRLEN=-1;
constexpr esp_err_t ESP_ERR_INVALID_ARG=0x102;
[[maybe_unused]] constexpr const char* HTTPD_200="200 OK";
struct httpd_req_t {
  void* handle=this; std::string body,status="200 OK",type;
  const char* uri=nullptr; size_t content_len=0;
  std::map<std::string,std::string> headers;
  int chunks=0; bool ended=false,closed=false,fail_send=false;
};
esp_err_t httpd_resp_set_status(httpd_req_t* r,const char* s){r->status=s;return ESP_OK;}
esp_err_t httpd_resp_set_type(httpd_req_t* r,const char* s){r->type=s;return ESP_OK;}
esp_err_t httpd_resp_set_hdr(httpd_req_t* r,const char* k,const char* v){r->headers[k]=v;return ESP_OK;}
esp_err_t httpd_resp_send(httpd_req_t* r,const char* p,long n){
 r->body=p?std::string(p,n<0?std::strlen(p):static_cast<size_t>(n)):std::string();r->ended=true;return ESP_OK;
}
int httpd_resp_send_chunk(httpd_req_t* r,const char* p,long n){
 if(r->fail_send)return -1;
 if(p){r->body.append(p,n);++r->chunks;}else r->ended=true;return ESP_OK;
}
constexpr int SHUT_RDWR=2;
httpd_req_t* closing_request=nullptr;
int httpd_req_to_sockfd(httpd_req_t* r){closing_request=r;return 7;}
int shutdown(int fd,int how){assert(fd==7&&how==SHUT_RDWR);closing_request->closed=true;return ESP_OK;}
struct AsyncResponseStream {
 std::string body;
 void printf(const char* f,...){
  va_list a;va_start(a,f);int n=std::vsnprintf(nullptr,0,f,a);va_end(a);assert(n>=0);
  std::vector<char> b(n+1);va_start(a,f);std::vsnprintf(b.data(),b.size(),f,a);va_end(a);body.append(b.data(),n);
 }
};
// Reproduce the actual upstream mapping so numeric 403/503 cannot create a false PASS.
const char* upstream_wire_status(int code){
 switch(code){
  case 200:return "200 OK";case 204:return "204 No Content";case 400:return "400 Bad Request";
  case 401:return "401 Unauthorized";case 404:return "404 Not Found";case 409:return "409 Conflict";
  case 422:return "422 Unprocessable Entity";default:return "500 Internal Server Error";
 }
}
struct AsyncWebServerRequest {
 static constexpr size_t URL_BUF_SIZE=513;
 std::string path;int verb=HTTP_GET,status=0;httpd_req_t raw;
 std::map<std::string,std::string> args,headers{{"Host","lab"}};
 explicit AsyncWebServerRequest(std::string p,int v=HTTP_GET):path(std::move(p)),verb(v){raw.uri=path.c_str();}
 StringRef url_to(char* p){assert(path.size()<URL_BUF_SIZE);std::strcpy(p,path.c_str());return p;}
 int method()const{return verb;}
 bool hasArg(const char* k)const{return args.count(k)!=0;}
 std::string arg(const char* k){auto i=args.find(k);return i==args.end()?std::string():i->second;}
 std::optional<std::string> get_header(const char* k){auto i=headers.find(k);if(i==headers.end())return {};return i->second;}
 AsyncResponseStream* beginResponseStream(const char*){return new AsyncResponseStream;}
 void send(AsyncResponseStream* p){status=200;raw.status="200 OK";raw.body=p->body;raw.ended=true;delete p;}
 void send(int code,const char* =nullptr,const char* body=""){status=code;raw.status=upstream_wire_status(code);raw.body=body;raw.ended=true;}
 void requestAuthentication(){send(401);}
 operator httpd_req_t*(){return &raw;}
};
struct AsyncWebHandler {
 virtual ~AsyncWebHandler()=default;
 virtual bool canHandle(AsyncWebServerRequest*)const=0;
 virtual void handleBody(AsyncWebServerRequest*,uint8_t*,size_t,size_t,size_t){}
 virtual void handleRequest(AsyncWebServerRequest*)=0;
 };
""" + HTTP_STATUS_HELPER + r"""
namespace openquatt_common = esphome::openquatt_common;
"""


class HttpHandlerStackRuntimeTest(unittest.TestCase):
    def compile_run(self, source):
        with tempfile.TemporaryDirectory(prefix="oq-http-stack-") as directory:
            binary = Path(directory) / "fixture"
            command = compiler_command("-I", str(ROOT / "components/openquatt_energy_history"),
                                       "-x", "c++", "-", "-o", str(binary))
            compiled = run_process(command, input=source, capture_output=True, text=True,
                                   timeout=COMPILE_TIMEOUT_SECONDS)
            self.assertEqual(compiled.returncode, 0, compiled.stderr[-8000:])
            return run_process([str(binary)], check=True, capture_output=True, text=True,
                               timeout=RUN_TIMEOUT_SECONDS).stdout

    def test_roaming_reserves_radio_for_scan_only_below_minus_75_dbm(self):
        wifi = ROOT / "components/wifi"
        header = (wifi / "wifi_component.h").read_text()
        cpp = (wifi / "wifi_component.cpp").read_text()
        source = r"""
#include <atomic>
#include <cassert>
#include <cstdint>
#define USE_ESP32
#define ESP_LOGD(...)
""" + section(header, "static constexpr int8_t WIFI_RSSI_DISCONNECTED", "\n") + r"""
struct WiFiAP { bool get_hidden() const { return false; } };
struct WiFiComponent {
  enum class RoamingState { IDLE, SCANNING };
  RoamingState roaming_state_{RoamingState::IDLE};
  uint32_t roaming_last_check_{}, roaming_attempts_{}, action_started_{};
  int8_t signal{};
  WiFiAP ap;
  const WiFiAP* get_selected_sta_() { return &ap; }
  int8_t wifi_rssi() { return signal; }
  bool passive_scan_{}, start_ok{true};
  bool wifi_scan_start_(bool) { return start_ok; }
  void check_roaming_(uint32_t now);
""" + section(header, "  static constexpr int8_t ROAMING_GOOD_RSSI", "  // Grace period") + section(
            header, "  enum class RoamingRadioWork", "  void abort_roaming_scan_"
        ) + section(header, "  bool try_begin_web_asset_send()", "#endif") + "};\n"
        source += section(cpp, "void WiFiComponent::end_roaming_scan_()", "void WiFiComponent::abort_roaming_scan_()")
        source += section(cpp, "void WiFiComponent::check_roaming_(", "void WiFiComponent::process_roaming_scan_()")
        source += r"""
int main() {
  for (int rssi = -127; rssi <= 0; ++rssi) {
    WiFiComponent wifi;
    wifi.signal = rssi;
    wifi.check_roaming_(123);
    assert(wifi.roaming_last_check_ == 123 && wifi.roaming_attempts_ == 1);
    const bool scanned = wifi.roaming_state_ == WiFiComponent::RoamingState::SCANNING;
    assert(scanned == (rssi != WIFI_RSSI_DISCONNECTED && rssi < -75));
    assert(wifi.try_begin_web_asset_send() == !scanned);
  }
  WiFiComponent wifi;
  wifi.signal = -76;
  assert(wifi.try_begin_web_asset_send());
  wifi.check_roaming_(123);
  assert(wifi.is_web_asset_sending() && wifi.roaming_attempts_ == 0);
  wifi.end_web_asset_send();
  wifi.start_ok = false;
  wifi.check_roaming_(124);
  assert(wifi.roaming_state_ == WiFiComponent::RoamingState::IDLE && wifi.try_begin_web_asset_send());
}
"""
        self.compile_run(source)

    def test_ble_storage_recovery_keeps_cooling_guard_across_reboots(self):
        base = ROOT / "components/openquatt_ble"

        def implementation(name):
            text = (base / name).read_text()
            return text[text.index("namespace esphome::"):]

        source = HTTP_STUBS + r"""
using nvs_handle_t = int;
constexpr int NVS_READONLY=1, NVS_READWRITE=2, ESP_ERR_NVS_NOT_FOUND=3;
constexpr int MALLOC_CAP_INTERNAL=1, MALLOC_CAP_DMA=2;
void log_stub(const char*,const char*,...){}
const char* esp_err_to_name(int){return "error";}
#define ESP_LOGI log_stub
#define ESP_LOGW log_stub
#define ESP_LOGE log_stub
uint32_t now=0, epoch=0;
uint32_t millis(){return now;}
void vTaskDelay(int){}
size_t dma_block=32768;
size_t heap_caps_get_largest_free_block(int){return dma_block;}
bool no_memory=false, recovery=false, may_write=false, authenticated=true;
int starts=0, writes=0, reject_write=0, lost_ack=0, enter_recovery=0, marker=-1;
std::vector<uint8_t> disk;
int nvs_open(const char*,int mode,nvs_handle_t*){
  return mode==NVS_READONLY && marker<0 && disk.empty() ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}
void nvs_close(int){}
int nvs_get_u8(int,const char*,uint8_t* v){
  if(marker<0)return ESP_ERR_NVS_NOT_FOUND;
  *v=marker;
  return ESP_OK;
}
bool recover_on_finalize=false;
int nvs_set_u8(int,const char*,uint8_t v){
  marker=v;
  if(recover_on_finalize && v==0){++epoch;recover_on_finalize=false;}
  return ESP_OK;
}
int nvs_get_blob(int,const char*,void* target,size_t* n){
  if(disk.empty())return ESP_ERR_NVS_NOT_FOUND;
  assert(disk.size()<=*n);
  *n=disk.size();
  std::memcpy(target,disk.data(),*n);
  return ESP_OK;
}
int nvs_set_blob(int,const char*,const void* input,size_t n){
  if(++writes==reject_write)return -1;
  const auto* bytes=static_cast<const uint8_t*>(input);
  disk.assign(bytes,bytes+n);
  if(writes==enter_recovery)++epoch;
  return ESP_OK;
}
int nvs_commit(int){
  if(lost_ack && writes==lost_ack){lost_ack=0;return -1;}
  return ESP_OK;
}
namespace esphome {
struct Component{
 virtual void setup(){} virtual void loop(){} virtual void on_safe_shutdown(){}
 virtual float get_setup_priority() const{return 0;}
};
namespace setup_priority {constexpr float WIFI=1;}
namespace openquatt_common {
template<class T,size_t N> struct PsramObjectArray{
  T entries[N]{}; bool allocated=false;
  bool allocate(){allocated=!no_memory;return allocated;}
  explicit operator bool() const{return allocated;}
  T* data(){return allocated?entries:nullptr;}
  const T* data() const{return allocated?entries:nullptr;}
  T& operator[](size_t i){assert(allocated);return entries[i];}
};
}
namespace web_server_base {
struct Base {
  std::unique_ptr<AsyncWebHandler> handler;
  void add_handler(AsyncWebHandler* h){handler.reset(h);}
  bool is_recovery_active() const{return recovery;}
  uint32_t recovery_epoch() const{return epoch;}
} web;
auto* global_web_server_base=&web;
}
namespace openquatt_web_auth {
class OpenQuattWebAuth {
 public:
  bool request_is_authenticated(AsyncWebServerRequest*){return authenticated;}
  bool request_allows_write(AsyncWebServerRequest*){return may_write;}
  const char* get_csrf_token(){return "test";}
};
}
}
constexpr uint8_t BLE_ADDR_PUBLIC=0, BLE_HCI_ADV_RPT_EVTYPE_ADV_IND=0, BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP=4;
struct ble_gap_event {
 int type;
 struct {struct {uint8_t val[6]; uint8_t type{};} addr; int8_t rssi; uint8_t length_data; const uint8_t* data; uint8_t event_type{};} disc;
};
struct ble_gap_disc_params {int itvl,window,passive,filter_duplicates;};
struct {void (*sync_cb)();void (*reset_cb)(int);} ble_hs_cfg;
constexpr int BLE_HS_FOREVER=-1, BLE_HS_EALREADY=1, BLE_GAP_EVENT_DISC=2, BLE_GAP_EVENT_DISC_COMPLETE=3;
int cancels=0,stops=0,scans=0,scan_error=0,cancel_error=0;
int (*gap_event)(ble_gap_event*,void*);
void* current_scan;
bool reset_before_success=false, scan_passive=true;
int nimble_port_init(){++starts;return ESP_OK;}
int nimble_port_stop(){++stops;return ESP_OK;}
int nimble_port_deinit(){return ESP_OK;}
void nimble_port_run(){}
void vTaskSuspend(void*){}
int esp_nimble_enable(void*){ble_hs_cfg.sync_cb();return ESP_OK;}
void esp_nimble_disable(){}
int ble_hs_id_infer_auto(int,uint8_t* kind){*kind=0;return 0;}
int ble_gap_disc_cancel(){++cancels;return cancel_error;}
int ble_gap_disc(uint8_t,int duration,ble_gap_disc_params* params,int (*cb)(ble_gap_event*,void*),void* arg){
  if(reset_before_success){ble_hs_cfg.reset_cb(2);ble_hs_cfg.sync_cb();reset_before_success=false;}
 assert(duration==(params->passive ? BLE_HS_FOREVER : 15000));
 scan_passive=params->passive;
 ++scans;gap_event=cb;current_scan=arg;return scan_error;
}
"""
        source += f'#include "{base / "ble_registry.cpp"}"\n'
        source += implementation("xiaomi_client.h") + r"""
namespace esphome::openquatt_ble {
XiaomiResult pending_read{};
bool finished=false;
uint16_t last_handle{};
bool XiaomiClient::busy(){return pending_read.mac!=0;}
void XiaomiClient::reset(){pending_read={};finished=false;}
void XiaomiClient::cancel(){reset();}
bool XiaomiClient::begin(uint64_t mac,int8_t rssi,uint16_t handle,uint32_t){
 assert(!busy());pending_read.mac=mac;pending_read.rssi=rssi;last_handle=handle;return true;
}
void complete_read(bool valid){
 assert(XiaomiClient::busy());finished=true;pending_read.valid=valid;
 pending_read.handle=15;pending_read.received_at=now;pending_read.payload={1,8,52,95,11};
}
bool XiaomiClient::poll(uint32_t,XiaomiResult& out){
 if(!finished)return false;
 out=pending_read;reset();return true;
}
}
"""
        wifi = (ROOT / "components/wifi/wifi_component.h").read_text()
        source += r"""
#ifdef USE_WIFI
#include <limits>
namespace esphome::wifi {
struct Station {
  bool scanning{};
  bool is_roaming_scan_active() const { return scanning; }
  std::atomic<uint8_t> roaming_suppression_count_{0};
""" + section(wifi, "  void request_roaming_suppression()", "\n#endif  // USE_ESP32 && USE_WIFI_RUNTIME_ROAMING_SUPPRESSION") + r"""
} station;
auto *global_wifi_component = &station;
}
#endif
"""
        source += implementation("nimble_scanner.h") + implementation("nimble_scanner.cpp")
        source += implementation("switchbot.h")
        source += implementation("openquatt_ble.h") + implementation("openquatt_ble.cpp")
        room = (ROOT / "openquatt/includes/control/oq_sensor_source_runtime.h").read_text()
        source += implementation("OpenQuattBleEndpoint.cpp") + r"""
#define USE_OPENQUATT_BLE
#define id(value) value
namespace oq_sources {enum class LearningSourceRoute {BLE_ROOM};}
using std::isfinite;
struct RoomCheck {
 struct {bool has_state() const{return true;} std::string_view current_option() const{return "BLE";}} room_temp_source;
 struct {bool has_state() const{return true;} float state=20.49f;} room_temp_selected;
 struct {oq_sources::LearningSourceRoute route{};struct{uint32_t endpoint_generation{};} configuration;} resolved_room_;
""" + section(room, "  float room_control_temperature() const {", "\n#ifdef USE_OPENQUATT_BLE\n  oq_input_source::BleRoomDemand") + r"""
};
#undef id
using namespace esphome::openquatt_ble;
int main(){
  BleSnapshot out{};
  no_memory=true;
  OpenQuattBle fresh;
  fresh.setup();
  assert(!dew_point(now).required && !fresh.snapshot(out));
  BleConfig config{};
  config.count=1;
  config.paired[0]={1,"Office",Protocol::BTHOME,false};
  assert(save(config));
  OpenQuattBle room_only;
  room_only.setup();
  assert(!dew_point(now).required);
  marker=DEW;
  OpenQuattBle inconsistent;
  inconsistent.setup();
  assert(dew_point(now).required);
  marker=-1;
  config.paired[0].use_dew_point=true;
  assert(save(config));
  OpenQuattBle guarded;
  guarded.setup();
  assert(dew_point(now).required);

  no_memory=false;
  OpenQuattBle first;
  first.setup();
  assert(first.snapshot(out) && out.dew_required && !out.storage_unknown);
  assert(first.submit_reset(0)==Submit::UNAVAILABLE);
  lost_ack=writes+1;
  assert(first.submit_config({},0)==Submit::ACCEPTED);
  first.loop();
  assert(first.snapshot(out) && out.storage_error && !out.storage_unknown && out.dew_required);
  // Candidate written, ACK lost, rollback fails before writing the previous blob.
  lost_ack=writes+1;
  reject_write=writes+2;
  assert(first.submit_config({},0)==Submit::ACCEPTED);
  assert(first.snapshot(out) && out.pending && out.storage_error);
  first.loop();
  assert(first.snapshot(out) && out.storage_unknown && out.dew_required && disk[2]==0);
  OpenQuattBle reboot;
  esphome::openquatt_web_auth::OpenQuattWebAuth auth;
  reboot.set_web_auth(&auth);
  reboot.setup();
  assert(reboot.snapshot(out) && out.storage_unknown && out.dew_required);
  assert(reboot.submit_config({},0)==Submit::UNAVAILABLE);
  assert(reboot.submit_scan(true,0)==Submit::UNAVAILABLE);
  auto reset=[](const char* revision){
    AsyncWebServerRequest post("/openquatt/ble/save",HTTP_POST);
    post.args={{"action","reset"},{"revision",revision}};
    post.raw.content_len=32;
    auto& handler=esphome::web_server_base::web.handler;
    assert(handler->canHandle(&post));
    handler->handleRequest(&post);
    return post.raw.status;
  };
  authenticated=false;
  assert(reset("0")=="401 Unauthorized");
  authenticated=true;
  assert(reset("0")=="403 Forbidden");
  may_write=true;
  assert(reset("1")=="409 Conflict");
  recovery=true;
  assert(reset("0")=="403 Forbidden");
  recovery=false;
  assert(reset("0")=="202 Accepted" && reset("0")=="409 Conflict");
  ++epoch;
  reboot.loop();
  assert(reboot.snapshot(out) && out.storage_unknown && out.dew_required);
  enter_recovery=writes+1;
  assert(reset("0")=="202 Accepted");
  reboot.loop();
  assert(reboot.snapshot(out) && out.storage_unknown && out.dew_required);
  OpenQuattBle interrupted;
  interrupted.setup();
  assert(interrupted.snapshot(out) && out.storage_unknown && out.dew_required);
  recover_on_finalize=true;
  assert(interrupted.submit_reset(0)==Submit::ACCEPTED);
  interrupted.loop();
  assert(interrupted.snapshot(out) && out.storage_unknown && out.dew_required);
  OpenQuattBle retry;
  retry.setup();
  assert(retry.snapshot(out) && out.storage_unknown && out.dew_required);
  assert(retry.submit_reset(0)==Submit::ACCEPTED);
  retry.loop();
  assert(retry.snapshot(out) && !out.storage_unknown && !out.storage_error && !out.dew_required);
  OpenQuattBle restored;
  restored.set_web_auth(&auth);
  restored.setup();
  assert(restored.snapshot(out) && out.config.revision==1 && !out.config.count && !out.config.enabled);
  assert(!out.storage_unknown && !out.dew_required && restored.submit_reset(1)==Submit::UNAVAILABLE);
  assert(marker==0);
  auto enable=[&](bool on){
    out.config.enabled=on;
    assert(restored.submit_config(out.config,out.config.revision)==Submit::ACCEPTED);
    restored.loop();
    assert(restored.snapshot(out) && !out.storage_error);
  };
  enable(true);
  restored.loop();
  assert(starts==1 && scans==1 && scan_passive);
  assert(restored.submit_scan(true,out.config.revision)==Submit::ACCEPTED);
  restored.loop();
  uint8_t sample[]={7,0x16,0xd2,0xfc,0x40,0x02,0x01,0x08};
  ble_gap_event reading{BLE_GAP_EVENT_DISC,{{{1,2,3,4,5,6}},-67,sizeof(sample),sample}};
  gap_event(&reading,current_scan);
  restored.loop();
  assert(!scan_passive && scans==2 && cancels==1);
  out.config.count=1;
  out.config.paired[0]={0x060504030201ULL,"Office",Protocol::BTHOME,false};
  out.config.room_mac=out.config.paired[0].mac;
  enable(true);
  // A v1 reading must not update a v2 pairing, even at the same address.
  uint8_t legacy[]={11,0x16,0x1c,0x18,0x23,2,0xc4,9,3,3,0x88,0x13};
  ble_gap_event v1{BLE_GAP_EVENT_DISC,{{{1,2,3,4,5,6}},-67,sizeof(legacy),legacy}};
  gap_event(&v1,current_scan);
  v1.disc.addr.val[0]=2;
  gap_event(&v1,current_scan);
  restored.loop();
  assert(restored.snapshot(out) && out.paired[0].temperature==20.49f && out.discovered_count==1);
  auto& handler=esphome::web_server_base::web.handler;
  AsyncWebServerRequest status("/openquatt/ble/status");
  handler->handleRequest(&status);
  assert(status.raw.body.find(R"("protocol":"bthome_v1")")!=std::string::npos);
  assert(status.raw.body.find(R"("protocol":"bthome_v2")")!=std::string::npos);
  auto pair_sensor=[&](const char* protocol){
    AsyncWebServerRequest post("/openquatt/ble/save",HTTP_POST);
    post.args={{"action","upsert"},{"revision",std::to_string(out.config.revision)},{"name","Hall"},
               {"mac","06:05:04:03:02:02"},{"protocol",protocol},{"use_dew_point","0"}};
    post.raw.content_len=100;
    handler->handleRequest(&post);
    return post.raw.status;
  };
  assert(pair_sensor("bthome_v2")=="400 Bad Request");
  lost_ack=writes+1;
  assert(pair_sensor("bthome_v1")=="202 Accepted");
  restored.loop();
  assert(restored.snapshot(out) && out.storage_error && out.config.count==1);
  BleConfig saved{};
  bool requires_dew=false;
  assert(load(saved,requires_dew) && saved.count==1 && saved.paired[0].protocol==Protocol::BTHOME);
  assert(pair_sensor("bthome_v1")=="202 Accepted");
  restored.loop();
  assert(restored.snapshot(out) && !out.storage_error && out.config.count==2 && !out.discovered_count);
  assert(out.paired[1].temperature==25 && out.paired[1].humidity==50 && isfinite(out.paired[1].dew_point));
  assert(load(saved,requires_dew) && saved.count==2 && saved.paired[1].protocol==Protocol::BTHOME_V1);
  assert(saved.room_mac==saved.paired[0].mac && saved.paired[0].protocol==Protocol::BTHOME);
  RoomCheck control;
  control.resolved_room_.configuration.endpoint_generation=room_generation();
  assert(control.room_control_temperature()==20.49f);
  now+=FRESH_MS+1;
  assert(isfinite(control.room_temp_selected.state) && std::isnan(control.room_control_temperature()));
  gap_event(&reading,current_scan);
  restored.loop();
  assert(std::isnan(control.room_control_temperature()));
  control.resolved_room_.configuration.endpoint_generation=room_generation();
  assert(control.room_control_temperature()==20.49f);
  assert(scan_passive && scans==3 && cancels==2);
  dma_block=31744;
  auto* old=current_scan;
  uint8_t adv[]={1,2};
  ble_gap_event packet{BLE_GAP_EVENT_DISC,{{{1,2,3,4,5,6}},-67,2,adv}};
  ble_gap_event complete{BLE_GAP_EVENT_DISC_COMPLETE,{}};
  enable(false);
  assert(stops==0 && cancels==3 && !out.ready);
  assert(std::isnan(control.room_control_temperature()));
  enable(true);
  restored.loop();
  assert(restored.snapshot(out) && out.ready && current_scan!=old);
  gap_event(&complete,old);
  restored.loop();
  assert(restored.snapshot(out) && out.ready && scans==4 && starts==1);
  enable(false);
  now+=30000;
  restored.loop();
  assert(starts==1 && scans==4);
  enable(true);
  restored.loop();
  assert(starts==1 && scans==5 && !stops);
  restored.on_safe_shutdown();
  assert(stops==1);

  NimbleScanner scanner;
  NimbleScanner::Packet next{};
  scanner.set_enabled(true);
  scanner.service(now);
  old=current_scan;
  gap_event(&packet,old);
  scanner.set_enabled(false);
  assert(!scanner.pop(next));
  scanner.set_enabled(true);
  scanner.service(now);
  gap_event(&packet,old);
  assert(!scanner.pop(next));
  gap_event(&packet,current_scan);
  assert(scanner.pop(next) && next.rssi==-67);
  scanner.set_enabled(false);
  scanner.set_enabled(true);
  reset_before_success=true;
  scanner.service(now);
  const int before_pause=cancels;
  scanner.set_enabled(false);
  assert(cancels==before_pause+1 && !scanner.ready());
  scanner.set_enabled(true);
  ble_hs_cfg.reset_cb(1);
  assert(!scanner.ready());
  ble_hs_cfg.sync_cb();
  scan_error=BLE_HS_EALREADY;
  scanner.service(now+=1000);
  assert(!scanner.ready() && !scanner.failed());
  scan_error=0;
  scanner.service(now+=1000);
  assert(scanner.ready());
  old=current_scan;
  scan_error=7;
  scanner.service(now,true);
  assert(!scanner.ready() && !scanner.failed());
  gap_event(&packet,old);
  assert(!scanner.pop(next));
  scan_error=0;
  scanner.service(now+=1000,true);
  assert(scanner.ready() && scan_passive);
  scanner.service(now+=8999,true);
  assert(scan_passive);
  scanner.service(++now,true);
  assert(scanner.ready() && !scan_passive);
  gap_event(&complete,old);
  assert(scanner.ready());
  cancel_error=7;
  const int before_failure=cancels;
  gap_event(&packet,current_scan);
  scanner.service(now,false);  // Both attempts to cancel active discovery fail.
  assert(!scanner.ready() && scanner.failed() && stops==1);
  gap_event(&packet,current_scan);
  assert(!scanner.pop(next));
  scanner.set_enabled(false);
  scanner.set_enabled(true);
  scanner.service(now+=1000);
  scanner.shutdown();
  assert(!scanner.ready() && starts==2 && cancels==before_failure+2 && stops==1);

  NimbleScanner orphan;
  orphan.set_enabled(true);
  scan_error=BLE_HS_EALREADY;
  orphan.service(now+=1000);
  assert(orphan.failed() && !orphan.ready() && stops==1);
  orphan.set_enabled(false);
  assert(cancels==before_failure+3 && stops==1);
  scan_error=cancel_error=0;
  disk.clear();
  OpenQuattBle missing;
  missing.setup();
  assert(missing.snapshot(out) && out.storage_unknown && !out.dew_required);
  assert(save({}));
  marker=DEW;
  OpenQuattBle mismatch;
  mismatch.setup();
  assert(mismatch.snapshot(out) && out.storage_unknown && out.dew_required);
  marker=-1;
  disk.clear();
  disk.push_back(0);
  OpenQuattBle corrupt;
  corrupt.setup();
  assert(corrupt.snapshot(out) && out.storage_unknown && out.dew_required);

  // Learn the model from a response, then persist it for passive reception.
  disk.clear();
  marker=-1;
  dma_block=32768;
  config={};
  config.enabled=true;
  assert(save(config));
  for (int i=7;i<=11;++i) assert(parse_protocol(protocol_name(Protocol(i)))==Protocol(i));
  OpenQuattBle bot;
  bot.setup();
  bot.loop();
  assert(bot.snapshot(out) && out.ready && scan_passive);
  assert(bot.submit_scan(true,out.config.revision)==Submit::ACCEPTED);
  bot.loop();
  bot.loop();
  assert(!scan_passive);
  auto* expired=current_scan;
  now+=15000;
  gap_event(&complete,expired);
  bot.loop();
  assert(current_scan!=expired && !scan_passive);
  uint8_t ident[]{6,0x16,0x3D,0xFD,'w',0,94};
  uint8_t sb[]{14,0xff,0x69,0x09,6,5,4,3,2,1,1,2,6,0x98,53};
  auto send=[&](OpenQuattBle& receiver,uint8_t* data,uint8_t len,bool response){
    packet.disc.event_type=response ? BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP : BLE_HCI_ADV_RPT_EVTYPE_ADV_IND;
    packet.disc.data=data;
    packet.disc.length_data=len;
    gap_event(&packet,current_scan);
    receiver.loop();
    assert(receiver.snapshot(out));
  };
  send(bot,sb,sizeof(sb),false);
  send(bot,ident,sizeof(ident),true);
  assert(!out.discovered_count);
  send(bot,sb,sizeof(sb),false);
  assert(out.discovered_count==1 && out.discovered[0].protocol==Protocol::SWITCHBOT_OUTDOOR);
  out.config.count=1;
  out.config.room_mac=out.discovered[0].mac;
  out.config.paired[0]={out.config.room_mac,"Garden",Protocol::SWITCHBOT_OUTDOOR,true};
  assert(bot.submit_config(out.config,out.config.revision)==Submit::ACCEPTED);
  bot.loop();
  bot.on_safe_shutdown();
  OpenQuattBle savedBot;
  savedBot.setup();
  savedBot.loop();
  assert(savedBot.snapshot(out) && !out.storage_unknown && !out.searching && out.config.count==1);
  assert(out.config.paired[0].protocol==Protocol::SWITCHBOT_OUTDOOR && std::isnan(room_temperature(now)));
  send(savedBot,sb,sizeof(sb),false);
  savedBot.loop();
  assert(scan_passive && room_temperature(now)==24.6f && std::isfinite(out.dew_point));
  now+=20000;
  send(savedBot,ident,sizeof(ident),true);
  assert(out.paired[0].temperature_age_ms==20000);
  savedBot.on_safe_shutdown();

  // A saved Xiaomi must remain schedulable after unsuccessful searches fill every slot.
  disk.clear();
  marker=-1;
  cancel_error=0;
  dma_block=32768;
  config={};
  config.enabled=true;
  config.count=1;
  config.room_mac=0x060504030201ULL;
  config.paired[0]={config.room_mac,"Office",Protocol::LYWSD03MMC,false};
  assert(save(config));
  OpenQuattBle xiaomi;
  xiaomi.setup();
  xiaomi.loop();
  assert(xiaomi.snapshot(out) && out.ready && out.config.count==1 && !out.storage_unknown);
  uint8_t beacon[]{8,0x16,0x95,0xfe,0,0x20,0x5b,5,1};
  auto report=[&](uint8_t last){
    packet.disc.addr.val[0]=last;
    packet.disc.data=beacon;
    packet.disc.length_data=sizeof(beacon);
    gap_event(&packet,current_scan);
    xiaomi.loop();
  };
  report(2);
  assert(!XiaomiClient::busy());  // no active search
  assert(xiaomi.submit_scan(true,0)==Submit::ACCEPTED);
  xiaomi.loop();
  packet.disc.addr.type=1;
  report(2);
  assert(!XiaomiClient::busy());  // random address
  packet.disc.addr.type=BLE_ADDR_PUBLIC;
  packet.disc.event_type=3;
  report(2);
  assert(!XiaomiClient::busy());  // non-connectable
  packet.disc.event_type=BLE_HCI_ADV_RPT_EVTYPE_ADV_IND;
#ifdef USE_WIFI
  auto& sta=esphome::wifi::station;
  const auto& held=sta.roaming_suppression_count_;
  // A deferred search must leave passive reception running.
  const int before=cancels;
  sta.scanning=true;
  report(2);
  assert(!XiaomiClient::busy() && cancels==before+1 && scan_passive && held==0 && xiaomi.snapshot(out) && out.ready);
  sta.scanning=false;
  sta.request_roaming_suppression();  // Independent owner.
#endif
  for(unsigned i=0;i<2*CAPACITY;++i){
    report(2+i);
    assert(XiaomiClient::busy());
#ifdef USE_WIFI
    xiaomi.loop();
    assert(held==2);
#endif
    complete_read(false);
    xiaomi.loop();
#ifdef USE_WIFI
    assert(held==1);
#endif
    now+=1100;
  }
#ifdef USE_WIFI
  sta.release_roaming_suppression();
#endif
  report(1);
  assert(XiaomiClient::busy());
  complete_read(true);
  xiaomi.loop();
  assert(xiaomi.snapshot(out) && out.discovered_count==0 && room_temperature(now)==20.49f);
  control.resolved_room_.configuration.endpoint_generation=room_generation();
  assert(control.room_control_temperature()==20.49f);
  assert(xiaomi.submit_scan(false,0)==Submit::ACCEPTED);
  xiaomi.loop();
  now+=120000;
#ifdef USE_WIFI
  assert(held==0);
  sta.scanning=true;
  report(1);
  assert(!XiaomiClient::busy() && held==0 && xiaomi.snapshot(out) && out.ready);
  sta.scanning=false;
#endif
  report(1);
  assert(XiaomiClient::busy() && last_handle==15);
  complete_read(false);
  xiaomi.loop();
  assert(xiaomi.snapshot(out) && out.paired[0].temperature_age_ms==120000);
  now+=4999;
  report(1);
  assert(!XiaomiClient::busy());
  ++now;
  report(1);
  assert(XiaomiClient::busy() && last_handle==0);
  // Even before the next entity publication, the regulation input must expire.
  now+=FRESH_MS-125000;
  assert(control.room_control_temperature()==20.49f);
  ++now;
  assert(std::isfinite(control.room_temp_selected.state) && std::isnan(control.room_control_temperature()));
  config.enabled=false;
  assert(xiaomi.submit_config(config,0)==Submit::ACCEPTED);
  xiaomi.loop();
  assert(!XiaomiClient::busy() && !std::isfinite(room_temperature(now)));
#ifdef USE_WIFI
  assert(held==0);
#endif
  config.enabled=true;
  assert(xiaomi.submit_config(config,1)==Submit::ACCEPTED);
  xiaomi.loop();
  xiaomi.loop();
  assert(xiaomi.submit_scan(true,2)==Submit::ACCEPTED);
  xiaomi.loop();
  now+=1001;
  report(2);
  assert(XiaomiClient::busy());
  assert(xiaomi.submit_scan(false,2)==Submit::ACCEPTED);
  xiaomi.loop();
  assert(!XiaomiClient::busy() && xiaomi.snapshot(out) && !out.searching && !out.discovered_count);
#ifdef USE_WIFI
  assert(held==0);
  now+=16000;
  xiaomi.loop();  // Resume passive scanning after the cancelled search.
  report(1);
  assert(held==1);
  ble_hs_cfg.reset_cb(2);  // No result for collect_ to consume.
  xiaomi.loop();
  assert(held==0);
  ble_hs_cfg.sync_cb();
  now+=16000;
  xiaomi.loop();
  report(1);
  assert(held==1);
#endif
  xiaomi.on_safe_shutdown();
#ifdef USE_WIFI
  assert(held==0);
#endif

  // Discover and persist a passive WS08. Neither history nor duplicate packets
  // may refresh the room or cooling input, even after reloading the configuration.
  disk.clear();
  marker=-1;
  config={};
  config.enabled=true;
  assert(save(config));
  OpenQuattBle thermo;
  thermo.set_web_auth(&auth);
  thermo.setup();
  thermo.loop();
  assert(thermo.submit_scan(true,0)==Submit::ACCEPTED);
  thermo.loop();
  uint8_t ws08[31]={2,1,6,3,2,0xf0,0xff,21,0xff,0x1b,0,0x25,0,0xcf,0x1d,0,0,
                    0xd0,0x63,0xa4,0x0c,0xdc,0,0xbf,3,0x32,0x27,0,0};
  ble_gap_event ws{BLE_GAP_EVENT_DISC,{{{0xcf,0x1d,0,0,0xd0,0x63}},-65,29,ws08}};
  gap_event(&ws,current_scan);
  thermo.loop();
  assert(thermo.snapshot(out) && out.discovered_count==1 && !XiaomiClient::busy());
  AsyncWebServerRequest add("/openquatt/ble/save",HTTP_POST);
  add.args={{"action","upsert"},{"revision","0"},{"mac","63:D0:00:00:1D:CF"},
            {"protocol","thermobeacon"},{"name","Office"},{"use_dew_point","1"}};
  add.raw.content_len=100;
  handler->handleRequest(&add);
  assert(add.raw.status=="202 Accepted");
  thermo.loop();
  assert(thermo.snapshot(out) && out.config.count==1 && out.dew_required && isfinite(out.dew_point));
  out.config.room_mac=out.config.paired[0].mac;
  assert(thermo.submit_config(out.config,1)==Submit::ACCEPTED);
  thermo.loop();
  assert(room_temperature(now)==13.75f);
  thermo.on_safe_shutdown();
  OpenQuattBle reloaded;
  reloaded.set_web_auth(&auth);
  reloaded.setup();
  reloaded.loop();
  assert(reloaded.snapshot(out) && out.config.paired[0].protocol==Protocol::THERMOBEACON);
  assert(out.dew_required && std::isnan(out.dew_point) && std::isnan(room_temperature(now)));
  gap_event(&ws,current_scan);
  reloaded.loop();
  AsyncWebServerRequest current("/openquatt/ble/status");
  handler->handleRequest(&current);
  assert(current.raw.body.find(R"("protocol":"thermobeacon")")!=std::string::npos);
  assert(current.raw.body.find(R"("battery_mv":3236)")!=std::string::npos);
  assert(room_temperature(now)==13.75f && isfinite(dew_point(now).value));
  now+=FRESH_MS;
  gap_event(&ws,current_scan);
  reloaded.loop();
  ++now;
  ws08[7]=23;
  ws.disc.length_data=31;
  ++ws08[25];
  gap_event(&ws,current_scan);
  reloaded.loop();
  assert(dew_point(now).required && std::isnan(dew_point(now).value) && std::isnan(room_temperature(now)));
  ws08[7]=21;
  ws.disc.length_data=29;
  gap_event(&ws,current_scan);
  reloaded.loop();
  assert(room_temperature(now)==13.75f && isfinite(dew_point(now).value));
  reloaded.on_safe_shutdown();

  // TP357 capture from custom-components/ble_monitor#961. Save through the web API.
  disk.clear();
  marker=-1;
  config={};
  config.enabled=true;
  assert(save(config));
  OpenQuattBle tp;
  tp.set_web_auth(&auth);
  tp.setup();
  tp.loop();
  assert(tp.submit_scan(true,0)==Submit::ACCEPTED);
  tp.loop();
  uint8_t tp357[]{13,9,'T','P','3','5','7',' ','(','2','A','0','1',')',2,1,5,7,0xff,0xc2,0x42,1,86,2,44};
  ble_gap_event tp_event{BLE_GAP_EVENT_DISC,{{{1,0x2a,0x98,0x48,0x7e,0x48}},-61,sizeof(tp357),tp357}};
  gap_event(&tp_event,current_scan);
  tp.loop();
  assert(tp.snapshot(out) && out.discovered_count==1 && out.discovered[0].protocol==Protocol::THERMOPRO);
  AsyncWebServerRequest add_tp("/openquatt/ble/save",HTTP_POST);
  add_tp.args={{"action","upsert"},{"revision","0"},{"mac","48:7E:48:98:2A:01"},
               {"protocol","thermopro"},{"name","Living room"},{"use_dew_point","1"}};
  add_tp.raw.content_len=100;
  handler->handleRequest(&add_tp);
  assert(add_tp.raw.status=="202 Accepted");
  tp.loop();
  assert(tp.snapshot(out) && out.config.count==1 && isfinite(out.dew_point));
  out.config.room_mac=out.config.paired[0].mac;
  assert(tp.submit_config(out.config,1)==Submit::ACCEPTED);
  tp.loop();
  tp.on_safe_shutdown();
  OpenQuattBle saved_tp;
  saved_tp.set_web_auth(&auth);
  saved_tp.setup();
  saved_tp.loop();
  assert(saved_tp.snapshot(out) && out.config.paired[0].protocol==Protocol::THERMOPRO);
  assert(scan_passive && out.dew_required && std::isnan(out.dew_point) && std::isnan(room_temperature(now)));
  gap_event(&tp_event,current_scan);
  saved_tp.loop();
  assert(room_temperature(now)==32.2f && isfinite(dew_point(now).value));
  AsyncWebServerRequest tp_status("/openquatt/ble/status");
  handler->handleRequest(&tp_status);
  assert(tp_status.raw.body.find(R"("protocol":"thermopro")")!=std::string::npos);
  now+=FRESH_MS;
  tp357[20]=tp357[21]=tp357[22]=0xff;
  gap_event(&tp_event,current_scan);
  saved_tp.loop();
  ++now;
  assert(dew_point(now).required && std::isnan(dew_point(now).value) && std::isnan(room_temperature(now)));
  tp357[20]=0x27; tp357[21]=1; tp357[22]=87;
  gap_event(&tp_event,current_scan);
  saved_tp.loop();
  assert(scan_passive && room_temperature(now)==29.5f && isfinite(dew_point(now).value));
  saved_tp.on_safe_shutdown();
}
"""
        self.compile_run(source)
        self.compile_run("#define USE_WIFI\n" + source)

    def test_entity_get_response_uses_exclusive_bounded_psram(self):
        cpp = (ROOT / "components/web_server/web_server.cpp").read_text()
        header = (ROOT / "components/web_server/web_server.h").read_text()
        setup = section(cpp, "void WebServer::setup() {", "this->base_->init();")
        self.assertIn("entity_json_.allocate_external(5120)", setup)
        fields = section(header, "  void send_json(", "#ifdef USE_UPDATE")
        send = section(cpp, "void WebServer::send_json(", "// Parse URL")
        self.compile_run(HTTP_STUBS + r"""
#define USE_ESP32
#define USE_PSRAM
#define ESPHOME_F(x) x
namespace esphome::openquatt_common {
template<class T> struct PsramBuffer {
  std::vector<T> bytes;
  bool allocate_external(size_t n) { bytes.resize(n); return true; }
  explicit operator bool() const { return !bytes.empty(); }
  T* data() { return bytes.data(); }
  size_t size() const { return bytes.size(); }
};
}
namespace json {
struct JsonBuilder {
  std::string payload;
  size_t calls = 0;
  size_t serialize_to(char* out, size_t capacity) {
    ++calls;
    const auto count = std::min(capacity, payload.size());
    std::memcpy(out, payload.data(), count);
    return count;
  }
};
}
struct WebServer {
""" + fields + "};\n" + send + r"""
int main() {
  WebServer server;
  AsyncWebServerRequest req("/update/Firmware%20Update");
  json::JsonBuilder json{"1234567"};
  server.send_json(&req, json);
  assert(req.raw.status == "503 Service Unavailable" && json.calls == 0);
  server.entity_json_.allocate_external(8);
  server.entity_json_busy_.test_and_set();
  server.send_json(&req, json);
  assert(req.raw.status == "503 Service Unavailable" && json.calls == 0);
  assert(server.entity_json_busy_.test_and_set());
  server.entity_json_busy_.clear();
  server.send_json(&req, json);
  assert(req.raw.status == "200 OK" && req.raw.body == "1234567");
  json.payload = "12345678";
  server.send_json(&req, json);
  assert(req.raw.status == "503 Service Unavailable" && req.raw.body.empty());
  json.payload = "{}";
  server.send_json(&req, json);
  assert(req.raw.status == "200 OK" && req.raw.body == "{}" && json.calls == 3);
}
""")

    def test_mqtt_routes_csrf_mutation_errors_and_owned_status(self):
        enums = section(MQTT_H, "  enum class NumericInputKind", "  void set_bootstrap_broker")
        snapshot = section(MQTT_H, "  struct StatusSnapshot", "  StatusSnapshot get_status_snapshot")
        validator = section(MQTT_CPP, "bool OpenQuattMqttConfig::validate_csrf_token", "OpenQuattMqttConfig::StatusSnapshot")
        escaping = section(MQTT_CPP, "std::string json_escape_", "std::string base64_encode_bytes_")
        origin = section(MQTT_CPP, "bool header_matches_host_", "const char* skip_spaces_")
        handlers = section(MQTT_CPP, "bool send_mutation_error_", "}  // namespace\n")
        source = HTTP_STUBS + "class OpenQuattMqttConfig { public:\nstatic constexpr size_t NUMERIC_INPUT_COUNT=6, BINARY_INPUT_COUNT=2;\n" + enums + snapshot + r"""
 void* config_lock_=this;std::string csrf_token_="valid";
 int depth=0,locks=0,snapshots=0,mutations=0;
 StatusSnapshot state{};MutationResult next=MutationResult::OK;
 std::string saved_broker,saved_username,saved_password,last_key;uint16_t saved_port=0;bool last_value=false,cleared=false;
 bool validate_csrf_token(const std::string&);
 void lock_config_(){assert(depth==0);++depth;++locks;}
 void unlock_config_(){assert(depth==1);--depth;}
 StatusSnapshot get_status_snapshot(){++snapshots;return state;}
 MutationResult set_runtime_config(const std::string& b,uint16_t p,const std::string& u,const std::string& pw,bool clear,bool enabled){
  ++mutations;saved_broker=b;saved_port=p;saved_username=u;saved_password=pw;cleared=clear;state.enabled=enabled;return next;
 }
 MutationResult set_input_enabled(const std::string& k,bool v){++mutations;last_key=k;last_value=v;return next;}
 MutationResult set_input_accept_retained(const std::string& k,bool v){++mutations;last_key=k;last_value=v;return next;}
};
""" + validator + escaping + origin + handlers + r"""
int main(){
 OpenQuattMqttConfig p;MqttConfigHandler h(&p);
 assert(!p.validate_csrf_token(""));assert(p.locks==0);
 p.config_lock_=nullptr;assert(!p.validate_csrf_token("valid"));assert(p.locks==0);p.config_lock_=&p;
 assert(!p.validate_csrf_token("wrong"));assert(p.validate_csrf_token("valid"));assert(p.depth==0&&p.locks==2);
 for(const char* route:{"/mqtt/save","/mqtt/input/save","/mqtt/input/retained/save"}){
  for(const char* token:{"","wrong"}){
   AsyncWebServerRequest r(route,HTTP_POST);r.args["csrf_token"]=token;
   assert(h.canHandle(&r));h.handleRequest(&r);assert(r.raw.status=="403 Forbidden"&&p.mutations==0&&p.snapshots==0);
  }
  AsyncWebServerRequest bad_origin(route,HTTP_POST);bad_origin.args["csrf_token"]="valid";
  bad_origin.headers["Origin"]="http://foreign";h.handleRequest(&bad_origin);assert(bad_origin.raw.status=="403 Forbidden"&&p.mutations==0);
  AsyncWebServerRequest no_host(route,HTTP_POST);no_host.args["csrf_token"]="valid";no_host.headers.clear();
  h.handleRequest(&no_host);assert(no_host.raw.status=="403 Forbidden"&&p.mutations==0);
  AsyncWebServerRequest bad_referer(route,HTTP_POST);bad_referer.args["csrf_token"]="valid";
  bad_referer.headers["Origin"]="http://lab";bad_referer.headers["Referer"]="http://foreign/a";
  h.handleRequest(&bad_referer);assert(bad_referer.raw.status=="403 Forbidden"&&p.mutations==0);
  AsyncWebServerRequest wrong_method(route,HTTP_GET);assert(!h.canHandle(&wrong_method));
 }
 for(const char* port:{"0","65536","abc","1883x"}){
  AsyncWebServerRequest r("/mqtt/save",HTTP_POST);r.args={{"csrf_token","valid"},{"port",port}};
  h.handleRequest(&r);assert(r.raw.status=="409 Conflict"&&p.mutations==0);
 }
 AsyncWebServerRequest save("/mqtt/save",HTTP_POST);
 save.args={{"csrf_token","valid"},{"enabled","false"},{"port","1883"},{"username","discard"},{"password","discard"}};
 save.headers["Origin"]="http://lab";save.headers["Referer"]="http://lab/settings";
 h.handleRequest(&save);assert(save.raw.status=="200 OK"&&p.mutations==1&&p.saved_port==1883&&p.cleared);
 assert(p.saved_broker.empty()&&p.saved_username.empty()&&p.saved_password.empty());
 for(const char* route:{"/mqtt/input/save","/mqtt/input/retained/save"}){
  AsyncWebServerRequest r(route,HTTP_POST);r.args={{"csrf_token","valid"},{"input","room_setpoint"},{"enabled","true"},{"accept_retained","true"}};
  h.handleRequest(&r);assert(r.raw.status=="200 OK"&&p.last_key=="room_setpoint"&&p.last_value);
 }
 int snapshots=p.snapshots;
 struct ExpectedError{OpenQuattMqttConfig::MutationResult result;const char* status;const char* body;};
 for(const auto& expected:{
  ExpectedError{OpenQuattMqttConfig::MutationResult::INVALID,"409 Conflict",R"({"ok":false,"error":"invalid_configuration"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::BUSY,"503 Service Unavailable",R"({"ok":false,"error":"configuration_busy"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::UNAVAILABLE,"503 Service Unavailable",R"({"ok":false,"error":"configuration_unavailable"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::TIMEOUT,"504 Gateway Timeout",R"({"ok":false,"error":"configuration_timeout"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::SAVE_FAILED,"500 Internal Server Error",R"({"ok":false,"error":"preference_save_failed"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::SYNC_FAILED,"500 Internal Server Error",R"({"ok":false,"error":"preference_sync_failed"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::APPLY_FAILED,"503 Service Unavailable",R"({"ok":false,"error":"runtime_apply_failed"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::RUNTIME_PENDING,"202 Accepted",R"({"ok":true,"pending":true,"status":"runtime_pending"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::RECOVERY_FAILED,"500 Internal Server Error",R"({"ok":false,"error":"storage_recovery_failed"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::RECOVERY_PENDING,"503 Service Unavailable",R"({"ok":false,"error":"storage_recovery_pending"})"},
  ExpectedError{OpenQuattMqttConfig::MutationResult::PERSISTENCE_PENDING,"503 Service Unavailable",R"({"ok":false,"error":"preference_commit_pending"})"}
 }){
  p.next=expected.result;AsyncWebServerRequest r("/mqtt/save",HTTP_POST);r.args={{"csrf_token","valid"}};
  h.handleRequest(&r);assert(r.raw.status==expected.status&&r.raw.body==expected.body&&p.snapshots==snapshots);
 }
 p.state.broker="a\"b\\c\n";p.state.username="user";p.state.csrf_token="valid";p.state.config_source="stored";
 for(size_t i=0;i<6;++i){p.state.input_topics[i]="input/"+std::to_string(i);p.state.input_enabled[i]=true;}
 p.state.dew_point_topic=p.state.input_topics[0];
 for(size_t i=0;i<2;++i)p.state.binary_input_topics[i]="binary/"+std::to_string(i);
 AsyncWebServerRequest status("/mqtt/status");assert(h.canHandle(&status));h.handleRequest(&status);assert(status.raw.status=="200 OK");
 std::cout<<status.raw.body<<'\n';
 AsyncWebServerRequest unknown("/mqtt/unknown");assert(!h.canHandle(&unknown));h.handleRequest(&unknown);assert(unknown.raw.status=="404 Not Found");
 assert(p.depth==0);
}
"""
        payload = json.loads(self.compile_run(source))
        self.assertEqual(payload["broker"], 'a"b\\c\n')
        self.assertEqual(payload["source"], "stored")
        self.assertEqual(payload["csrf_token"], "valid")
        self.assertEqual(len(payload["input_topics"]), 8)
        self.assertTrue(payload["input_enabled"]["room_setpoint"])
        self.assertEqual(payload["non_retained_stateful_timeout_s"], 1800)

    def test_energy_private_scratch_bounds_failure_retry_and_routes(self):
        writer = section(ENERGY_CPP, "class ChunkedTextWriter {", "class OpenQuattEnergyHistoryRequestHandler")
        route = section(ENERGY_CPP, "class OpenQuattEnergyHistoryRequestHandler", "void OpenQuattEnergyHistory::setup()")
        export = section(ENERGY_CPP, "void OpenQuattEnergyHistory::write_history_export(", "void OpenQuattEnergyHistory::write_tariff_forecast(")
        path_match = section(ENERGY_CPP, "static bool url_path_matches", "static bool read_query_value")
        origin = section(MQTT_CPP, "bool header_matches_host_", "const char* skip_spaces_")
        requests = section(ENERGY_H, "  enum class ContractCarrier", "  // Main-loop only.") + section(
            ENERGY_H, "  enum class ContractUseChange", "  struct CorrectionResponse"
        )
        parser = section(ENERGY_CPP, "bool OpenQuattEnergyHistory::parse_import_uint32_",
                         "std::vector<std::string> OpenQuattEnergyHistory::split_import_fields_")
        trim = section(ENERGY_CPP, "static std::string trim_copy(", "\n}") + "\n}\n"
        fixture = (ROOT / "tests/fixtures/energy_history/contention_runtime.cpp").read_text()
        clock = section(fixture, "struct Clock {", "// COMPONENT_TARIFF_DATES").replace("Clock", "CalendarClock")
        calendar = (ROOT / "components/openquatt_energy_history/ContractTariffTime.h").read_text()
        calendar = calendar[calendar.index("namespace esphome::"):]
        contract_plan = section(ENERGY_CPP, "void OpenQuattEnergyHistory::publish_contract_catalog_(",
                                "OpenQuattEnergyHistory::ContractEdit OpenQuattEnergyHistory::restore_contract_backup_(")
        wall_time = section(ENERGY_CPP, "uint64_t wall_ms_(", "\n")
        source = HTTP_STUBS + r"""
#include <ctime>
#include <functional>
#include <sys/time.h>
#include "EnergyHistoryCosts.h"
#include "ContractTariffRecord.h"
#include "EnergyHistoryCorrectionStore.h"
""" + clock + calendar + wall_time + r"""
namespace costs = esphome::openquatt_energy_history::costs;
namespace correction = esphome::openquatt_energy_history::correction;
struct HourStateLock {
 explicit HourStateLock(void*,unsigned=0) {}
 explicit operator bool() const { return true; }
};
bool fail_alloc=false;int live_buffers=0;
namespace esphome::openquatt_common {
 template<class T>class PsramBuffer{
  std::unique_ptr<T[]> data_;size_t size_=0;
  public:
  ~PsramBuffer(){if(data_)--live_buffers;}
  bool allocate_external(size_t n){assert(n==192||n==2048);if(fail_alloc)return false;data_.reset(new T[n]);size_=n;++live_buffers;return true;}
  explicit operator bool()const{return bool(data_);}
  T* data(){return data_.get();}size_t size()const{return size_;}
 };
 template<class T,size_t N>class PsramObjectArray{
  std::unique_ptr<T[]> data_;
  public:
  bool allocate(){if(fail_alloc)return false;data_.reset(new T[N]{});return true;}
  T& operator[](size_t i){return data_[i];}
 };
}
constexpr size_t HOURLY_SLOT_COUNT=1;
constexpr const char* TAG="energy";
#define ESP_LOGW(tag,...) (void)(tag)
enum class EnergyHistoryExportMode { BOTH };
uint32_t read_query_date_key(httpd_req_t*,const char*){return 0;}
EnergyHistoryExportMode read_export_mode(httpd_req_t*){return EnergyHistoryExportMode::BOTH;}
const char* export_mode_id(EnergyHistoryExportMode){return "days_and_hours";}
bool export_mode_includes_days(EnergyHistoryExportMode){return true;}
bool export_mode_includes_hours(EnergyHistoryExportMode){return true;}
struct Clock {Clock now(){return {};}std::string strftime(const char*){return {};}};
struct EnergyHistoryValues {
 uint32_t electrical_input_wh=0, boiler_heat_output_wh=0;
 EnergyHistoryValues()=default;
 EnergyHistoryValues(int v):electrical_input_wh(v){}
};
struct EnergyHistoryRecord {uint32_t sequence,date_key;EnergyHistoryValues values;};
struct HourDay {costs::HourCostExtension costs{}; uint32_t crc32{}; uint32_t sequence=0,date_key=20261129,hour_mask=1;int hours[24]={1};};
struct LiveHour {costs::HourBooking booking{}; bool valid=false;int values=0;uint32_t sequence=0,date_key=0;uint8_t hour=0;};
class OpenQuattEnergyHistory {
 public:
""" + requests + r"""
 bool ready=true,has_current_day_=false,fail_day=false,fail_hour=false;
 int histories=0,imports=0,tariffs=0;
 int contract_edits=0,correction_commands=0;
 const char* contract_timezone_=nullptr;
 std::string csrf_token_="valid";
 std::atomic<uint32_t> contract_edit_status_{};
 static constexpr uint32_t UNKNOWN_WH=UINT32_MAX;
 static bool parse_import_uint32_(const std::string&,uint32_t*);
 uint32_t enqueue_contract_edit_(const ContractRequest&){return ++contract_edits;}
 uint32_t enqueue_contract_operation_(std::function<ContractEdit()> operation){
  pending_restore=std::move(operation);return ++contract_edits;
 }
 std::function<ContractEdit()> pending_restore;
 struct TariffBackup { costs::ContractTariffCatalog catalog; correction::RuleRecord corrections; };
 ContractEdit restore_contract_backup_(costs::ContractTariffCatalog& backup,uint32_t revision){
  return backup.version==4&&revision==7?ContractEdit::SAVED:ContractEdit::INVALID;
 }
 ContractEdit restore_correction_backup_(const correction::RuleRecord&,uint32_t){return ContractEdit::INVALID;}
 ContractEdit reset_unavailable_contracts_(){return contract_storage_unconfirmed_?ContractEdit::SAVED:ContractEdit::STALE;}
 uint32_t enqueue_history_correction_(const CorrectionRequest&){return ++correction_commands;}
 mutable std::mutex contract_catalog_mutex_;
 std::atomic<uint32_t> contract_calendar_epoch_{0};
 std::atomic<bool> contract_storage_unconfirmed_{false},follow_pending_{false};
 void publish_contract_catalog_(const costs::ContractTariffCatalog&);
 bool copy_contract_catalog_(costs::ContractTariffCatalog&) const;
 void write_contract_plan_(httpd_req_t*);
 void write_tariff_backup_(httpd_req_t*);
 void write_correction_response_(httpd_req_t*,uint32_t){}
 void write_correction_list_(httpd_req_t*){}
 void* hour_state_mutex_=nullptr;
 EnergyHistoryValues current_values_{};
 costs::DayCosts current_costs_{};
 bool current_costs_tracked_=false;
 static uint32_t delta_wh_(uint32_t now,uint32_t before){return now>=before?now-before:0;}
 bool read_cost_record_(const EnergyHistoryRecord&,costs::CostRecord*){return false;}
 bool find_day_costs_(uint32_t,EnergyHistoryRecord*,costs::CostRecord*){return false;}
 uint32_t active_date_key_=0,flash_slot_count_=0,next_sequence_=0,next_hour_sequence_=0;
 uint32_t hour_flash_slot_count_=0,next_hour_flash_sequence_=0;
 struct State {
  uint8_t export_date_bitmap[8]{};
  HourDay http_hour_record;
  costs::ContractTariffCatalog contract_catalog;
  struct {
   bool snapshot(correction::RuleRecord& record)const {record.checksum=correction::record_checksum(record);return true;}
  } corrections;
 } state;
 State* state_(){return &state;}
 const State* state_()const{return &state;}
 Clock* clock_=nullptr;
 bool time_is_valid_(){return false;}
 bool record_has_values_(EnergyHistoryValues values){return values.electrical_input_wh!=0;}
 bool date_key_in_range_(uint32_t,uint32_t,uint32_t){return true;}
 bool date_bitmap_get_(uint8_t*,uint32_t){return false;}
 void date_bitmap_set_(uint8_t*,uint32_t){}
 bool read_record_(uint32_t slot,EnergyHistoryRecord* row){
  if(fail_day&&slot==0)return false;*row={slot,20261129,slot!=1};return true;
 }
 bool record_valid_(const EnergyHistoryRecord& row){return record_has_values_(row.values);}
 void clear_export_hour_marks_(){}
 bool export_hour_marked_(uint32_t,uint8_t){return false;}
 void mark_export_hour_(uint32_t,uint8_t){}
 LiveHour copy_live_hour_record_(size_t){return {};}
 bool read_http_hour_day_record_(uint32_t){return !fail_hour;}
 bool hour_day_record_valid_(const HourDay&){return true;}
 bool write_export_record_(class ChunkedTextWriter*,uint32_t,int16_t,const EnergyHistoryValues&,bool*,const costs::DayCosts* = nullptr,costs::StoredHour = {}) const;
 bool runtime_storage_ready(){return ready;}
 bool parse_import_csrf_token(const std::string& token,uint32_t* generation){*generation=1;return token=="valid";}
 void write_history(httpd_req_t*){++histories;}
 void write_tariff_forecast(httpd_req_t*){++tariffs;}
 void write_history_export(httpd_req_t*);
 bool write_cost_line_(class ChunkedTextWriter&,uint32_t,uint32_t,const costs::DayCosts&) const;
 std::string import_history_records(const std::string&,uint32_t generation,bool){assert(generation==1);++imports;return "{}";}
};
""" + trim + parser + origin + path_match + writer + route + export + contract_plan + r"""
bool OpenQuattEnergyHistory::write_export_record_(ChunkedTextWriter* writer,uint32_t,int16_t,const EnergyHistoryValues&,bool* first,const costs::DayCosts*,costs::StoredHour) const {
 const bool ok=writer->printf("%s{\"energy_hp_electric\":123456789}",*first?"":",");
 *first=false;
 return ok;
}
int main(){
 for(bool download:{false,true}){
  httpd_req_t r;{ChunkedTextWriter w(&r);fail_alloc=true;assert(!w.begin_response("text/plain",download));fail_alloc=false;}
  assert(live_buffers==0&&r.status=="503 Service Unavailable"&&r.type=="application/json"&&r.chunks==0&&r.ended);
  assert(!r.headers.count("Content-Disposition"));assert(r.body.find("serialization_unavailable")!=std::string::npos);
 }
 {
  httpd_req_t a,b;ChunkedTextWriter x(&a),y(&b);
  assert(x.begin_response("text/plain")&&y.begin_response("application/json",true));assert(live_buffers==2);
  assert(x.printf("%s",std::string(191,'a').c_str()));assert(a.body.size()==191);
  assert(y.printf("%s","other"));assert(b.body.empty()&&b.headers.count("Content-Disposition"));
  assert(!x.printf("%s",std::string(192,'b').c_str()));assert(a.body.size()==191&&a.closed&&!a.ended);
  assert(!x.printf("%s","after overflow")&&a.body.size()==191&&!a.ended);
  b.fail_send=true;assert(!y.finish());assert(b.body.empty()&&b.closed&&!b.ended);
  b.fail_send=false;assert(!y.printf("%s","after failure")&&b.body.empty()&&!b.ended);
 }
 {
  httpd_req_t r;ChunkedTextWriter writer(&r);
  assert(writer.begin_response("application/json",true));
  std::string expected;
  for(int row=0;row<1100;++row){
    assert(writer.printf("%d,",row));expected+=std::to_string(row)+",";
  }
  assert(writer.finish()&&r.ended&&!r.closed&&r.body==expected&&r.chunks==3);
 }
 assert(live_buffers==0);
 OpenQuattEnergyHistory p;OpenQuattEnergyHistoryRequestHandler h(&p);
 for(const char* path:{"/energy/history","/energy/history?meta=1","/energy/history/export?mode=hours"}){
  AsyncWebServerRequest r(path);assert(h.canHandle(&r));h.handleRequest(&r);
  if(std::strstr(path,"export"))assert(r.raw.ended&&r.raw.headers.count("Content-Disposition"));
 }
 assert(p.histories==2);
 AsyncWebServerRequest tariffs("/energy/tariffs?forecast=1");assert(h.canHandle(&tariffs));h.handleRequest(&tariffs);
 assert(p.tariffs==1);
 AsyncWebServerRequest tariffs_post("/energy/tariffs",HTTP_POST);assert(!h.canHandle(&tariffs_post));
 AsyncWebServerRequest corrections("/energy/corrections",HTTP_POST);assert(h.canHandle(&corrections));
 corrections.args={{"csrf_token","valid"},{"action","confirm"},{"preview","1"}};
 h.handleRequest(&corrections);assert(corrections.status==404&&p.correction_commands==0);
 p.contract_timezone_="Europe/Amsterdam";
 corrections.headers["Origin"]="http://foreign";
 h.handleRequest(&corrections);assert(corrections.raw.status=="403 Forbidden"&&p.correction_commands==0);
 corrections.headers["Origin"]="http://lab";
 h.handleRequest(&corrections);assert(corrections.raw.status=="202 Accepted"&&p.correction_commands==1);
 corrections.args={{"csrf_token","valid"},{"action","preview"},{"rule","20261128,20261129,240000"},
                   {"carrier","electricity"},{"revision","1"},{"method","3"}};
 h.handleRequest(&corrections);assert(corrections.status==400&&p.correction_commands==1);
 corrections.args.erase("method");
 h.handleRequest(&corrections);assert(corrections.status==400&&p.correction_commands==1);
 corrections.args["method"]="2";
 h.handleRequest(&corrections);assert(corrections.raw.status=="202 Accepted"&&p.correction_commands==2);
 corrections.args["replace"]="20261128,20261129,240000";
 h.handleRequest(&corrections);assert(corrections.status==400&&p.correction_commands==2);
 AsyncWebServerRequest contracts("/energy/contracts",HTTP_POST);assert(h.canHandle(&contracts));
 contracts.args={{"csrf_token","valid"},{"carrier","electricity"},{"revision","1"},{"row","20261129,0,240000"}};
 h.handleRequest(&contracts);assert(contracts.raw.status=="202 Accepted"&&p.contract_edits==1);
 contracts.args["row"]="20261129,0,240000;20261130,0,250000";
 h.handleRequest(&contracts);assert(contracts.status==400&&p.contract_edits==1);
 contracts.args.erase("row");contracts.args["original_start"]="20261129";
 h.handleRequest(&contracts);assert(contracts.status==400&&p.contract_edits==1);
 contracts.args["remove"]="1";
 h.handleRequest(&contracts);assert(contracts.raw.status=="202 Accepted"&&p.contract_edits==2);
 AsyncWebServerRequest empty_contracts("/energy/contracts");
 h.handleRequest(&empty_contracts);
 assert(empty_contracts.raw.ended&&empty_contracts.raw.body.find(R"("available":true)")!=std::string::npos);
 costs::ContractTariffCatalog confirmed;
 confirmed.records[0].revision=7;
 confirmed.records[0].entries[0]={costs::contract_date_boundary(20261129),0,240000};
 confirmed.records[0].count=1;
 p.publish_contract_catalog_(confirmed);
 AsyncWebServerRequest confirmed_contracts("/energy/contracts");
 h.handleRequest(&confirmed_contracts);
 assert(confirmed_contracts.raw.ended&&confirmed_contracts.raw.body.find(R"("revision":7)")!=std::string::npos);
 assert(confirmed_contracts.raw.body.find(R"("price_micros":240000)")!=std::string::npos);
 AsyncWebServerRequest backup("/energy/contracts?backup=1");
 backup.args["backup"]="1";h.handleRequest(&backup);
 assert(backup.raw.ended&&backup.raw.body.find(R"("version":1)")!=std::string::npos);
 const auto start=backup.raw.body.find(R"("catalog":")")+11;
 const auto payload=backup.raw.body.substr(start,2*sizeof(confirmed));
 AsyncWebServerRequest restore("/energy/contracts",HTTP_POST);
 restore.args={{"csrf_token","invalid"},{"revision","7"},{"restore_catalog",payload}};
 h.handleRequest(&restore);assert(restore.raw.status=="403 Forbidden"&&!p.pending_restore);
 restore.args["csrf_token"]="valid";restore.args["restore_catalog"]="04";
 h.handleRequest(&restore);assert(restore.status==400&&!p.pending_restore);
 restore.args["restore_catalog"]=payload;
 h.handleRequest(&restore);assert(restore.raw.status=="202 Accepted"&&p.pending_restore);
 assert(p.pending_restore()==OpenQuattEnergyHistory::ContractEdit::SAVED);
 p.contract_storage_unconfirmed_=true;
 AsyncWebServerRequest uncertain_contracts("/energy/contracts");
 h.handleRequest(&uncertain_contracts);
 assert(uncertain_contracts.raw.ended&&uncertain_contracts.raw.body.find(R"("available":false)")!=std::string::npos);
 assert(uncertain_contracts.raw.body.find("240000")==std::string::npos);
 assert(uncertain_contracts.raw.body.find(R"("reset_catalog":true)")!=std::string::npos);
 p.pending_restore={};
 AsyncWebServerRequest rebuild("/energy/contracts",HTTP_POST);
 rebuild.args={{"csrf_token","invalid"},{"reset_catalog","1"}};
 h.handleRequest(&rebuild);assert(rebuild.raw.status=="403 Forbidden"&&!p.pending_restore);
 rebuild.args["csrf_token"]="valid";rebuild.args["restore_catalog"]=payload;
 h.handleRequest(&rebuild);assert(rebuild.status==400&&!p.pending_restore);
 rebuild.args.erase("restore_catalog");
 h.handleRequest(&rebuild);assert(rebuild.raw.status=="202 Accepted"&&p.pending_restore);
 assert(p.pending_restore()==OpenQuattEnergyHistory::ContractEdit::SAVED);
 AsyncWebServerRequest memory_unavailable("/energy/contracts");
 fail_alloc=true;h.handleRequest(&memory_unavailable);fail_alloc=false;
 assert(memory_unavailable.raw.status=="503 Service Unavailable"&&memory_unavailable.raw.chunks==0);
 p.flash_slot_count_=p.next_sequence_=128;
 p.hour_flash_slot_count_=p.next_hour_flash_sequence_=1;
 for(bool day:{true,false}){
  p.fail_day=day;p.fail_hour=!day;
  httpd_req_t failed;p.write_history_export(&failed);
  assert(failed.chunks>0&&failed.closed&&!failed.ended);
 }
 p.fail_day=p.fail_hour=false;
 httpd_req_t healthy;p.write_history_export(&healthy);
 assert(healthy.ended&&!healthy.closed);
 assert(healthy.body.find("\"hourly\":[")!=std::string::npos);
 AsyncWebServerRequest import("/energy/history/import",HTTP_POST);assert(h.canHandle(&import));
 h.handleRequest(&import);assert(import.raw.status=="409 Conflict"&&p.imports==0);
 import.args["csrf_token"]="valid";import.headers["Origin"]="http://foreign";
 h.handleRequest(&import);assert(import.raw.status=="409 Conflict"&&p.imports==0);
 import.headers["Origin"]="http://lab";h.handleRequest(&import);assert(import.raw.status=="200 OK"&&p.imports==1);
 AsyncWebServerRequest wrong("/energy/history/export",HTTP_POST);assert(!h.canHandle(&wrong));
 AsyncWebServerRequest suffix("/energy/history/other");assert(!h.canHandle(&suffix));
 p.ready=false;AsyncWebServerRequest unavailable("/energy/history");h.handleRequest(&unavailable);
 assert(unavailable.raw.status=="503 Service Unavailable"&&p.histories==2);
 assert(unavailable.raw.body==R"({"ok":false,"error":"psram_unavailable"})");
}
"""
        self.compile_run(source)

    def test_archive_restore_binds_confirmed_packets_to_the_recovery_epoch(self):
        route = section(ARCHIVE_CPP, "constexpr char kDownloadPath", "struct Export")
        restore = section(ARCHIVE_CPP, "template <typename Row, typename Ring>", "}  // namespace esphome::openquatt_measurement_archive")
        restore = restore.replace("std::unique_lock<std::mutex>", "std::unique_lock<ArchiveMutex>")
        source = HTTP_STUBS + r"""
#include <ctime>
constexpr const char* HTTPD_400="400 Bad Request";
constexpr uint32_t kDaySeconds=86400;
uint32_t esp_random(){return 123;}
namespace web_server_base {
 struct Base {
  uint32_t epoch=7; bool active=false;
  uint32_t recovery_epoch()const{return epoch;}
  bool is_recovery_active()const{return active;}
 } server;
 Base* global_web_server_base=&server;
}
namespace esphome::openquatt_common {
 class BackupRequestBody {
  uint8_t* bytes_=nullptr;
  size_t received_=0;
  public:
  void append(uint8_t* bytes,size_t length,size_t index,size_t total,size_t limit,bool allowed){
   assert(total<=limit);
   if(index==0){bytes_=allowed?bytes:nullptr;received_=0;}
   if(bytes_&&index==received_)received_+=length;
  }
  bool complete(size_t length)const{return bytes_&&received_==length;}
  uint8_t* data()const{return bytes_;}
  void reset(){bytes_=nullptr;received_=0;}
 };
}
struct Auth {
 bool request_is_authenticated(AsyncWebServerRequest*)const{return true;}
 bool request_allows_write(AsyncWebServerRequest*,bool)const{return true;}
};
struct Row { uint32_t epoch; };
using Measurement=Row;using Weather=Row;using SolarRadiation=Row;
struct Context{uint8_t bytes[1024];};
bool verified(const Row&){return true;}
struct Ring {
 enum class Result{STORED,EXISTING,FULL,IO_ERROR};
 unsigned calls=0;
 template<class Resolve> Result import_with_context(Row,Resolve,bool){++calls;return Result::STORED;}
};
using ImportResult=Ring::Result;
constexpr uint32_t kUnregisteredContext=49;
struct State {
 struct {uint32_t revision()const{return 0;}uint32_t bind(const uint8_t*,uint16_t,int){return 1;}} contexts;
 Ring measurements,weather,solar;
 char restore_receipt[144]{};
};
struct ArchiveMutex {
 unsigned call=0, busy_on=2, change_on=0;
 uint32_t* epoch=nullptr;
 std::atomic_bool* publication_pending=nullptr;
 bool try_lock(){
  ++call;
  if(call==change_on)++*epoch;
  // Model the main loop taking the index mutex to publish a pending status between rows.
  return call!=busy_on && !(publication_pending && publication_pending->exchange(false));
 }
 void unlock(){}
};
struct MeasurementArchive {
 Auth auth;
 uint32_t write_epoch=19;
 uint32_t archive_write_epoch()const{return write_epoch;}
 ArchiveMutex index_mutex_{0,2,0,&write_epoch};
 std::atomic_bool archive_preference_blocked_{false},restored_rows_{false},index_ready_{true};
 State storage;
 State* state_=&storage;
 std::array<uint32_t, 4> download_args{};
 unsigned backup_revision=1;
 void invalidate_backup_snapshot_(){++backup_revision;}
 int live_contexts_(){return 0;}
 bool downloads_ready(){return true;}
 Auth* web_auth(){return &auth;}
 void backup_manifest(AsyncWebServerRequest&){}
 void download(AsyncWebServerRequest&,const char*,bool backup,uint32_t from,uint32_t until,uint32_t snapshot){
  download_args={backup,from,until,snapshot};
 }
 template<class T,class R> void restore_rows_(httpd_req_t*,const uint8_t*,size_t,uint16_t,uint32_t,uint32_t,uint32_t,R State::*);
 void restore_backup(httpd_req_t*,const uint8_t*,size_t,uint32_t,uint32_t);
};
""" + route + restore + r"""
void export_error(httpd_req_t* request,const char* status,const char* body){
 httpd_resp_set_status(request,status);httpd_resp_send(request,body,-1);
}
int main(){
 MeasurementArchive archive;DownloadHandler handler(archive);
 assert(std::string_view(kArchiveChanged)==R"({"error":"archive_changed"})");
 Row rows[]={{1700000000U},{1700000001U}};
 auto submit=[&](Row* payload,size_t bytes,const char* expected_epoch,bool reset_after_body=false,
                 const char* archive_epoch="19",bool wipe_after_body=false){
  AsyncWebServerRequest r("/openquatt/measurement-archive/restore",HTTP_POST);
  r.headers["Content-Type"]="application/octet-stream";
  if(expected_epoch)r.headers["X-OpenQuatt-Recovery-Epoch"]=expected_epoch;
  if(archive_epoch)r.headers["X-OpenQuatt-Archive-Write-Epoch"]=archive_epoch;
  uint8_t packet[sizeof(rows)+4]{2,0,0,0};
  std::memcpy(packet+4,payload,bytes);
  r.raw.content_len=bytes+4;
  handler.handleBody(&r,packet,bytes+4,0,bytes+4);
  if(reset_after_body)++web_server_base::server.epoch;
  if(wipe_after_body)++archive.write_epoch;
  handler.handleRequest(&r);
  return std::pair{r.raw.status,r.raw.body};
 };
 archive.state_=nullptr;
 assert(submit(rows,sizeof(rows),nullptr).first=="503 Service Unavailable");
 archive.state_=&archive.storage;
 auto [busy,busy_receipt]=submit(rows,sizeof(rows),nullptr);
 assert(busy=="503 Service Unavailable"&&archive.state_[0].measurements.calls==1&&archive.restored_rows_);
 assert(archive.backup_revision==2);
 assert(busy_receipt==R"({"ok":false,"written":1,"existing":0,"skipped":0,"recovery_epoch":7,"error":"archive_busy"})");
 auto [ok,receipt]=submit(rows+1,sizeof(Row),"7");
 assert(ok=="200 OK"&&archive.state_[0].measurements.calls==2);
 assert(receipt==R"({"ok":true,"written":1,"existing":0,"skipped":0,"recovery_epoch":7})");
 assert(submit(rows,sizeof(rows),"7",true).first=="403 Forbidden");
 for(const char* token:{"7","8x","","-8","4294967296"})
  assert(submit(rows,sizeof(rows),token).first=="403 Forbidden");
 assert(archive.state_[0].measurements.calls==2);
 assert(archive.backup_revision==3);
 struct NoWipeMember {} fallback;
 assert(restore_epoch_for(fallback,0)==123 && restore_epoch_for(archive,0)==19);
 for(const char* token:{static_cast<const char*>(nullptr),"","18","19x","-19","4294967296"})
  assert(submit(rows,sizeof(rows),nullptr,false,token).first=="409 Conflict");
 assert(submit(rows,sizeof(rows),nullptr,false,"19",true).first=="409 Conflict");
 assert(submit(rows,sizeof(rows),nullptr,false,"19").first=="409 Conflict");
 assert(archive.state_[0].measurements.calls==2);
 AsyncWebServerRequest chunks("/openquatt/measurement-archive/restore",HTTP_POST);
 chunks.headers["Content-Type"]="application/octet-stream";
 chunks.headers["X-OpenQuatt-Archive-Write-Epoch"]="20";
 uint8_t packet[sizeof(rows)+4]{2,0,0,0};
 std::memcpy(packet+4,rows,sizeof(rows));
 constexpr size_t first_chunk=sizeof(Row)+4;
 chunks.raw.content_len=sizeof(packet);
 handler.handleBody(&chunks,packet,first_chunk,0,sizeof(packet));
 ++archive.write_epoch;
 handler.handleBody(&chunks,packet+first_chunk,sizeof(Row),first_chunk,sizeof(packet));
 handler.handleRequest(&chunks);
 assert(chunks.raw.status=="409 Conflict" && archive.state_[0].measurements.calls==2);
 archive.index_ready_=false;
 assert(submit(rows,sizeof(rows),nullptr,false,"21").first=="503 Service Unavailable");
 assert(archive.state_[0].measurements.calls==2);
 archive.index_ready_=true;
 archive.archive_preference_blocked_=true;
 auto [preference_busy,preference_receipt]=submit(rows,sizeof(rows),nullptr,false,"21");
 assert(preference_busy=="503 Service Unavailable"&&archive.state_[0].measurements.calls==2);
 assert(preference_receipt==R"({"ok":false,"written":0,"existing":0,"skipped":0,"recovery_epoch":8,"error":"storage_unavailable"})");
 archive.archive_preference_blocked_=false;
 archive.restored_rows_=false;
 archive.index_mutex_.change_on=archive.index_mutex_.call+2;
 auto [changed,changed_receipt]=submit(rows,sizeof(rows),nullptr,false,"21");
 assert(changed=="409 Conflict" && changed_receipt==kArchiveChanged && archive.state_[0].measurements.calls==3);
 assert(!archive.restored_rows_);
 archive.write_epoch=0;
 assert(submit(rows,sizeof(Row),nullptr,false,"22").first=="409 Conflict");
 assert(submit(rows,sizeof(Row),nullptr,false,"0").first=="200 OK");
 assert(archive.state_[0].measurements.calls==4);
 archive.restored_rows_=false;
 archive.index_mutex_.publication_pending=&archive.restored_rows_;
 auto [batch,batch_receipt]=submit(rows,sizeof(rows),nullptr,false,"0");
 assert(batch=="200 OK" && archive.state_[0].measurements.calls==6);
 assert(batch_receipt==R"({"ok":true,"written":2,"existing":0,"skipped":0,"recovery_epoch":8})");
 assert(archive.restored_rows_);
 httpd_req_t maximum;
 char json[144];
 send_restore_receipt(&maximum,json,sizeof(json),"503 Service Unavailable","storage_unavailable",
                      UINT32_MAX,UINT32_MAX,UINT32_MAX,UINT32_MAX);
 assert(maximum.status=="503 Service Unavailable");
 assert(maximum.body==R"({"ok":false,"written":4294967295,"existing":4294967295,"skipped":4294967295,"recovery_epoch":4294967295,"error":"storage_unavailable"})");
 httpd_req_t too_small;
 char tiny[12];
 send_restore_receipt(&too_small,tiny,sizeof(tiny),HTTPD_200,nullptr,1,0,0,1);
 assert(too_small.status=="500 Internal Server Error");
 assert(too_small.body==R"({"error":"serialization_unavailable"})");
 AsyncWebServerRequest day("/openquatt/measurement-archive/download");
 day.args["backup"]="1";day.args["from_s"]="5";day.args["until_s"]="86400";day.args["snapshot"]="4294967295";
 handler.handleRequest(&day);
 assert((archive.download_args==std::array<uint32_t,4>{1,5,86400,UINT32_MAX}));
 for(const char* limit:{"5","86401","+7","7x","4294967296"}){
  day.args["until_s"]=limit;
  handler.handleRequest(&day);
  assert(day.raw.status=="400 Bad Request"&&day.raw.body==R"({"error":"invalid_backup_range"})");
 }
 day.args["until_s"]="86400";day.args["snapshot"]="4294967296";
 handler.handleRequest(&day);
 assert(day.raw.status=="400 Bad Request");
 day.args["backup"]="0";
 handler.handleRequest(&day);
 assert((archive.download_args==std::array<uint32_t,4>{0,0,86400,0}));
}
"""
        self.compile_run(source)


if __name__ == "__main__":
    unittest.main()
