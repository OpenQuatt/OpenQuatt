"""Execute production restart snapshots, image classification and OTA callbacks."""
from pathlib import Path
import unittest

from tests.python.test_manual_hp_start_runtime import compile_run
from tests.python.test_restart_handoff_boot_contract import function_body

ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "components/openquatt_incident_manager"
HANDOFF = (COMPONENT / "OpenQuattRestartHandoff.cpp").read_text()
MANAGER = (COMPONENT / "OpenQuattIncidentManager.cpp").read_text()


def function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    return source[start:opening + 1] + function_body(source, signature) + "}\n"


def fixture():
    header = (COMPONENT / "OpenQuattRestartHandoff.h").read_text()
    header = header.replace('#pragma once', '')
    header = header.replace('#include "esphome/core/component.h"', '')
    header = header.replace('#include "esphome/components/ota/ota_backend.h"', '')
    header = header.replace('#include "OpenQuattRestartHandoffPolicy.h"',
                            '#include "components/openquatt_incident_manager/OpenQuattRestartHandoffPolicy.h"')
    prefix = r"""
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#define USE_OTA_STATE_LISTENER
#define OQ_HARDWARE_HEATPUMP_CONTROLLER_Q 1
template<typename... Args> void log_stub(const Args&...) {}
#define ESP_LOGI(...) log_stub(__VA_ARGS__)
#define ESP_LOGW(...) log_stub(__VA_ARGS__)
#define ESP_LOGE(...) log_stub(__VA_ARGS__)
namespace esphome {
namespace setup_priority { constexpr float DATA = 600.0f; }
class Component {
 public:
  virtual ~Component() = default;
  virtual float get_setup_priority() const { return setup_priority::DATA; }
  virtual void setup() {}
  virtual void loop() {}
  virtual void on_safe_shutdown() {}
};
namespace ota {
struct OTAStateListener;
struct OTAComponent {
 OTAStateListener* local{};
 void add_state_listener(OTAStateListener* listener) { local = listener; }
};
enum OTAState { OTA_COMPLETED, OTA_STARTED, OTA_IN_PROGRESS, OTA_ABORT, OTA_ERROR };
struct OTAStateListener {
 virtual void on_ota_state(OTAState, float, uint8_t) = 0;
};
class OTAGlobalStateListener {
 public: virtual ~OTAGlobalStateListener() = default;
 virtual void on_ota_global_state(OTAState, float, uint8_t, OTAComponent*) = 0;
};
class OTAGlobalCallback {
 public:
  void add_global_state_listener(OTAGlobalStateListener* listener) {
    if (count_ < listeners_.size()) listeners_[count_++] = listener;
  }

  void notify(OTAState state, OTAComponent* component) {
    for (size_t i = 0; i < count_; ++i) listeners_[i]->on_ota_global_state(state, 0, 0, component);
  }

 private:
  std::array<OTAGlobalStateListener*, 2> listeners_{};
  size_t count_{0};
};
OTAGlobalCallback* get_global_ota_callback() {
  static OTAGlobalCallback callback;
  return &callback;
}
}
}
namespace oq_incidents {
enum class LinkState { HEALTHY, RECOVERING };
enum class RunState { RUNNING, STOPPED };
}
uint32_t now_ms = 1000;
uint32_t millis() { return now_ms; }
struct AppStub { unsigned reboots{}; void safe_reboot() { ++reboots; } } App;
using esp_err_t = int;
enum { ESP_OK = 0, ESP_ERR_NOT_FOUND = 1, ESP_FAIL = 2 };
enum { ESP_RST_POWERON = 1, ESP_RST_SW = 3, ESP_RST_PANIC = 4, ESP_RST_BROWNOUT = 9 };
enum esp_ota_img_states_t { ESP_OTA_IMG_UNDEFINED, ESP_OTA_IMG_VALID, ESP_OTA_IMG_NEW,
                          ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED };
struct esp_partition_t { uint32_t address = 0x210000; } partition;
struct esp_app_desc_t { uint8_t app_elf_sha256[32]{1}; } description;
esp_err_t state_result = ESP_OK;
esp_ota_img_states_t image_state = ESP_OTA_IMG_VALID;
const esp_partition_t* esp_ota_get_running_partition() { return &partition; }
esp_partition_t target{0x410000};
bool ota_selected=false;
const esp_partition_t* esp_ota_get_boot_partition() { return ota_selected ? &target : &partition; }
int esp_ota_get_partition_description(const esp_partition_t* p, esp_app_desc_t* out) {
 if (p!=&target) return ESP_FAIL;
 *out=description; return ESP_OK;
}
const esp_app_desc_t* esp_app_get_description() { return &description; }
int reset_reason = ESP_RST_SW;
int esp_reset_reason() { return reset_reason; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* out) {
 *out = image_state; return state_result;
}
const char* esp_err_to_name(esp_err_t) { return "test"; }
"""
    support = r"""
namespace esphome::openquatt_incident_manager {
constexpr const char* TAG = "test";
using restart_handoff::BootContext;
using restart_handoff::Record;
using restart_handoff::ResumeState;
struct Output {
 oq_incidents::LinkState link_state{oq_incidents::LinkState::HEALTHY};
 oq_incidents::RunState run_state{oq_incidents::RunState::RUNNING};
 bool available_for_start{true}, running_confirmed{true}, must_stop{}, fault_active{}, protection_active{};
 bool stop_confirmed{}, stop_confirmation_pending{};
};
struct Polling { bool present{true}, state{}; bool has_state() const { return present; } } polling;
struct UnitState {
 struct { uint32_t credit{}; uint32_t snapshot_credit_ms(uint32_t) const { return credit; } } restart_guard;
 struct { bool ready{true}, pending{}; bool active() const { return pending; } bool readback_ready(uint32_t) const { return ready; } } boot_resume;
 bool start_feedback_armed{}, released{true}; Output out{};
};
class OpenQuattIncidentManager {
 public:
 bool restarting_{};
 Polling* polling_paused_{&polling};
 std::array<UnitState, 2> units{};
 unsigned configured_hp_count() const { return OQ_TOPOLOGY_DUO ? 2 : 1; }
 const UnitState* unit_(uint8_t hp) const { return hp >= 1 && hp <= configured_hp_count() ? &units[hp-1] : nullptr; }
 bool startup_inhibited(uint8_t hp) const { return unit_(hp) == nullptr || !unit_(hp)->released; }
 bool is_failed() const { return false; }
 bool storage_ready() const { return true; }
 bool hp_configured(uint8_t hp) const { return unit_(hp) != nullptr; }
 uint32_t last_stop_ms{now_ms};
 uint32_t minimum_off_remaining_ms(uint8_t, uint32_t now) const { return now-last_stop_ms > 15000 ? 240000 : 0; }
 Output get_outputs(uint8_t hp) const {
   auto out = unit_(hp)->out;
   if (restarting_) { out.must_stop = true; out.available_for_start = false; }
   return out;
 }
 bool ota_resume_candidate(uint8_t, uint32_t, bool = false) const;
 void perform_restart_(uint32_t);
};
bool storage_ready = true, live_boot = false;
uint32_t configured_minimum_off_ms = 240000;
ResumeState restored_resume{};
volatile uint32_t consume_incomplete{};
uint8_t unresolved{}, stored_attempt{};
unsigned attempt_writes{};
PowerHouseResumeReader power_house_reader = nullptr;
OtaResumeGuardReader ota_guard_reader = nullptr;
uint8_t live_mask = OQ_TOPOLOGY_DUO ? 3 : 1;
OpenQuattIncidentManager* live_manager = nullptr;
unsigned guard_reads = 0;
uint8_t veto_mask=3;
uint8_t live_guard(bool veto_only) {
 ++guard_reads;
 if (live_manager == nullptr) return veto_only ? veto_mask : live_mask;
 assert(!live_manager->restarting_);
 uint8_t mask = 0;
 for (uint8_t hp = 1; hp <= live_manager->configured_hp_count(); ++hp)
   if ((live_mask & (1U << (hp-1))) && live_manager->ota_resume_candidate(hp, now_ms, veto_only)) mask |= 1U << (hp-1);
 return mask;
}
uint32_t current_configuration_hash(uint32_t ms) { return restart_handoff::configuration_hash(ms, OQ_TOPOLOGY_DUO); }
bool restart_handoff_storage_ready() { return storage_ready; }
bool confirm_pending_image_for_controlled_restart() { return true; }
Record written{};
unsigned write_calls = 0;
bool saved = false;
struct NvsStorage {
 explicit operator bool() const { return true; }
 restart_handoff::StorageReadResult read(Record* record) const {
   if (!saved) return restart_handoff::StorageReadResult::ABSENT;
   *record=written;
   return restart_handoff::StorageReadResult::PRESENT;
 }
 bool erase_and_verify_absent() { saved=false; return true; }
 uint8_t unresolved_units(uint8_t all) const { return stored_attempt & all; }
 bool store_attempt(uint8_t mask) {
   ++attempt_writes;
   stored_attempt=mask;
   return true;
 }
 bool write_commit_and_verify(const Record& next) {
   ++write_calls;
   written=next;
   saved=true;
   return true;
 }
};
bool discard_ota_handoff() { written = {}; saved = false; return true; }
bool select_running_after_storage_failure() { return false; }
"""
    production = []
    for signature in ("bool capture_boot_context(", "static uint8_t claim_attempt(", "bool initialize_restart_handoff(",
                      "bool boot_resume_image_confirmed(",
                      "uint8_t current_running_resume_mask(", "bool persist_target_handoff(", "bool arm_restart_handoff(",
                      "float OpenQuattOtaHandoff::get_setup_priority(", "void OpenQuattOtaHandoff::setup(",
                      "void OpenQuattOtaHandoff::loop(", "void OpenQuattOtaHandoff::recheck_(", "bool OpenQuattOtaHandoff::cycle_hold(",
                      "bool OpenQuattOtaHandoff::full_credit_confirmed_(",
                      "void OpenQuattOtaHandoff::on_safe_shutdown(", "void OpenQuattOtaHandoff::handle_ota_(",
                      "void OpenQuattOtaHandoff::on_ota_global_state("):
        production.append(function(HANDOFF, signature))
    for signature in ("bool OpenQuattIncidentManager::ota_resume_candidate(",
                      "void OpenQuattIncidentManager::perform_restart_("):
        production.append(function(MANAGER, signature))
    return prefix + header + support + "\n".join(production) + "\n}\n"


