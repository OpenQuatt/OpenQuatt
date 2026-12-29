#include "OpenQuattRestartHandoff.h"

#include <cstring>

#include "OpenQuattIncidentManager.h"
#include "OpenQuattRestartHandoffPolicy.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "nvs.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::openquatt_incident_manager {
namespace {

using restart_handoff::BootContext;
using restart_handoff::Record;
using restart_handoff::ResumeState;

constexpr const char* TAG = "openquatt.restart";
constexpr const char* NVS_NAMESPACE = "openquatt";
constexpr const char* NVS_KEY = "oq_restart_v1";

bool storage_ready{false};
constexpr const char* ATTEMPT_KEY = "oq_live_pending";
uint8_t unresolved{0};
bool live_boot{false};

RTC_NOINIT_ATTR volatile uint32_t consume_incomplete;
restart_handoff::ResumeState restored_resume{};
PowerHouseResumeReader power_house_reader{nullptr};
OtaResumeGuardReader ota_guard_reader{nullptr};
uint32_t configured_minimum_off_ms{0U};

uint32_t current_configuration_hash(uint32_t minimum_off_ms) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  constexpr bool controller_q = true;
#else
  constexpr bool controller_q = false;
#endif
#if OQ_TOPOLOGY_DUO
  return restart_handoff::configuration_hash(minimum_off_ms, true, controller_q);
#else
  return restart_handoff::configuration_hash(minimum_off_ms, false, controller_q);
#endif
}

class NvsStorage {
 public:
  NvsStorage() {
    const auto rc = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle_);
    opened_ = rc == ESP_OK;
    if (!opened_) ESP_LOGE(TAG, "Could not open restart handoff storage: %s", esp_err_to_name(rc));
  }
  NvsStorage(const NvsStorage&) = delete;
  NvsStorage& operator=(const NvsStorage&) = delete;
  ~NvsStorage() {
    if (opened_) nvs_close(handle_);
  }
  explicit operator bool() const { return opened_; }

  uint8_t unresolved_units(uint8_t all) const {
    uint8_t value{};
    const auto rc = nvs_get_u8(handle_, ATTEMPT_KEY, &value);
    if (rc == ESP_ERR_NVS_NOT_FOUND) return 0;
    return rc == ESP_OK && value >= 0x81 && value <= 0x83 ? value & all : all;
  }

  // Old global value 1 means both units. New values encode an independent bit per unit.
  bool store_attempt(uint8_t mask) const {
    const uint8_t encoded = 0x80U | mask;
    const auto rc = mask ? nvs_set_u8(handle_, ATTEMPT_KEY, encoded) : nvs_erase_key(handle_, ATTEMPT_KEY);
    if (rc != ESP_OK && (mask || rc != ESP_ERR_NVS_NOT_FOUND)) return false;
    if (nvs_commit(handle_) != ESP_OK) return false;
    uint8_t value{};
    const auto read = nvs_get_u8(handle_, ATTEMPT_KEY, &value);
    return mask ? read == ESP_OK && value == encoded : read == ESP_ERR_NVS_NOT_FOUND;
  }

  restart_handoff::StorageReadResult read(Record* record) const {
    if (record == nullptr) return restart_handoff::StorageReadResult::ERROR;
    size_t size = sizeof(*record);
    const esp_err_t result = nvs_get_blob(this->handle_, NVS_KEY, record, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) return restart_handoff::StorageReadResult::ABSENT;
    if (result != ESP_OK || size != sizeof(*record)) {
      ESP_LOGW(TAG, "Restart handoff record is unreadable (result=%s, size=%u)", esp_err_to_name(result),
               static_cast<unsigned>(size));
      return restart_handoff::StorageReadResult::ERROR;
    }
    return restart_handoff::StorageReadResult::PRESENT;
  }

  bool erase_and_verify_absent() const {
    const esp_err_t erase_result = nvs_erase_key(this->handle_, NVS_KEY);
    if (erase_result != ESP_OK && erase_result != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGE(TAG, "Could not erase restart handoff: %s", esp_err_to_name(erase_result));
      return false;
    }
    if (erase_result == ESP_OK && nvs_commit(this->handle_) != ESP_OK) {
      ESP_LOGE(TAG, "Could not commit restart handoff consume");
      return false;
    }
    Record verified{};
    return this->read(&verified) == restart_handoff::StorageReadResult::ABSENT;
  }

  bool write_commit_and_verify(const Record& record) const {
    if (nvs_set_blob(this->handle_, NVS_KEY, &record, sizeof(record)) != ESP_OK) return false;
    if (nvs_commit(this->handle_) != ESP_OK) return false;
    Record verified{};
    return this->read(&verified) == restart_handoff::StorageReadResult::PRESENT &&
           std::memcmp(&record, &verified, sizeof(record)) == 0;
  }

 private:
  nvs_handle_t handle_{};
  bool opened_{false};
};

