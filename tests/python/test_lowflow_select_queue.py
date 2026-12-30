"""Execute production write lambdas with the pinned ESPHome ModbusSelect::control.

The verified complete SDK select.cpp is compiled unchanged against small host
peripheral/queue stubs. This tests its real clear-before-lambda control path,
not a complete ESPHome/Modbus hub or hardware. Production command, incident and
normal defrost permission code is reused without replacing the safety gates.
"""
from pathlib import Path
import hashlib
import importlib.util
import os
import re
import tempfile
import textwrap
import unittest

from tests.python.test_manual_hp_start_runtime import fixture_prefix
from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process

ROOT = Path(__file__).resolve().parents[2]
SDK_VERSION = "2026.12.1"
SDK_SHA256 = "fffc44555ac975ab822e8f1666f0a939688ef2a4a9b155a30466c103edc4ae2f"


def sdk_select_source():
    """Locate an installed, explicitly verified SDK; never download or build it."""
    packages = []
    if os.environ.get("OQ_ESPHOME_PACKAGE"):
        packages.append(Path(os.environ["OQ_ESPHOME_PACKAGE"]))
    spec = importlib.util.find_spec("esphome")
    if spec and spec.origin:
        packages.append(Path(spec.origin).parent)
    # Support the repository's bootstrapped environment without depending on a
    # machine-specific cache or another checkout.
    packages.extend(ROOT.glob(".venv/lib/python*/site-packages/esphome"))
    for package in packages:
        source = package / "components/modbus_controller/select/modbus_select.cpp"
        metadata = package.parent / f"esphome-{SDK_VERSION}.dist-info/METADATA"
        if source.is_file() and metadata.is_file() and f"Version: {SDK_VERSION}\n" in metadata.read_text():
            data = source.read_bytes()
            if hashlib.sha256(data).hexdigest() == SDK_SHA256:
                return data
    raise AssertionError(f"Verified ESPHome {SDK_VERSION} modbus_select.cpp unavailable; set OQ_ESPHOME_PACKAGE to its package directory")


SDK_STUB = r'''#pragma once
#include "esphome/core/log.h"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace esphome {
template<class T> using optional = std::optional<T>;
namespace modbus {
using RegisterValues = std::vector<uint16_t>;
namespace helpers {
inline optional<int64_t> payload_to_number(std::span<const uint8_t> data, int, size_t, uint32_t) {
  return data.empty() ? std::nullopt : optional<int64_t>{data.front()};
}
inline void number_to_payload(RegisterValues& words, int64_t value, int) { words.push_back(static_cast<uint16_t>(value)); }
}
}
namespace modbus_controller {
class ModbusSelect {
 public:
  struct Frame { uint16_t address; uint16_t value; };
  using Transform = std::function<optional<std::string>(ModbusSelect*, int64_t, std::span<const uint8_t>)>;
  using WriteTransform = std::function<optional<int64_t>(ModbusSelect*, std::string, int64_t, modbus::RegisterValues&)>;
  std::vector<int64_t> mapping_;
  std::vector<std::string> options;
  optional<Transform> transform_func_;
  optional<WriteTransform> write_transform_func_;
  std::function<void(size_t)> on_publish;
  optional<size_t> state;
  std::vector<Frame> queue;
  unsigned clear_calls{0}, publish_calls{0};
  bool dispatched_{false}, accept_writes{true};
  int sensor_value_type{0}; size_t offset{0}; uint32_t bitmask{0xffff}; uint16_t start_address{0};
  bool optimistic_{true}, use_write_multiple_{false};
  void dump_config(); void parse_and_publish(std::span<const uint8_t> data); void control(size_t index);
  const char* option_at(size_t index) const { return options.at(index).c_str(); }
  const std::string& get_name() const { static const std::string name{"host select"}; return name; }
  bool has_state() const { return state.has_value(); }
  struct OptionRef {
    const std::string& value;
    std::string str() const { return value; }
  };
  OptionRef current_option() const { return {options.at(state.value())}; }
  void publish_state(size_t index) {
    state = index;
    ++publish_calls;
    if (on_publish) on_publish(index);
  }
  void publish_state(const std::string& value) {
    const auto it = std::find(options.begin(), options.end(), value);
    if (it != options.end()) publish_state(static_cast<size_t>(it - options.begin()));
  }
  void clear_dispatched_() { dispatched_=false; }
  bool dispatched() const { return dispatched_; }
  void clear_tx_queue_for_device() { ++clear_calls; queue.clear(); }
  void warn_write_buffer_deprecated_(const char*, uint16_t) {}
  unsigned entity_count() const { return 1; }
  uint16_t write_address() const { return start_address; }
  bool write_single_register(uint16_t address, uint16_t value) { dispatched_=true; if (!accept_writes) return false; queue.push_back({address,value}); return true; }
  bool write_multiple_registers(uint16_t address, const modbus::RegisterValues& values) { return !values.empty() && write_single_register(address,values[0]); }
};
}
}
'''