class RestartHandoffRuntimeTest(unittest.TestCase):
    def test_only_poweron_can_claim_a_new_live_handoff(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
  constexpr uint8_t all = OQ_TOPOLOGY_DUO ? 3 : 1;
  for (int reason : {ESP_RST_BROWNOUT, ESP_RST_PANIC, ESP_RST_SW, ESP_RST_POWERON}) {
    reset_reason = reason;
    stored_attempt = unresolved = 0;
    attempt_writes = 0;
    assert(initialize_restart_handoff(240000));
    assert(live_boot == (reason == ESP_RST_POWERON));
    assert(restored_resume.hp_mask == (reason == ESP_RST_POWERON ? all : 0));
    assert(attempt_writes == (reason == ESP_RST_POWERON ? 1U : 0U));
  }

  reset_reason = ESP_RST_BROWNOUT;
  assert(initialize_restart_handoff(240000));
  assert(!live_boot && restored_resume.hp_mask == 0);
  assert(stored_attempt == all && attempt_writes == 1);

  reset_reason = ESP_RST_POWERON;
  assert(initialize_restart_handoff(240000));
  assert(live_boot && restored_resume.hp_mask == 0 && attempt_writes == 1);

  stored_attempt = 0;
  reset_reason = ESP_RST_SW;
  ResumeState planned{};
  planned.hp_mask = 1;
  planned.credit_ms[1] = OQ_TOPOLOGY_DUO ? 240000U : 0U;
  assert(arm_restart_handoff(planned));
  reset_reason = ESP_RST_BROWNOUT;
  assert(initialize_restart_handoff(240000));
  assert(!live_boot && !saved && restored_resume.hp_mask == 0 && restored_resume.credit_ms[1] == 0);
  assert(stored_attempt == 0 && attempt_writes == 1);

  reset_reason = ESP_RST_SW;
  assert(arm_restart_handoff(planned));
  assert(initialize_restart_handoff(240000));
  assert(!live_boot && restored_resume.hp_mask == 1 && restored_resume.credit_ms[1] == planned.credit_ms[1]);
}
"""
        for duo in (False, True):
            with self.subTest(duo=duo):
                compile_run(self, fixture() + main, duo=duo)

    def test_api_curve_fallback_is_not_heating_permission(self):
        yaml = (ROOT / "openquatt/oq_common.yaml").read_text()
        block = function_body(yaml, "if (id(oq_heat_mode_code) == 1)")
        block = block.replace("${oq_ot_supply_target_fresh_expr}", "false")
        compile_run(self, r"""