bool capture_boot_context(uint32_t minimum_off_ms, BootContext* context) {
  if (context == nullptr || !restart_handoff::valid_minimum_off_ms(minimum_off_ms)) return false;
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* boot = esp_ota_get_boot_partition();
  const esp_app_desc_t* description = esp_app_get_description();
  if (running == nullptr || boot == nullptr || description == nullptr) return false;

  esp_ota_img_states_t image_state = ESP_OTA_IMG_UNDEFINED;
  const esp_err_t state_result = esp_ota_get_state_partition(running, &image_state);
  const bool image_valid =
      (state_result == ESP_OK && (image_state == ESP_OTA_IMG_VALID || image_state == ESP_OTA_IMG_UNDEFINED)) ||
      state_result == ESP_ERR_NOT_FOUND;
  // Older deployed bootloaders can leave the first OTA boot in NEW instead of
  // transitioning it to PENDING_VERIFY. Exact partition+image matching still
  // makes that a safe unconfirmed state for this one-shot handoff.
  const bool image_pending_verify =
      state_result == ESP_OK && (image_state == ESP_OTA_IMG_PENDING_VERIFY || image_state == ESP_OTA_IMG_NEW);
  if (!image_valid && !image_pending_verify) {
    ESP_LOGW(TAG, "Restart handoff rejected unavailable image state: %s", esp_err_to_name(state_result));
    return false;
  }

  context->software_reset = esp_reset_reason() == ESP_RST_SW;
  context->running_partition_matches_boot = running->address == boot->address;
  context->image_valid = image_valid;
  context->image_confirmed = state_result == ESP_OK && image_state == ESP_OTA_IMG_VALID;
  context->image_pending_verify = image_pending_verify;
  context->minimum_off_ms = minimum_off_ms;
  context->config_hash = current_configuration_hash(minimum_off_ms);
  context->boot_partition_address = running->address;
  std::memcpy(context->image_hash, description->app_elf_sha256, sizeof(context->image_hash));
  return restart_handoff::has_image_hash(context->image_hash);
}

bool confirm_pending_image_for_controlled_restart() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* boot = esp_ota_get_boot_partition();
  if (running == nullptr || boot == nullptr || running->address != boot->address) return false;

  esp_ota_img_states_t image_state = ESP_OTA_IMG_UNDEFINED;
  const esp_err_t state_result = esp_ota_get_state_partition(running, &image_state);
  if (state_result != ESP_OK || image_state != ESP_OTA_IMG_PENDING_VERIFY) return true;

  // SafeMode confirms this same image in App.safe_reboot(). Do it before the
  // handoff snapshot so the first controlled restart after OTA can be armed.
  const esp_err_t confirm_result = esp_ota_mark_app_valid_cancel_rollback();
  if (confirm_result != ESP_OK) {
    ESP_LOGE(TAG, "Could not confirm pending image for controlled restart: %s", esp_err_to_name(confirm_result));
    return false;
  }
  return true;
}

