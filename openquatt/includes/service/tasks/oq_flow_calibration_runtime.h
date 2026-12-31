#pragma once

#include <cstdio>
#include <string>

#include "esp_idf_version.h"
#include "esp_mac.h"
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "psa/crypto.h"
#else
#include "mbedtls/sha256.h"
#endif
#include "nvs.h"
#include "oq_flow_calibration_backup_http.h"
#include "oq_flow_calibration_curve.h"
#include "oq_flow_calibration_input.h"
#include "../../boiler/oq_otb_telemetry.h"
#include "../../control/oq_boiler_only_runtime.h"
#include "../../control/oq_sensor_source_runtime.h"
#include "../oq_service_runtime.h"

namespace oq_flow_calibration {

class Runtime {
 public:
  bool running() const {
    return oq_commissioning::task_active(id(oq_commissioning_active), id(oq_commissioning_task_code),
                                         oq_commissioning::TASK_FLOW_CALIBRATION);
  }

  bool confirmed_pump_only(uint32_t otb_status_timeout_ms) const {
    const auto now = oq_sources::monotonic_ms();
    return running() && id(oq_control_mode_code) == 100 && safe_(now) &&
           boiler_idle_confirmed_(static_cast<uint32_t>(now), otb_status_timeout_ms);
  }

  float remaining_seconds(uint64_t poll_ms) const {
    return running() ? static_cast<float>(sweep_.remaining_seconds(oq_sources::monotonic_ms(), poll_ms)) : NAN;
  }

  void start() {
    const auto now = oq_sources::monotonic_ms();
    if (running()) return;
    if (id(oq_commissioning_request_pending) || id(oq_commissioning_task_code) != oq_commissioning::TASK_NONE) {
      publish_("REFUSED: BUSY");
      return;
    }
    if (!id(oq_commissioning_active) || id(oq_control_mode_code) != 100) {
      publish_("REFUSED: not CM100");
      return;
    }
    if (!safe_(now)) {
      publish_("REFUSED: heat sources must be idle and outside units online");
      return;
    }

    sweep_.start(context_(), now);
    route_ = 0;
    id(oq_commissioning_task_code) = oq_commissioning::TASK_FLOW_CALIBRATION;
    id(oq_commissioning_abort_requested) = false;
    id(oq_commissioning_state_code) = oq_commissioning::TASK_STATE_FLOW_SETTLE;
    id(oq_flow_calibration_ipwm) = sweep_.target();
    publish_step_();
    oq_service_status::set_commissioning("FLOW CALIBRATION RUNNING");
  }

  void abort() {
    if (running()) {
      finish_("ABORTED", oq_commissioning::TASK_STATE_ABORT, !id(oq_commissioning_abort_requested));
    }
  }

  void tick() {
    if (!running()) return;
    const auto now = oq_sources::monotonic_ms();
    if (id(oq_commissioning_abort_requested) || id(oq_control_mode_code) != 100) {
      finish_("ABORTED", oq_commissioning::TASK_STATE_ABORT, false);
      return;
    }
    if (!safe_(now)) {
      finish_("FAILED: unsafe circulation conditions or outside unit unavailable", oq_commissioning::TASK_STATE_FAILED,
              false);
      return;
    }
    if (context_() != sweep_.curve().context) {
      finish_("FAILED: flow settings changed", oq_commissioning::TASK_STATE_FAILED);
      return;
    }

    auto& sources = oq_sensor_source::runtime();
    const auto sample = sources.postflow_sample(now);
    const bool command =
        sample.pumps == PUMP_MASK && sample.confirmed_pwm == sweep_.target() && command_since_(sweep_.step_since());
    const auto feedback = feedback_(sweep_.command_age_ms(now));
    bool silent_local_meter = false;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    silent_local_meter =
        !sample.invalid && silent_controller_meter(sample.route, OQ_TOPOLOGY_DUO, oq_sources::controller_flow, now);
#endif
    float lph = NAN;
    if (command && !sample.invalid && (silent_local_meter || sample.flow.fresh(now, 15000))) {
      if (route_ && sample.route != route_) {
        finish_("FAILED: flow source changed", oq_commissioning::TASK_STATE_FAILED);
        return;
      }
      route_ = sample.route;
      // The circulation receipt uses the lower of two fresh readings for
      // the shared Duo circuit. The normal display can prefer the higher one.
      if (!silent_local_meter) lph = sample.flow.value;
    }

    switch (sweep_.sample(now, command, sample.flow.received_ms, lph, sample.newest_ms, feedback, silent_local_meter)) {
      case Progress::WAITING:
        return;
      case Progress::NEXT:
        id(oq_flow_calibration_ipwm) = sweep_.target();
        publish_step_();
        return;
      case Progress::COMPLETE:
        if (save_(sweep_.curve())) {
          finish_("DONE", oq_commissioning::TASK_STATE_DONE);
        } else {
          finish_("FAILED: could not save curve", oq_commissioning::TASK_STATE_FAILED);
        }
        return;
      case Progress::PUMP_FAULT:
        finish_("FAILED: pump fault", oq_commissioning::TASK_STATE_FAILED, false);
        return;
      case Progress::TIMEOUT: {
        const char* cause = !command || feedback != Feedback::RUNNING ? "pump unconfirmed"
                            : !std::isfinite(lph)                     ? "missing flow"
                                                                      : "unstable flow";
        char message[48];
        std::snprintf(message, sizeof(message), "FAILED: %s (iPWM %d)", cause, sweep_.target());
        finish_(message, oq_commissioning::TASK_STATE_FAILED);
        return;
      }
      case Progress::IMPLAUSIBLE:
        finish_("FAILED: flow response does not follow pump steps", oq_commissioning::TASK_STATE_FAILED);
        return;
    }
  }