#include "tests/fixtures/compressor_command_runtime.h"
#include "openquatt/includes/control/oq_heating_supply_target_logic.h"
#define id(x) x
int acquire(std::string option, float local, float external, bool held, bool valid, bool on) {
  compressor_command_fixture::prepare_running_boot();
  oq_strategy_active_code = 2;
  FakeSelect heating_supply_target_source;
  heating_supply_target_source.option = option;
  auto ot = [](const auto& src) { return src.current_option() == "OT thermostat"; };
  FakeSensor heating_supply_target_selected{external};
  FakeSensor oq_supply_target_temp;
  oq_supply_target_temp.state = local;
  bool oq_heating_supply_target_selected_hold_active = held;
  static oq_boot_resume_runtime::Sources result;
  result = {valid, on, 800, 38, 55, false, false, true};
  result.require_permission(false);
""" + block + r"""
  oq_boot_resume_runtime::read_sources = [](uint64_t) { return result; };
  return oq_boot_resume_runtime::update(true, true);
}
int main() {
  const auto fallback = oq_heating_supply::select_effective_target(42, NAN, false, 20, 55);
  assert(!fallback.external && fallback.supply_target_c == 42);
  assert(acquire("API input", 42, NAN, false, true, true) == 17);
  assert(!acquire("API input", NAN, NAN, false, true, true));
  assert(!acquire("API input", 42, 55, true, true, true));
  assert(!acquire("API input", 42, NAN, false, false, true));
  assert(!acquire("API input", 42, NAN, false, true, false));
  assert(oq_incident_manager.boot[0].stop_required(test_now_ms));
  assert(acquire("Heating curve", 42, NAN, false, true, true) == 17);
  assert(acquire("API input", NAN, 55, false, true, true) == 17);
  for (auto src : {"HA input", "MQTT", "OT thermostat"}) assert(!acquire(src, 42, NAN, false, true, true));
}
""")

    def test_restart_mask_comes_from_confirmed_running_and_live_safety(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
 ota_guard_reader = live_guard;
 for (int fault = -1; fault < 11; ++fault) {
   OpenQuattIncidentManager manager;
   live_manager = &manager;
   polling = {};
   live_mask = OQ_TOPOLOGY_DUO ? 3 : 1;
   if (fault == 0) polling.state = true;
   if (fault == 1) polling.present = false;
   if (fault == 2) live_mask = 0;  // Permission, flow or source safety unavailable.
   for (auto& unit : manager.units) {
     if (fault == 3) { unit.out.running_confirmed = false; unit.out.stop_confirmed = true; }
     if (fault == 4) unit.out.link_state = oq_incidents::LinkState::RECOVERING;
     if (fault == 5) unit.out.must_stop = true;
     if (fault == 6) unit.out.fault_active = true;
     if (fault == 7) unit.out.protection_active = true;
     if (fault == 8) unit.boot_resume.ready = false;
     if (fault == 9) unit.released = false;
     if (fault == 10) unit.boot_resume.pending = true;
   }
   written = {}; saved = false;
   const auto before = write_calls;
   manager.perform_restart_(now_ms);
   assert(manager.restarting_);
   assert(written.hp1_credit_ms == 0 && written.hp2_credit_ms == 0);
   assert(written.resume_mask == (fault < 0 ? (OQ_TOPOLOGY_DUO ? 3 : 1) : 0));
   assert(saved == (fault < 0) && write_calls == before + (fault < 0));
 }
 OpenQuattIncidentManager manager;
 live_manager = &manager;
 polling = {};
 live_mask = OQ_TOPOLOGY_DUO ? 3 : 1;
 manager.units[1].out.running_confirmed = false;
 manager.units[1].out.stop_confirmed = true;
 manager.units[1].restart_guard.credit = 120000;
 manager.perform_restart_(now_ms);
 assert(saved && written.resume_mask == 1 && written.state == restart_handoff::kRecordArmed);
 assert(written.boot_partition_address == partition.address);
 assert(written.hp2_credit_ms == (OQ_TOPOLOGY_DUO ? 120000U : 0U));
 assert(App.reboots == 13);
}
"""
        for duo in (False, True):
            with self.subTest(duo=duo):
                compile_run(self, fixture() + main, duo=duo)

    def test_image_statuses_keep_planned_restart_separate_from_completed_ota(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
 for (int result : {ESP_OK, ESP_ERR_NOT_FOUND, ESP_FAIL}) {
   for (auto state : {ESP_OTA_IMG_VALID, ESP_OTA_IMG_UNDEFINED, ESP_OTA_IMG_NEW,
                      ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED}) {
     state_result = result; image_state = state;
     for (bool completed : {false, true}) {
       restored_resume.completed_ota = completed;
       const bool tracked_valid = result == ESP_OK && state == ESP_OTA_IMG_VALID;
       const bool valid_untracked = result == ESP_ERR_NOT_FOUND || (result == ESP_OK && state == ESP_OTA_IMG_UNDEFINED);
       assert(boot_resume_image_confirmed() == (tracked_valid || (!completed && valid_untracked)));
       live_boot = true;
       // A live start has no completed OTA record. The same image eligibility as a planned restart applies.
       assert(boot_resume_image_confirmed() == (tracked_valid || valid_untracked));
       live_boot = false;
     }
   }
 }
}
"""
        compile_run(self, fixture() + main)

    def test_http_download_captures_demand_before_global_pause(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
  ota_selected=true;
  ota::OTAComponent download;
  ota_guard_reader = live_guard;
  for (uint8_t initial : {0, 1, 2, 3}) {
    OpenQuattOtaHandoff handoff;
    handoff.set_download_ota(&download);
    now_ms = 1000;
    live_mask = initial;
    download.local->on_ota_state(ota::OTA_STARTED, 0, 0);
    live_mask = 0;  // OpenTherm pauses before the handoff's global listener.
    handoff.on_ota_global_state(ota::OTA_STARTED, 0, 0, &download);
    now_ms += 20000;
    auto before = write_calls;
    download.local->on_ota_state(ota::OTA_COMPLETED, 100, 0);
    handoff.on_ota_global_state(ota::OTA_COMPLETED, 100, 0, &download);
    assert(!saved);
    handoff.on_safe_shutdown();
    assert(write_calls == before + (initial != 0) && written.resume_mask == initial);
    assert(!initial || (written.state == restart_handoff::kRecordCompletedOta && written.boot_partition_address == target.address));
  }
}
"""
        compile_run(self, fixture() + "namespace ota = esphome::ota;\n" + main)

    def test_native_ota_captures_hp2_before_global_opentherm_pause(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
  namespace ota = esphome::ota;
  class Thermostat : public esphome::Component, public ota::OTAGlobalStateListener {
   public:
    void setup() override { ota::get_global_ota_callback()->add_global_state_listener(this); }
    void on_ota_global_state(ota::OTAState state, float, uint8_t, ota::OTAComponent*) override {
      if (state == ota::OTA_STARTED) live_mask = 0;
    }
  } thermostat;
  OpenQuattOtaHandoff handoff;
  ota::OTAComponent native;
  ota_selected = true;
  ota_guard_reader = live_guard;
  live_mask = veto_mask = 2;

  // ESPHome sets up higher-priority components first.
  assert(handoff.get_setup_priority() > thermostat.get_setup_priority());
  handoff.setup();
  thermostat.setup();
  ota::get_global_ota_callback()->notify(ota::OTA_STARTED, &native);
  assert(live_mask == 0);
  now_ms += 21000;
  ota::get_global_ota_callback()->notify(ota::OTA_COMPLETED, &native);
  handoff.on_safe_shutdown();
  assert(saved && written.resume_mask == 2);
}
"""
        compile_run(self, fixture() + main, duo=True)

    def test_revocation_between_completion_and_reboot(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
  ota_selected=true;
  ota_guard_reader=live_guard;
  ota::OTAComponent web, download;
  static float power;
  power_house_reader=[](){ return restart_handoff::PowerHouseResumeState{power,0.12f,21}; };
  for (auto* source : {&web, &download}) {
    for (int scenario : {0,1,2,3,4,5}) {
      OpenQuattOtaHandoff h;
      h.set_background_ota(&web);
      h.set_download_ota(&download);
      now_ms=1000;
      live_mask=veto_mask=3; power=2500;
      if (source==&download) download.local->on_ota_state(ota::OTA_STARTED,0,0);
      else h.on_ota_global_state(ota::OTA_STARTED,0,0,&web);
      now_ms+=scenario==5 ? 20000 : 90000;
      h.on_ota_global_state(ota::OTA_COMPLETED,100,0,source);
      assert(!saved);
      if (scenario==0) live_mask=veto_mask=1;  // No intervening loop.
      if (scenario==1) { live_mask=2; h.loop(); live_mask=3; }
      if (scenario==2) h.on_ota_global_state(ota::OTA_ERROR,0,0,source);
      if (scenario==3) h.on_ota_global_state(ota::OTA_ABORT,0,0,source);
      if (scenario==4) h.on_ota_global_state(ota::OTA_COMPLETED,100,0,source);
      if (scenario==5) { now_ms+=60000; assert(!h.cycle_hold(1,now_ms)); live_mask=veto_mask=0; }
      power=1800;
      h.on_safe_shutdown();
      if(saved) assert(written.power_house.last_w==1800);
      assert(saved==(scenario<2) && written.resume_mask==(scenario==0 ? 1 : scenario==1 ? 2 : 0));
      const auto count=write_calls;
      h.on_safe_shutdown();
      assert(write_calls==count);
    }
  }
}
"""
        compile_run(self, fixture() + "namespace ota = esphome::ota;\n" + main, duo=True)

    def test_ota_ownership_and_idle_control_loop(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
  ota_selected=true;
  ota::OTAComponent web, native;
  OpenQuattIncidentManager manager;
  manager.units[1].out.run_state = oq_incidents::RunState::STOPPED;
  manager.units[1].out.stop_confirmed = true;
  manager.units[1].out.running_confirmed = false;
  OpenQuattOtaHandoff handoff;
  handoff.set_incident_manager(&manager);
  handoff.set_background_ota(&web);
  ota_guard_reader = live_guard;
  live_mask = 1;
  for (int n=0; n<100; ++n) assert(!handoff.cycle_hold(1,now_ms));
  const auto idle_reads = guard_reads;
  handoff.on_ota_global_state(ota::OTA_STARTED,0,0,&web);
  assert(handoff.cycle_hold(1,now_ms) && guard_reads >= idle_reads + 2);
  handoff.on_ota_global_state(ota::OTA_COMPLETED,100,0,&native);
  assert(!saved && write_calls == 0 && !handoff.cycle_hold(1,now_ms));
  assert(idle_reads == 0);
  handoff.on_ota_global_state(ota::OTA_ABORT,0,0,&web);
  auto reads = guard_reads;
  assert(!handoff.cycle_hold(1,now_ms) && guard_reads == reads);
  handoff.on_ota_global_state(ota::OTA_STARTED,0,0,&web);
  handoff.on_ota_global_state(ota::OTA_COMPLETED,100,0,&web);
  assert(!saved && handoff.cycle_hold(1,now_ms));
  handoff.on_safe_shutdown();
  assert(saved && written.resume_mask == 1 && written.hp2_credit_ms == 240000);
  live_mask=0;
  assert(!handoff.cycle_hold(1,now_ms));
  live_mask=1;
  handoff.on_ota_global_state(ota::OTA_STARTED,0,0,&web);
  manager.units[1].out.run_state = oq_incidents::RunState::RUNNING;
  handoff.loop();
  manager.units[1].out.run_state = oq_incidents::RunState::STOPPED;
  live_mask=3;
  now_ms+=180000;
  handoff.on_ota_global_state(ota::OTA_COMPLETED,100,0,&web);
  handoff.on_safe_shutdown();
  assert(saved && written.resume_mask==1 && !written.hp2_credit_ms);
  manager.last_stop_ms=now_ms;
  live_mask=1;
  handoff.on_ota_global_state(ota::OTA_STARTED,0,0,&native);
  now_ms+=20000;
  handoff.on_ota_global_state(ota::OTA_COMPLETED,100,0,&native);
  handoff.on_safe_shutdown();
  assert(saved && written.resume_mask==1 && written.hp2_credit_ms==240000);
}
"""
        compile_run(self, fixture() + "namespace ota = esphome::ota;\n" + main, duo=True)

    def test_web_completion_rechecks_without_an_intervening_loop(self):
        main = r"""