// A failed journal invalidation must not select a previously armed OTA target.
// This is independent of NVS and verified against the OTA partition selection.
bool select_running_after_storage_failure() {
  storage_ready = false;
  const auto* running = esp_ota_get_running_partition();
  if (running == nullptr || esp_ota_set_boot_partition(running) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to cancel OTA boot after handoff storage failure");
    return false;
  }
  const auto* boot = esp_ota_get_boot_partition();
  const bool selected = boot != nullptr && boot->address == running->address;
  if (!selected) ESP_LOGE(TAG, "OTA boot cancellation could not be verified");
  return selected;
}

bool discard_ota_handoff() {
  NvsStorage storage;
  if (storage && storage.erase_and_verify_absent()) return true;
  select_running_after_storage_failure();
  return false;
}

bool persist_target_handoff(const ResumeState& state, uint32_t boot_partition_address, const uint8_t* image_hash) {
  Record record{};
  record.magic = restart_handoff::kRecordMagic;
  record.version = restart_handoff::kRecordVersion;
  record.state = state.completed_ota ? restart_handoff::kRecordCompletedOta : restart_handoff::kRecordArmed;
  record.resume_mask = state.hp_mask & (OQ_TOPOLOGY_DUO ? 3U : 1U);
  record.minimum_off_ms = configured_minimum_off_ms;
  record.config_hash = current_configuration_hash(configured_minimum_off_ms);
  record.boot_partition_address = boot_partition_address;
  record.hp1_credit_ms = state.credit_ms[0];
  record.hp2_credit_ms = state.credit_ms[1];
  std::memcpy(record.image_hash, image_hash, sizeof(record.image_hash));
  const auto power = power_house_reader ? power_house_reader() : state.power_house;
  if (restart_handoff::valid_power_house_resume(power)) record.power_house = power;
  restart_handoff::finalize_record(&record);
  NvsStorage storage;
  return storage && restart_handoff::persist_record(storage, record);
}

}  // namespace

// Claim once, before the first passive hold. Read on every reset, including software and OTA.
static uint8_t claim_attempt(uint8_t wanted) {
  constexpr uint8_t all = OQ_TOPOLOGY_DUO ? 3U : 1U;
  NvsStorage storage;
  unresolved = storage ? storage.unresolved_units(all) : all;
  const uint8_t allowed = wanted & all & ~unresolved;
  unresolved |= allowed;
  return storage && allowed && storage.store_attempt(unresolved) ? allowed : 0;
}

bool live_boot_resume() { return live_boot; }

void settle_boot_resume(uint8_t resolved) {
  if (!(unresolved & resolved)) return;
  NvsStorage storage;
  const uint8_t remaining = unresolved & ~resolved;
  if (storage && storage.store_attempt(remaining)) unresolved = remaining;
}

bool initialize_restart_handoff(uint32_t minimum_off_ms) {
  storage_ready = false;
  restored_resume = {};
  configured_minimum_off_ms = 0U;

  const bool previous_consume_complete = restart_handoff::begin_boot_consume(consume_incomplete);
  __sync_synchronize();
  BootContext context{};
  const bool context_available = capture_boot_context(minimum_off_ms, &context);
  if (!previous_consume_complete) context.software_reset = false;
  // Retry storage within this boot, retaining its original reset reason.
  // A software reboot here could turn a cold/crash record into a planned one.
  bool consumed = false;
  for (unsigned attempt = 0; attempt < 3U && !consumed; ++attempt) {
    NvsStorage storage;
    consumed = storage && restart_handoff::consume_record(storage, context, restored_resume);
  }
  if (!consumed) {
    ESP_LOGE(TAG, "Restart handoff could not be durably consumed; control remains inhibited");
    return false;
  }

  restart_handoff::finish_boot_consume(consume_incomplete);
  __sync_synchronize();
  storage_ready = true;
  configured_minimum_off_ms = minimum_off_ms;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  const auto reason = esp_reset_reason();
  live_boot =
      context_available && context.running_partition_matches_boot && context.image_valid && reason == ESP_RST_POWERON;
#endif
  restored_resume.hp_mask = claim_attempt(live_boot ? 3U : restored_resume.hp_mask);
  if (context_available && (restored_resume.credit_ms[0] != 0U || restored_resume.credit_ms[1] != 0U)) {
    ESP_LOGI(TAG, "Restored one-shot confirmed-off credit HP1=%us HP2=%us",
             static_cast<unsigned>(restored_resume.credit_ms[0] / 1000U),
             static_cast<unsigned>(restored_resume.credit_ms[1] / 1000U));
  }
  return true;
}