  std::string flow_path() const {
    if (use_curve_) return "Emergency pump curve";
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    return std::string(id(oq_q_flow_source).current_option());
#else
    return "Auto";
#endif
  }

  void select_flow_path(const std::string& path) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    clear_emergency_command_();
    if (path == "Emergency pump curve") {
      const auto& curve = stored_();
      use_curve_ = curve.valid() && curve.context == context_();
    } else {
      auto call = id(oq_q_flow_source).make_call();
      call.set_option(path);
      call.perform();
      use_curve_ = false;
    }
    publish_emergency_("IDLE");
    id(flow_rate_selected).update();
    id(oq_flow_path).publish_state(flow_path());
#endif
  }

  int emergency_pwm(bool circulation_allowed, float setpoint_lph) {
    if (!use_curve_) return 0;
    const auto& curve = stored_();
    if (curve.context != context_()) {
      use_curve_ = false;
      recheck_pumps();
      publish_emergency_("BLOCKED_CURVE");
      return 0;
    }
    if (!circulation_allowed) {
      if (emergency_command_) recheck_pumps();
      publish_emergency_("IDLE");
      return 0;
    }

    const int pwm = curve.ipwm_for_flow(setpoint_lph);
    if (pwm == 1000) {
      if (emergency_command_) recheck_pumps();
      publish_emergency_("OUT_OF_RANGE");
      return 0;
    }
    if (pwm != emergency_command_) {
      emergency_command_ = pwm;
      emergency_command_since_ = oq_sources::monotonic_ms();
      id(flow_rate_selected).update();
    }
    char message[20];
    std::snprintf(message, sizeof(message), "ACTIVE %d", pwm);
    publish_emergency_(message);
    return pwm;
  }

  bool cooling_target() const {
    const int mode = id(oq_control_mode_code);
    return mode == 5 || (mode == 1 && id(oq_enabled).state && id(cooling_enable_selected).state &&
                         id(cooling_request_active).state && id(cooling_permitted_core).state);
  }

  bool emergency_selected() const { return use_curve_; }

  bool uses_emergency_minimum_flow() const {
    const int mode = id(oq_control_mode_code);
    return use_curve_ && mode >= 0 && mode <= 5 && mode != 4 && id(oq_cm_override).current_option() == "Auto" &&
           (!oq_boiler_only_runtime::requested() || cooling_target()) && !id(oq_boiler_output_request) &&
           !id(boiler_active).state;
  }

  float minimum_interlock_flow() {
    if (!uses_emergency_minimum_flow()) return id(flow_rate_measured).has_state() ? id(flow_rate_measured).state : NAN;
    // The target alone is not proof of circulation. Only estimate from the
    // fresh, matching readbacks and healthy pump feedback used by estimate().
    return confirmed_command_flow(emergency_command_, emergency_command_since_);
  }

  // Keep the source tag with the published sample, even between control ticks.
  bool selected_from_curve() const { return selected_from_curve_; }

  EffectiveFlow select_flow(float measured) {
    selected_from_curve_ = emergency_command_ && uses_emergency_minimum_flow();
    return effective_flow(selected_from_curve_, measured, selected_from_curve_ ? minimum_interlock_flow() : NAN);
  }

  void recheck_pumps() {
    clear_emergency_command_();
    id(flow_rate_selected).update();
  }

