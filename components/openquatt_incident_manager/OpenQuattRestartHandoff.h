#pragma once

#include <cstdint>

#include "esphome/core/component.h"
#include "OpenQuattRestartHandoffPolicy.h"
#ifdef USE_OTA_STATE_LISTENER
#include "esphome/components/ota/ota_backend.h"
#endif

namespace esphome::openquatt_incident_manager {

class OpenQuattIncidentManager;

// Must run before ESPHome safe-mode and all component setup. A false return means
// the caller must keep control inhibited: an existing record could not be consumed.
bool initialize_restart_handoff(uint32_t minimum_off_ms);
bool restart_handoff_storage_ready();
restart_handoff::ResumeState restored_handoff();
bool boot_resume_image_confirmed();
bool live_boot_resume();
void settle_boot_resume(uint8_t resolved);
using OtaResumeGuardReader = uint8_t (*)(bool veto_only);
void set_ota_resume_guard_reader(OtaResumeGuardReader reader);
uint8_t current_running_resume_mask(bool veto_only = false);
using PowerHouseResumeReader = restart_handoff::PowerHouseResumeState (*)();
void set_power_house_resume_reader(PowerHouseResumeReader reader);
bool take_power_house_resume(restart_handoff::PowerHouseResumeState* state);
bool arm_restart_handoff(const restart_handoff::ResumeState& state);

class OpenQuattOtaHandoff : public Component
#ifdef USE_OTA_STATE_LISTENER
    ,
                            public ota::OTAGlobalStateListener,
                            public ota::OTAStateListener
#endif
{
 public:
  void set_incident_manager(OpenQuattIncidentManager* value) { this->incident_manager_ = value; }

  float get_setup_priority() const override;
  void setup() override;
  void loop() override;
  void on_safe_shutdown() override;
  bool cycle_hold(uint8_t hp_index, uint32_t now_ms);
#ifdef USE_OTA_STATE_LISTENER
  void set_download_ota(ota::OTAComponent* component) {
    download_ota_ = component;
    component->add_state_listener(this);
  }
  // HTTP notifies local listeners before the global OpenTherm pause.
  void on_ota_state(ota::OTAState state, float, uint8_t) override {
    if (state == ota::OTA_STARTED) handle_ota_(state, download_ota_);
  }
  void set_background_ota(ota::OTAComponent* component) { this->background_ota_ = component; }
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent* component) override;
#endif

 protected:
  void recheck_(bool veto_only);
  bool full_credit_confirmed_(uint8_t hp_index, uint32_t now_ms) const;
  OpenQuattIncidentManager* incident_manager_{nullptr};
#ifdef USE_OTA_STATE_LISTENER
  ota::OTAComponent* background_ota_{nullptr};
  ota::OTAComponent* download_ota_{nullptr};
  void handle_ota_(ota::OTAState state, ota::OTAComponent* component);
#endif
  restart_handoff::OtaResumePolicy ota_resume_;
};

}  // namespace esphome::openquatt_incident_manager