LOG_STUB = r'''#pragma once
#define ESP_LOGD(tag, ...) do { (void)(tag); } while (0)
#define ESP_LOGI(tag, ...) do { (void)(tag); } while (0)
#define ESP_LOGV(tag, ...) do { (void)(tag); } while (0)
#define ESP_LOGW(tag, ...) do { (void)(tag); } while (0)
inline unsigned sdk_errors = 0;
#define ESP_LOGE(tag, ...) do { (void)(tag); ++sdk_errors; } while (0)
#define ESPHOME_LOG_TAG(tag, value) static const char* const tag = value
#define LOG_SELECT(tag, ...) do { (void)(tag); } while (0)
#define LOG_STR(value) value
'''

MAIN = r'''
#include <cstdio>
#include "modbus_select.cpp"
using Select = esphome::modbus_controller::ModbusSelect;
using Gate = std::optional<int> (*)(Select*, int);
int failures = 0;
int ota_target = 0;
void require(bool condition, const char* label, int hp, int address, const char* cause, int attempt = -1) {
  if (!condition) { ++failures; std::fprintf(stderr,"%s HP%d register=%d fault=%s attempt=%d\n",label,hp+1,address,cause,attempt); }
}
void setup() {
  test_now_ms=100000;
  oq_enabled.state=true; oq_strategy_active_code=3; oq_control_mode_code=2;
  oq_manual_hp_active=oq_manual_hp_stop_requested=oq_commissioning_active=false;
  oq_cooling_stop_reason_code=0;
  oq_sources::hp1={};
#if OQ_TOPOLOGY_DUO
  oq_sources::hp2={};
#endif
  oq_boot_resume_runtime::ota_hold_reader=nullptr; oq_boot_resume_runtime::read_sources=nullptr; ota_target=0;
  oq_lowflow_fault_active=oq_water_temp_hard_trip_active=false;
  oq_incident_manager={}; hp1_odu_defrost={}; hp2_odu_defrost={};
  hp1_compressor_command_revalidation_required=hp2_compressor_command_revalidation_required=false;
  hp_generation.option="V2";
  hp1_is_online=hp2_is_online=true;
  hp1_odu_generation_detection_complete=hp2_odu_generation_detection_complete=true;
  hp1_generation_variant_code=hp2_generation_variant_code=static_cast<int>(oq_odu::Variant::V2_NEW_MODEL);
  hp1_set_working_mode.option=hp2_set_working_mode.option="Heating";
  hp1_compressor_level.selected=hp2_compressor_level.selected=8;
  oq_day_max_frequency_hz.state=90;
  oq_odu::RuntimeFrequencySnapshot snapshot;
  snapshot.variant=oq_odu::Variant::V2_NEW_MODEL; snapshot.heating.valid=true; snapshot.heating.level_count=21;
  snapshot.heating.hz={0,20,26,30,36,40,45,48,52,55,60,65,68,72,76,82,85,90,95,102,110};
  hp1_runtime_frequency_snapshot_storage=hp2_runtime_frequency_snapshot_storage=oq_odu::encode_runtime_frequency_snapshot(snapshot);
  for (auto* service : {&hp1_odu_defrost,&hp2_odu_defrost}) {
    service->cycle.observe_mode(2,test_now_ms); service->cycle.observe_bit(false,test_now_ms);
  }
}
Select select_for(int hp, int address, Gate gate) {
  Select select; select.start_address=static_cast<uint16_t>(address);
  select.optimistic_=address==3999 ? MODE_OPTIMISTIC : LEVEL_OPTIMISTIC;
  const int maximum=address==3999 ? 2 : 20;
  for (int value=0;value<=maximum;++value) { select.mapping_.push_back(value); select.options.push_back(address==3999 ? (value==0?"Standby":value==1?"Cooling":"Heating") : std::to_string(value)); }
  if (address == 3999) {
    select.mapping_.push_back(4);
    select.options.emplace_back("Manual defrost request");
    select.transform_func_ = hp == 0 ? read_mode0 : read_mode1;
  }
  select.write_transform_func_=Select::WriteTransform([gate](Select* item,std::string,int64_t value,esphome::modbus::RegisterValues&) -> std::optional<int64_t> { return gate(item,static_cast<int>(value)); });
  select.on_publish=[hp,address](size_t index) {
    if (address==1999) (hp==0?hp1_compressor_level:hp2_compressor_level).selected=index;
    else (hp==0?hp1_set_working_mode:hp2_set_working_mode).option =
        index == 3 ? "Manual defrost request" : index == 2 ? "Heating" : index == 1 ? "Cooling" : "Standby";
  };
  return select;
}
bool dispatch_allowed(int hp, int address, int value) {
  const uint8_t pdu[]{6,static_cast<uint8_t>(address>>8),static_cast<uint8_t>(address),0,static_cast<uint8_t>(value)};
  auto& service=hp==0?hp1_odu_defrost:hp2_odu_defrost;
  const auto calls=service.queue_clear_calls;
  const bool allowed=oq_command_runtime::queued_command(hp==0,pdu,sizeof(pdu));
  assert(service.queue_clear_calls==calls); // Dispatch guards must stay read-only.
  return allowed;
}
int main() {
  Gate gates[2][2]={{gate0,gate2},{gate1,gate3}};
  for (int hp = 0; hp < (OQ_TOPOLOGY_DUO ? 2 : 1); ++hp) {
    setup();
    auto mode = select_for(hp, 3999, gates[hp][0]);
    const uint8_t request[]{4};
    const uint8_t heating[]{2};
    const uint8_t unknown[]{5};
    const unsigned errors_before = sdk_errors;
    mode.parse_and_publish(request);
    require(mode.current_option().str() == "Manual defrost request",
            "UNRECOGNIZED_INITIAL_DEFROST_READBACK", hp, 3999, "first poll");
    mode.parse_and_publish(heating);
    mode.parse_and_publish(request);
    require(mode.current_option().str() == "Heating" && sdk_errors == errors_before,
            "DEFROST_READBACK_CHANGED_HEATING_OR_LOGGED_ERROR", hp, 3999, "running");
    mode.control(3);
    require(mode.queue.empty(), "DEFROST_WRITE_FROM_NORMAL_SELECT", hp, 3999, "running");
    mode.parse_and_publish(unknown);
    require(mode.current_option().str() == "Heating" && sdk_errors == errors_before + 1,
            "UNKNOWN_READBACK_LOST_DIAGNOSTIC", hp, 3999, "running");
  }
  for (int hp=0;hp<(OQ_TOPOLOGY_DUO?2:1);++hp) {
    setup();
    auto level=select_for(hp,1999,gates[hp][1]);
    auto& previous=hp==0?hp1_last_commanded_physical_level:hp2_last_commanded_physical_level;
    auto& reads=openquatt_modbus_shim::reads[hp];
    const auto& boot=*oq_incident_manager.boot_resume(hp+1);
    level.accept_writes=false; level.control(6);
    assert(reads.empty());
    level.accept_writes=true;
    oq_runtime_polling_paused.state=true; level.control(6);
    oq_runtime_polling_paused.state=false; level.control(0);
    assert(reads.empty());
    level.control(6);
    assert(reads.size()==1 && boot.level()==0);
    previous=6;
    reads.front()({}); reads.front()({6}); reads.front()({0,0}); reads.front()({0,7}); reads.front()({1,6});
    assert(boot.level()==0);
    level.control(7); previous=7;
    reads.front()({0,6});
    assert(reads.size()==1 && boot.level()==0);
    level.control(0); previous=0;
    reads.front()({0,6});
    assert(reads.size()==1 && boot.level()==0);
    level.control(6); previous=6;
    assert(reads.size()==2);
    reads.front()({0,6});  // Old start, same target after a stop.
    assert(boot.level()==0);
    reads.back()({0,6});
    assert(boot.level()==6 && oq_incident_manager.boot_resume(2-hp)->level()==0);
    for (auto reply : {std::vector<uint8_t>{0,0}, {0,7}, {6}, {0,6,0}}) {
      oq_incident_manager.observe_boot_readback(hp+1,1999,6,test_now_ms);
      reads.back()(reply);
      assert(boot.level()==0);  // A contradictory response also invalidates older evidence.
    }
    test_now_ms+=oq_boot_resume::COMMAND_FRESH_MS+1;
    reads.back()({0,6});
    assert(boot.level()==0);
  }
  // The regular R1999 polls at 108 s and 138 s straddle both the
  // takeover write and the 120 s deadline. Only a fresh reply can confirm it.
  for (int hp=0;hp<(OQ_TOPOLOGY_DUO?2:1);++hp) {
    enum Reply { MATCH, MISSING, WRONG, CANCELLED, SUPERSEDED, LATE, REJECTED, NO_MODE, RETRY };
    for (auto reply : {MATCH, MISSING, WRONG, CANCELLED, SUPERSEDED, LATE, REJECTED, NO_MODE, RETRY}) {
      setup();
      auto& boot=*oq_incident_manager.boot_resume(hp+1);
      auto& reads=openquatt_modbus_shim::reads[hp];
      reads.clear();
      auto& previous=hp==0?hp1_last_commanded_physical_level:hp2_last_commanded_physical_level;
      previous=8;
      auto level=select_for(hp,1999,gates[hp][1]);
      boot.begin(true,0);
      for (uint32_t t=18000;t<=108000;t+=10000) {
        boot.observe(3999,2,t);
        if ((t-18000)%30000==0) boot.observe(1999,8,t);
        boot.observe(2099,2,t);
        boot.observe(2103,52,t);
        assert(boot.update(t,{false,true,false,t<56000},t==108000)==(t==108000?8:0));
      }
      test_now_ms=110800;
#if OQ_TOPOLOGY_DUO
      auto& raw=hp==0?oq_sources::hp1:oq_sources::hp2;
#else
      auto& raw=oq_sources::hp1;
#endif
      raw.outside.observe(5,test_now_ms,true);
      raw.water_in.observe(30,test_now_ms,true);
      raw.water_out.observe(35,test_now_ms,true);
      raw.working_mode.observe(2,test_now_ms,true);
      raw.compressor_frequency.observe(52,test_now_ms,true);
      raw.defrost.observe(0,test_now_ms,true);
      raw.status_2119.observe(0,test_now_ms,true);
      auto& cycle=(hp==0?hp1_odu_defrost:hp2_odu_defrost).cycle;
      cycle.observe_mode(2,test_now_ms);
      cycle.observe_bit(false,test_now_ms);
      oq_boot_resume_runtime::minimum_flow_lph=400;
      oq_boot_resume_runtime::read_sources=[](uint64_t) {
        return oq_boot_resume_runtime::Sources{true,true,800,35,55,false,false,true};
      };
      boot.update(test_now_ms,{false,true},true);
      boot.expect(8);
      level.accept_writes=reply!=REJECTED;
      level.control(8);
      if (reply==REJECTED) {
        assert(reads.empty() && level.queue.empty());
        continue;
      }
      assert(reads.size()==1 && dispatch_allowed(hp,1999,8));
      const uint8_t read[]{3,7,207,0,1};
      assert(oq_command_runtime::queued_command(hp==0,read,sizeof(read)));
      if (reply==CANCELLED) boot.cancel();
      if (reply==SUPERSEDED) boot.expect(7);
      test_now_ms=reply==LATE?120000:111000;
      const bool correct=reply==MATCH || reply==NO_MODE || reply==RETRY;
      if (reply!=MISSING) reads.front()({0,static_cast<uint8_t>(correct?8:7)});
      if (reply==CANCELLED || reply==SUPERSEDED || reply==LATE) assert(boot.level()==8);
      if (reply==WRONG) assert(boot.stop_required(test_now_ms));
      if (reply==RETRY) assert(dispatch_allowed(hp,1999,8));  // Invalidate the earlier confirmation.
      if (reply!=LATE) {
        if (reply!=NO_MODE) {
          boot.poll(3999);
          boot.observe(3999,2,117900);
        }
        boot.update(118000,{false,true},true);
      }
      assert(boot.stop_required(120000)==(reply!=MATCH));
    }
  }
  const char* causes[]{"lowflow","water-trip","STOPPING","STOP_UNCONFIRMED","telemetry-fault"};
  for (int hp=0;hp<(OQ_TOPOLOGY_DUO?2:1);++hp) for (int which=0;which<2;++which) {
    const int address=which==0?3999:1999;
    for (int fault=0;fault<5;++fault) {
      setup(); auto& engine=oq_incident_manager.engines[hp]; auto& service=hp==0?hp1_odu_defrost:hp2_odu_defrost;
      if (fault==0) oq_lowflow_fault_active=true;
      if (fault==1) oq_water_temp_hard_trip_active=true;
      if (fault==2 || fault==3) {
        engine.observe_run({test_now_ms,true,true,false,true,90.0F}); assert(engine.request_stop(test_now_ms));
        if (fault==3) { test_now_ms+=60000; assert(!engine.request_stop(test_now_ms)); }
        assert(engine.outputs().run_state==(fault==2?oq_incidents::RunState::STOPPING:oq_incidents::RunState::STOP_UNCONFIRMED));
      }
      service.cycle.observe_mode(2,fault==4?1000:test_now_ms); service.cycle.observe_bit(false,fault==4?1000:test_now_ms);
      assert(!oq_incident_manager.boot_resume(hp+1)->pending(test_now_ms));
      assert(!oq_boot_resume_runtime::ota_hold(hp==0));
      auto select=select_for(hp,address,gates[hp][which]);
      select.control(0);
      require(select.queue.size()==1 && select.queue[0].value==0,"INITIAL_ZERO_MISSING",hp,address,causes[fault]);
      for (int attempt=0;attempt<3;++attempt) {
        // Repeated positive requests must replace the pending stop with another
        // zero after the real SDK has already cleared the prior queue entry.
        service.cycle.request(test_now_ms); service.forced_write_pending_=true;
        const int positive=which==0 ? (attempt==0?1:2) : (attempt==0?1:attempt==1?17:20);
        const auto clears=select.clear_calls;
        select.control(static_cast<size_t>(positive));
        require(select.clear_calls==clears+1,"SDK_CLEAR_ORDER_NOT_EXERCISED",hp,address,causes[fault],attempt);
        require(select.queue.size()==1 && select.queue[0].address==address && select.queue[0].value==0,
                "SAFETY_ZERO_REMOVED_BY_POSITIVE_SELECT",hp,address,causes[fault],attempt);
        const auto& level=hp==0?hp1_compressor_level:hp2_compressor_level;
        const auto& mode=hp==0?hp1_set_working_mode:hp2_set_working_mode;
        require(address==1999 ? level.selected==0 : mode.option=="Standby",
                "SAFETY_ZERO_STATE_MISMATCH",hp,address,causes[fault],attempt);
        require(service.cycle.interrupted && !service.forced_write_pending_,"SAFETY_HOOK_NOT_RUN",hp,address,causes[fault],attempt);
        require((hp==0?hp1_compressor_command_revalidation_required:hp2_compressor_command_revalidation_required),"REVALIDATION_NOT_SET",hp,address,causes[fault],attempt);
        require(!dispatch_allowed(hp,address,positive),"POSITIVE_DISPATCH_ALLOWED",hp,address,causes[fault],attempt);
        if (!select.queue.empty()) require(dispatch_allowed(hp,address,select.queue[0].value),"ZERO_DISPATCH_REJECTED",hp,address,causes[fault],attempt);
      }
      // Clearing the fault/incident restores ordinary valid commands; replacement
      // must not install a sticky global zero or bypass the queued command check.
      oq_lowflow_fault_active=oq_water_temp_hard_trip_active=false; engine=oq_incidents::HpIncidentEngine{};
      service.cycle=oq_defrost::Cycle{}; service.cycle.observe_mode(2,test_now_ms); service.cycle.observe_bit(false,test_now_ms);
      const int recovered=which==0?2:8; select.control(static_cast<size_t>(recovered));
      require(select.queue.size()==1 && select.queue[0].value==recovered,"RECOVERY_POSITIVE_NOT_QUEUED",hp,address,causes[fault]);
      require(dispatch_allowed(hp,address,recovered),"RECOVERY_DISPATCH_REJECTED",hp,address,causes[fault]);
      require(address==1999 ? (hp==0?hp1_compressor_level:hp2_compressor_level).selected==8
                           : (hp==0?hp1_set_working_mode:hp2_set_working_mode).option=="Heating",
              "RECOVERY_STATE_MISMATCH",hp,address,causes[fault]);
    }
    // Refusal by the hub must not publish a stop that was never accepted, or
    // fall through to the SDK's default positive write. A retry must recover.
    for (const bool fault : {false,true}) {
      setup(); oq_lowflow_fault_active=fault;
      auto refused=select_for(hp,address,gates[hp][which]); refused.accept_writes=false;
      for (int request : {0,which==0?2:8}) {
        refused.control(static_cast<size_t>(request));
        require(refused.queue.empty() && refused.publish_calls==0,"REFUSED_WRITE_PUBLISHED_OR_QUEUED",hp,address,"hub-refusal");
        require(address==1999 ? (hp==0?hp1_compressor_level:hp2_compressor_level).selected==8
                             : (hp==0?hp1_set_working_mode:hp2_set_working_mode).option=="Heating",
                "REFUSED_WRITE_CHANGED_STATE",hp,address,"hub-refusal");
      }
      refused.accept_writes=true; refused.control(which==0?2:8);
      require(refused.queue.size()==1 && refused.queue[0].value==(fault?0:which==0?2:8) && refused.publish_calls==1,
              "REFUSED_WRITE_RETRY_FAILED",hp,address,"hub-refusal");
    }
    // All allowed mapping values publish the matching option exactly once.
    setup(); auto accepted=select_for(hp,address,gates[hp][which]);
    for (int value=0;value<=(which==0?2:17);++value) {
      const auto publications=accepted.publish_calls; accepted.control(static_cast<size_t>(value));
      require(accepted.queue.size()==1 && accepted.queue[0].value==value && accepted.publish_calls==publications+1,
              "ACCEPTED_FRAME_OR_PUBLICATION_MISMATCH",hp,address,"allowed");
      require(address==1999 ? (hp==0?hp1_compressor_level:hp2_compressor_level).selected==static_cast<size_t>(value)
                           : (hp==0?hp1_set_working_mode:hp2_set_working_mode).option==accepted.options[value],
              "ACCEPTED_STATE_MISMATCH",hp,address,"allowed");
    }
    // Ordinary defrost ownership is a rejection, not a safety-stop replacement.
    setup(); auto& service=hp==0?hp1_odu_defrost:hp2_odu_defrost;
    auto select=select_for(hp,address,gates[hp][which]); select.control(0);
    service.cycle.observe_bit(true,test_now_ms); service.cycle.phase=oq_defrost::Phase::ACTIVE;
    select.control(which==0?2:8);
    require(select.queue.empty(),"ORDINARY_DEFROST_BECAME_ZERO_WRITE",hp,address,"ordinary-defrost");
    // A short stale-telemetry gap preserves ownership; it is not yet a safety fault.
    setup(); auto& stale=hp==0?hp1_odu_defrost:hp2_odu_defrost;
    auto gap=select_for(hp,address,gates[hp][which]); gap.control(0); test_now_ms+=45000;
    assert(!stale.cycle.fresh(test_now_ms) && !stale.cycle.telemetry_fault(test_now_ms));
    gap.control(which==0?2:8); require(gap.queue.empty(),"ORDINARY_GAP_BECAME_ZERO_WRITE",hp,address,"short-gap");
    if (which==1) {
      setup(); auto cap=select_for(hp,address,gates[hp][which]); cap.control(0); cap.control(20);
      require(cap.queue.empty(),"FREQUENCY_REJECTION_BECAME_ZERO_WRITE",hp,address,"frequency-cap");
    }
    // The dew veto is an ordinary cooling rejection. It must not be promoted
    // to the latched hard-stop outcome used by the queue-replacement fix.
    setup(); auto dew=select_for(hp,address,gates[hp][which]); dew.control(0);
    (hp==0?hp1_set_working_mode:hp2_set_working_mode).option="Cooling";
    oq_cooling_stop_reason_code=oq_cooling::WATER_STOP_DEW;
    dew.control(which==0?1:8);
    require(dew.queue.empty(),"DEW_REJECTION_BECAME_ZERO_WRITE",hp,address,"dew-stop");
    // Ownership gates precede the hard-stop decision. Even a later fault must
    // not synthesize a zero while the existing boot/OTA gate still owns writes.
    setup(); auto bootSelect=select_for(hp,address,gates[hp][which]); bootSelect.control(0);
    auto& boot=oq_incident_manager.boot[hp]; boot.begin(true,test_now_ms);
    auto& bootService=hp==0?hp1_odu_defrost:hp2_odu_defrost;
    bootService.cycle.observe_mode(2,1000); bootService.cycle.observe_bit(false,1000);
    assert(bootService.cycle.telemetry_fault(test_now_ms));
    for (int request : {which==0?2:8,0}) {
      bootSelect.control(static_cast<size_t>(request));
      require(boot.pending(test_now_ms),"BOOT_OWNERSHIP_LOST",hp,address,"boot-pending");
      require(bootSelect.queue.empty(),"BOOT_REJECTION_BECAME_ZERO_WRITE",hp,address,"boot-pending");
      require(!dispatch_allowed(hp,address,0),"BOOT_ZERO_DISPATCH_ALLOWED",hp,address,"boot-pending");
    }
    setup(); auto otaSelect=select_for(hp,address,gates[hp][which]); otaSelect.control(0);
    ota_target=hp+1; oq_boot_resume_runtime::ota_hold_reader=[](uint8_t unit,uint32_t){return unit==ota_target;};
    oq_lowflow_fault_active=true;
    for (int request : {which==0?2:8,0}) {
      otaSelect.control(static_cast<size_t>(request));
      require(otaSelect.queue.empty(),"OTA_REJECTION_BECAME_ZERO_WRITE",hp,address,"ota-hold");
      require(!dispatch_allowed(hp,address,0),"OTA_ZERO_DISPATCH_ALLOWED",hp,address,"ota-hold");
    }
  }
  if (failures) std::fprintf(stderr,"TOTAL_QUEUE_REGRESSION_FAILURES=%d\n",failures);
  return failures?1:0;
}
'''