bool restart_handoff_storage_ready() { return storage_ready; }

ResumeState restored_handoff() { return storage_ready ? restored_resume : ResumeState{}; }

bool boot_resume_image_confirmed() {
  BootContext context{};
  return capture_boot_context(configured_minimum_off_ms, &context) &&
         (live_boot ? context.running_partition_matches_boot && context.image_valid
                    : restart_handoff::may_adopt_running_image(restored_resume, context));
}

void set_ota_resume_guard_reader(OtaResumeGuardReader reader) { ota_guard_reader = reader; }

uint8_t current_running_resume_mask(bool veto_only) {
  return ota_guard_reader == nullptr ? 0U : ota_guard_reader(veto_only) & 3U;
}

void set_power_house_resume_reader(PowerHouseResumeReader reader) { power_house_reader = reader; }

bool take_power_house_resume(restart_handoff::PowerHouseResumeState* state) {
  const auto saved = restored_resume.power_house;
  restored_resume.power_house = {};
  if (state == nullptr || !storage_ready || !restored_resume.hp_mask ||
      !restart_handoff::valid_power_house_resume(saved))
    return false;
  *state = saved;
  return true;
}

bool arm_restart_handoff(const ResumeState& state) {
  if (!storage_ready || !restart_handoff::valid_minimum_off_ms(configured_minimum_off_ms) ||
      state.credit_ms[0] > configured_minimum_off_ms || state.credit_ms[1] > configured_minimum_off_ms)
    return false;

  if (!state.completed_ota) {
    if (!confirm_pending_image_for_controlled_restart()) return false;
    BootContext context{};
    if (!capture_boot_context(configured_minimum_off_ms, &context) || !context.running_partition_matches_boot ||
        !context.image_valid) {
      ESP_LOGE(TAG, "Restart handoff arm rejected current image context");
      return false;
    }
    return persist_target_handoff(state, context.boot_partition_address, context.image_hash);
  }

  const auto* running = esp_ota_get_running_partition();
  const auto* target = esp_ota_get_boot_partition();
  esp_app_desc_t description{};
  if (!running || !target || running->address == target->address ||
      esp_ota_get_partition_description(target, &description) != ESP_OK) {
    ESP_LOGE(TAG, "Completed OTA has no verified distinct boot target");
    return false;
  }
  return persist_target_handoff(state, target->address, description.app_elf_sha256);
}

float OpenQuattOtaHandoff::get_setup_priority() const {
  // Capture native OTA eligibility before the DATA-priority OpenTherm listener clears its inputs.
  return setup_priority::DATA + 1.0f;
}

void OpenQuattOtaHandoff::setup() {
#ifdef USE_OTA_STATE_LISTENER
  ota::get_global_ota_callback()->add_global_state_listener(this);
#endif
}

void OpenQuattOtaHandoff::loop() { recheck_(false); }