  float start_flow_lph(uint64_t now, float mismatch_threshold_lph) {
    if (uses_emergency_minimum_flow()) return minimum_interlock_flow();
    return oq_sensor_source::runtime().circulation_flow_lph(now, mismatch_threshold_lph);
  }

  float confirmed_command_flow(int pwm, uint64_t since_ms) {
    if (!pwm || id(oq_flow_last_pwm) != pwm) return NAN;
    const auto now = oq_sources::monotonic_ms();
    const auto confirmed = [&](const oq_sources::HeatPumpReceipts& hp, uint32_t feedback_ms) {
      return pump_confirmed_since(since_ms, now, hp.pump_pwm.received_ms, hp.status_2108.received_ms,
                                  millis() - feedback_ms);
    };
    if (!confirmed(oq_sources::hp1, id(hp1_pump_feedback_last_update_ms))) return NAN;
#if OQ_TOPOLOGY_DUO
    if (!confirmed(oq_sources::hp2, id(hp2_pump_feedback_last_update_ms))) return NAN;
#endif
    return estimate(pwm);
  }

  std::string emergency_range() {
    const auto& curve = stored_();
    if (!curve.valid() || curve.context != context_()) return "—";
    char range[48];
    std::snprintf(range, sizeof(range), "%.0f-%.0f", curve.minimum(), curve.lph.back());
    return range;
  }

  std::string points() {
    const auto& curve = stored_();
    if (!curve.valid()) return "—";
    std::string result;
    for (size_t i = curve.first(); i < POINT_COUNT; ++i) {
      char point[32];
      std::snprintf(point, sizeof(point), "%s%d=%.0f", result.empty() ? "" : ", ",
                    FIRST_IPWM - static_cast<int>(i) * IPWM_STEP, curve.lph[i]);
      result += point;
    }
    return result;
  }

  BackupHttpState::Response backup_state() {
    const auto& curve = stored_();
    BackupHttpState::Response response{};
    std::array<char, BACKUP_CURVE_LENGTH + 1> encoded{'-'};
    if (curve.valid() && curve.context == context_()) encoded = encode_curve_backup(curve, backup_device_id_());
    std::snprintf(response.data(), response.size(), "%s%s;%s", backup_token_.data(), backup_status_, encoded.data());
    return response;
  }

  void restore_backup(std::string_view request) {
    if (request.size() <= BACKUP_REQUEST_ID_LENGTH || request[BACKUP_REQUEST_ID_LENGTH] != ':') return;
    const auto token = request.substr(0, BACKUP_REQUEST_ID_LENGTH);
    uint32_t word;
    if (!read_backup_hex(token.substr(0, BACKUP_HEX_WIDTH), word) ||
        !read_backup_hex(token.substr(BACKUP_HEX_WIDTH), word))
      return;
    std::memcpy(backup_token_.data(), token.data(), token.size());

    Curve candidate{};
    const auto decoded =
        decode_curve_backup(request.substr(BACKUP_REQUEST_ID_LENGTH + 1), backup_device_id_(), candidate);
    if (decoded == BackupDecode::DEVICE_MISMATCH) {
      backup_status_ = ":controller";
    } else if (decoded == BackupDecode::INVALID) {
      backup_status_ = ":invalid";
    } else if (running() || use_curve_) {
      backup_status_ = ":busy";
    } else if (candidate.context != context_()) {
      backup_status_ = ":incompatible";
    } else {
      const auto& saved = stored_();
      const bool unchanged = saved.context == candidate.context &&
                             std::memcmp(saved.lph.data(), candidate.lph.data(), sizeof(candidate.lph)) == 0;
      backup_status_ = (unchanged || save_(candidate)) ? ":saved" : ":storage";
    }
  }

  float estimate(int expected_pwm = 0) {
    const auto& curve = stored_();
    if (!curve.valid() || curve.context != context_() || id(boiler_active).state) return NAN;
    const auto now = oq_sources::monotonic_ms();
    const auto& hp1 = oq_sources::hp1;
    if (feedback_() != Feedback::RUNNING || !pump_running_(hp1, id(hp1_is_online), now) ||
        (expected_pwm && hp1.pump_pwm.value != expected_pwm) || hp1.pump_pwm.value != id(hp1_pump_speed).state)
      return NAN;
#if OQ_TOPOLOGY_DUO
    const auto& hp2 = oq_sources::hp2;
    if (!pump_running_(hp2, id(hp2_is_online), now) || hp2.pump_pwm.value != hp1.pump_pwm.value ||
        hp2.pump_pwm.value != id(hp2_pump_speed).state)
      return NAN;
#endif
    return curve.estimate(static_cast<int>(hp1.pump_pwm.value));
  }