class LowflowSelectQueueTest(unittest.TestCase):
    def test_real_sdk_control_preserves_queued_safety_stop(self):
        sdk_source = sdk_select_source()
        yaml = (ROOT / "openquatt/oq_HP_io.yaml").read_text()
        bodies = []
        readbacks = []
        optimistic = []
        for suffix in ("set_working_mode", "compressor_level"):
            section = yaml[yaml.index("id: ${hp_id}_" + suffix + "\n"):]
            section = section.split("\n  - platform:", 1)[0]
            optimistic.append(re.search(r"    optimistic: (true|false)\n", section).group(1))
            mapping = re.findall(r'      "([^"]+)": (\d+)\n', section)
            expected = [(name, str(index)) for index, name in enumerate(
                ("Standby", "Cooling", "Heating") if suffix == "set_working_mode" else map(str, range(21)))]
            if suffix == "set_working_mode":
                expected.append(("Manual defrost request", "4"))
                readback = textwrap.dedent(section.split("    lambda: |-\n", 1)[1].split("    optionsmap:", 1)[0])
                for hp in (1, 2):
                    body = readback.replace("${hp_index}", str(hp))
                    readbacks.append(
                        f"std::optional<std::string> read_mode{hp - 1}(esphome::modbus_controller::ModbusSelect* item, "
                        f"int64_t x, std::span<const uint8_t>) {{\n{body}\n}}"
                    )
            self.assertEqual(mapping, expected, "Normal modes use indices equal to register values")
            match = re.search(r"    write_lambda: \|-\n((?:      [^\n]*\n|\n)+)", section)
            self.assertIsNotNone(match, suffix)
            body = textwrap.dedent(match.group(1))
            for hp in (1, 2):
                bodies.append(body.replace("${hp_id}", "hp" + str(hp)).replace("${hp_index}", str(hp)))
        gates = "\n".join("std::optional<int> gate%d(esphome::modbus_controller::ModbusSelect* item, int value) {\n%s\n}" % (index, body)
                          for index, body in enumerate(bodies))
        prefix = fixture_prefix(real_incidents=True)
        main = MAIN.replace("MODE_OPTIMISTIC", optimistic[0]).replace("LEVEL_OPTIMISTIC", optimistic[1])
        unit = '\n'.join(('#include "modbus_select.h"', prefix, gates, *readbacks, main))
        args = compiler_command("-std=c++20", "-I", str(ROOT), "-I", str(ROOT / "openquatt"))
        with tempfile.TemporaryDirectory(prefix="openquatt-select-queue-") as directory:
            root = Path(directory)
            (root / "esphome/core").mkdir(parents=True)
            (root / "esphome/core/log.h").write_text(LOG_STUB)
            (root / "modbus_select.h").write_text(SDK_STUB)
            (root / "modbus_select.cpp").write_bytes(sdk_source)
            source, binary = root / "test.cpp", root / "test"
            source.write_text(unit)
            for duo in (False, True):
                with self.subTest(duo=duo):
                    built = run_process(args + ["-DOQ_TOPOLOGY_DUO=" + str(int(duo)), "-I", str(root), str(source), "-o", str(binary)], timeout=COMPILE_TIMEOUT_SECONDS, capture_output=True, text=True)
                    self.assertEqual(built.returncode, 0, built.stderr)
                    result = run_process([str(binary)], timeout=RUN_TIMEOUT_SECONDS, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