void OpenQuattOtaHandoff::recheck_(bool veto_only) {
  if (!ota_resume_.monitoring()) return;
  // With polling blocked, recheck previously earned credit at its observation time.
  // An intervening start still invalidates the restart guard.
  const uint32_t now = veto_only ? ota_resume_.started_ms() : millis();
  ota_resume_.state.hp_mask &= current_running_resume_mask(veto_only);
  for (uint8_t hp = 1U; hp <= 2U; ++hp)
    if (ota_resume_.state.credit_ms[hp - 1] && !full_credit_confirmed_(hp, now))
      ota_resume_.state.credit_ms[hp - 1] = 0;
}

bool OpenQuattOtaHandoff::cycle_hold(uint8_t hp_index, uint32_t now_ms) {
  return ota_resume_.monitoring() && ota_resume_.holding(hp_index, now_ms, current_running_resume_mask());
}

bool OpenQuattOtaHandoff::full_credit_confirmed_(uint8_t hp_index, uint32_t now_ms) const {
  if (!incident_manager_ || incident_manager_->is_failed() || !incident_manager_->storage_ready() ||
      !incident_manager_->hp_configured(hp_index))
    return false;
  const auto out = incident_manager_->get_outputs(hp_index);
  return out.link_state == oq_incidents::LinkState::HEALTHY && out.run_state == oq_incidents::RunState::STOPPED &&
         out.stop_confirmed && !out.stop_confirmation_pending &&
         incident_manager_->minimum_off_remaining_ms(hp_index, now_ms) == 0U;
}

#ifdef USE_OTA_STATE_LISTENER
void OpenQuattOtaHandoff::on_ota_global_state(ota::OTAState state, float, uint8_t, ota::OTAComponent* component) {
  if (state != ota::OTA_STARTED || component != download_ota_) handle_ota_(state, component);
}

void OpenQuattOtaHandoff::handle_ota_(ota::OTAState state, ota::OTAComponent* component) {
  const auto transaction = reinterpret_cast<uintptr_t>(component);
  if (state == ota::OTA_STARTED) {
    if (!discard_ota_handoff()) {
      ota_resume_.reset();
      return;
    }
    const uint32_t now = millis();
    if (!ota_resume_.begin(transaction, now, current_running_resume_mask())) return;
    for (uint8_t hp = 1U; hp <= 2U; ++hp)
      if (full_credit_confirmed_(hp, now)) ota_resume_.state.credit_ms[hp - 1] = configured_minimum_off_ms;
    return;
  }
  if (state == ota::OTA_ABORT || state == ota::OTA_ERROR) {
    if (!ota_resume_.owns(transaction)) return;
    discard_ota_handoff();
    if (ota_resume_.state.credit_ms[0] || ota_resume_.state.credit_ms[1])
      ESP_LOGI(TAG, "Controlled OTA failed; discarded captured off-time credit");
    ota_resume_.reset();
    return;
  }
  if (state != ota::OTA_COMPLETED) return;
  if (!storage_ready) {
    ota_resume_.cancel();
    select_running_after_storage_failure();
    return;
  }
  if (!ota_resume_.active()) return;
  ota_resume_.complete(transaction);
  recheck_(component && component != background_ota_);
}
#endif

void OpenQuattOtaHandoff::on_safe_shutdown() {
#ifdef USE_OTA_STATE_LISTENER
  if (!ota_resume_.completed()) return;
  // HTTP/native downloads block polling. Stale data cannot prove continued operation,
  // but a known stop still vetoes the snapshot. The new image must acquire fresh evidence.
  recheck_(!ota_resume_.owns(reinterpret_cast<uintptr_t>(background_ota_)));
  auto snapshot = ota_resume_.state;
  ota_resume_.reset();
  snapshot.completed_ota = true;
  const bool saved = arm_restart_handoff(snapshot);
  ESP_LOGI(TAG, "Controlled OTA completed: running mask=%u (%s)", snapshot.hp_mask,
           saved ? "saved" : "conservative fallback");
#endif
}

}  // namespace esphome::openquatt_incident_manager