 private:
  static constexpr uint8_t PUMP_MASK = OQ_TOPOLOGY_DUO ? 3 : 1;
  static constexpr char NVS_KEY[] = "oq_flow_curve";
  Sweep sweep_{};
  uint8_t route_ = 0;
  bool loaded_ = false;
  Curve saved_{};
  std::array<char, BACKUP_REQUEST_ID_LENGTH + 1> backup_token_{};
  const char* backup_status_ = "";
  bool use_curve_ = false;
  bool selected_from_curve_ = false;
  int emergency_command_ = 0;
  uint64_t emergency_command_since_ = 0;

  void clear_emergency_command_() {
    emergency_command_ = 0;
    emergency_command_since_ = 0;
  }

  static void publish_emergency_(const char* status) {
    if (id(oq_flow_emergency_status_value) == status) return;
    id(oq_flow_emergency_status_value) = status;
    ESP_LOGI("quatt.flow_emergency", "%s", status);
  }

  static uint32_t context_() {
    uint32_t hash = 2166136261U;
    const auto add = [&](uint32_t value) { hash = (hash ^ value) * 16777619U; };
    add(OQ_TOPOLOGY_DUO);
    add(id(flow_source).active_index().value_or(255));
#if OQ_TOPOLOGY_DUO
    add(id(oq_duo_outdoor_flow_mode).active_index().value_or(255));
    if (id(oq_duo_outdoor_flow_mode).current_option() != "Flowmeter HP1" &&
        id(oq_duo_outdoor_flow_mode).current_option() != "Flowmeter HP2")
      add(1U);  // Recalibrate prototype curves made before conservative aggregation.
#endif
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    add(id(hp_generation).active_index().value_or(255));
    add(id(oq_q_flow_source).active_index().value_or(255));
    add(id(oq_controller_flow_meter).active_index().value_or(255));
    const float calibration = id(oq_custom_flow_pulses_per_liter).state;
    if (id(oq_controller_flow_meter).current_option() == "Custom" && std::isfinite(calibration)) {
      add(static_cast<uint32_t>(std::lround(calibration * 10.0f)));
    }
#endif
    return hash;
  }

  static bool idle_(const oq_sources::HeatPumpReceipts& hp, bool online, int applied, uint64_t now) {
    return online && applied == 0 && hp.compressor_frequency.fresh(now, 15000) &&
           hp.compressor_frequency.value <= 0.5f && hp.working_mode.fresh(now, 15000) &&
           hp.working_mode.value == 0.0f && hp.defrost.fresh(now, 15000) && hp.defrost.value == 0.0f;
  }

  static bool safe_(uint64_t now) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (id(otb_dhw_active).has_state() && id(otb_dhw_active).state) return false;
#endif
    if (id(oq_cm_override).current_option() != "Auto" || id(oq_water_temp_hard_trip_active) ||
        id(oq_system_water_temp_hard_trip_active) || id(oq_runtime_polling_paused).state || id(oq_cm_frost_prev) ||
        id(oq_boiler_output_request) || id(boiler_active).state ||
        !idle_(oq_sources::hp1, id(hp1_is_online), id(hp1_last_applied_level), now))
      return false;
#if OQ_TOPOLOGY_DUO
    if (!idle_(oq_sources::hp2, id(hp2_is_online), id(hp2_last_applied_level), now)) return false;
#endif
    return true;
  }

  static bool boiler_idle_confirmed_(uint32_t now_ms, uint32_t status_timeout_ms) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (!id(oq_aux_heat_source_present).state) return true;
    const auto& connection = id(oq_boiler_connection);
    if (!connection.has_state()) return false;
    if (connection.current_option() == "R1") return true;
    if (connection.current_option() != "OpenTherm" || !id(oq_otb_link_available_state)) return false;

    const auto& telemetry = oq_otb::telemetry_state;
    const auto status = telemetry.field_receipt(oq_otb::FIELD_STATUS);
    return status.valid && telemetry.field_is_fresh(oq_otb::FIELD_STATUS, now_ms, status_timeout_ms) &&
           !oq_otb::status_may_deliver_cv_heat(status.value) && (status.value & oq_otb::kDhwActiveStatus) == 0;
#else
    (void)now_ms;
    (void)status_timeout_ms;
    return true;