using namespace esphome::openquatt_incident_manager;
int main() {
  ota_selected=true;
 ota::OTAComponent web, native;
 ota_guard_reader = live_guard;
 for (int scenario = 0; scenario < 5; ++scenario) {
   OpenQuattOtaHandoff handoff;
   handoff.set_background_ota(&web);
   auto* source = scenario == 3 ? &native : &web;
   now_ms = 1000; live_mask = 3;
   handoff.on_ota_global_state(ota::OTA_STARTED, 0, 0, source);
   if (scenario == 0) live_mask = 0;  // Guard loss after last loop, before deferred completion.
   if (scenario == 1) live_mask = 1;  // Keep the healthy peer.
   if (scenario == 2) { live_mask = 0; handoff.loop(); live_mask = 3; }  // Recovery cannot re-arm.
   if (scenario == 3) { now_ms += 20000; live_mask = 0; }  // Blocked native transfer has no live loop.
   if (scenario == 4) now_ms += 180000;  // A slow web upload with live measurements.
   const unsigned before = write_calls;
   handoff.on_ota_global_state(ota::OTA_COMPLETED, 100, 0, source);
   assert(!saved);
   handoff.on_safe_shutdown();
   const int expected = scenario == 1 ? 1 : scenario >= 3 ? 3 : 0;
   assert(write_calls == before + (expected != 0));
   assert(written.resume_mask == expected && saved == (expected != 0));
   live_mask = 3;
   if (scenario != 3) assert(!handoff.cycle_hold(1, now_ms));
 }
 OpenQuattOtaHandoff handoff;
 handoff.set_background_ota(&web);
 now_ms = 1000; live_mask = 3;
 handoff.on_ota_global_state(ota::OTA_STARTED, 0, 0, &web);
 handoff.on_ota_global_state(ota::OTA_COMPLETED, 100, 0, &web);
 handoff.on_safe_shutdown();
 assert(saved && written.resume_mask == 3);
}
"""
        compile_run(self, fixture() +
                    "namespace ota = esphome::ota;\n" + main)


if __name__ == "__main__":
    unittest.main()