#endif
  }

  static bool command_since_(uint64_t since) {
    if (oq_sources::hp1.pump_pwm.received_ms < since) return false;
#if OQ_TOPOLOGY_DUO
    if (oq_sources::hp2.pump_pwm.received_ms < since) return false;
#endif
    return true;
  }

  static bool pump_running_(const oq_sources::HeatPumpReceipts& hp, bool online, uint64_t now) {
    return online && hp.pump_pwm.fresh(now, 45000) && hp.status_2108.fresh(now, 15000) &&
           (static_cast<uint16_t>(hp.status_2108.value) & 0x0800U);
  }

  static Feedback feedback_(uint64_t command_age_ms = UINT64_MAX) {
    const auto now = millis();
    auto result =
        pump_feedback(id(hp1_pump_ipwm_feedback_raw).state, id(hp1_pump_feedback_last_update_ms), now, command_age_ms);
#if OQ_TOPOLOGY_DUO
    result = std::min(result, pump_feedback(id(hp2_pump_ipwm_feedback_raw).state, id(hp2_pump_feedback_last_update_ms),
                                            now, command_age_ms));
#endif
    return result;
  }

  static const BackupDeviceId& backup_device_id_() {
    static const auto device_id = []() -> BackupDeviceId {
      std::array<uint8_t, 6> mac{};
      if (esp_efuse_mac_get_default(mac.data()) != ESP_OK || (mac.front() & 1U) ||
          std::all_of(mac.begin(), mac.end(), [](uint8_t octet) { return octet == 0; }))
        return {};

      constexpr std::string_view domain = "OpenQuatt flow calibration backup v2";
      alignas(32) std::array<uint8_t, domain.size() + mac.size()> input{};
      std::memcpy(input.data(), domain.data(), domain.size());
      std::memcpy(input.data() + domain.size(), mac.data(), mac.size());
      alignas(32) std::array<uint8_t, 32> digest{};
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
      size_t digest_length = 0;
      if (psa_hash_compute(PSA_ALG_SHA_256, input.data(), input.size(), digest.data(), digest.size(), &digest_length) !=
              PSA_SUCCESS ||
          digest_length != digest.size())
        return {};
#else
      if (mbedtls_sha256(input.data(), input.size(), digest.data(), 0) != 0) return {};
#endif

      constexpr char hex[] = "0123456789abcdef";
      BackupDeviceId encoded{};
      for (size_t i = 0; i < encoded.size() / 2; ++i) {
        encoded[2 * i] = hex[digest[i] >> 4];
        encoded[2 * i + 1] = hex[digest[i] & 15];
      }
      return encoded;
    }();
    return device_id;
  }

  static bool read_(nvs_handle_t handle, Curve& curve) {
    size_t size = sizeof(curve);
    return nvs_get_blob(handle, NVS_KEY, &curve, &size) == ESP_OK && size == sizeof(curve) && curve.valid();
  }

  const Curve& stored_() {
    if (!loaded_) {
      nvs_handle_t handle;
      if (nvs_open("esphome", NVS_READONLY, &handle) == ESP_OK) {
        Curve data{};
        if (read_(handle, data)) saved_ = data;
        nvs_close(handle);
      }
      loaded_ = true;
    }
    return saved_;
  }

  bool save_(const Curve& curve) {
    nvs_handle_t handle;
    if (nvs_open("esphome", NVS_READWRITE, &handle) != ESP_OK) return false;
    Curve readback{};
    const bool saved = nvs_set_blob(handle, NVS_KEY, &curve, sizeof(curve)) == ESP_OK && nvs_commit(handle) == ESP_OK &&
                       read_(handle, readback) && readback.context == curve.context && readback.lph == curve.lph;
    nvs_close(handle);
    if (saved) {
      saved_ = readback;
      loaded_ = true;
    }
    return saved;
  }

  static void publish_(const char* status) {
    id(oq_flow_calibration_status_value) = status;
    ESP_LOGI("quatt.cm100.flow_cal", "%s", status);
  }

  void publish_step_() const {
    char message[48];
    std::snprintf(message, sizeof(message), "RUNNING %u/%u (iPWM %d)", static_cast<unsigned>(sweep_.completed() + 1),
                  static_cast<unsigned>(sweep_.total()), sweep_.target());
    publish_(message);
  }

  static void finish_(const char* status, int state, bool keep_cm100 = true) {
    id(oq_flow_calibration_ipwm) = 1000;
    oq_commissioning::clear_container(keep_cm100 && id(oq_control_mode_code) == 100, state);
    publish_(status);
  }
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

inline void update_backup_snapshot() { flow_backup_http.publish(runtime().backup_state()); }

inline void init_backup_http() {
  flow_backup_http.restore = [](std::string_view request) {
    runtime().restore_backup(request);
    update_backup_snapshot();
  };
  update_backup_snapshot();
}

}  // namespace oq_flow_calibration
