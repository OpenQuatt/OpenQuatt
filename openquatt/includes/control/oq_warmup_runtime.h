#pragma once

#include "oq_warmup_logic.h"

namespace oq_warmup_runtime {

struct ControlTarget {
  float effective_c;
  bool limited;
  float boost_baseline_c = NAN;
};

class Runtime {
 public:
  // Callbacks invalidate the published result immediately, but state-machine
  // transitions and baseline establishment belong exclusively to update().
  void invalidate(oq_warmup::Status reason) {
    this->reset_pending_ = true;
    this->reset_reason_ = reason;
  }

  bool update(const oq_warmup::Input& input, const oq_warmup::Settings& settings) {
    const bool was_active = this->state_.active;
    const auto previous_status = this->state_.status;
    const float previous_target = this->state_.target_c;
    const float previous_offset = this->state_.offset_c;
    const uint32_t started_ms = this->state_.started_ms;
    if (this->reset_pending_) {
      const bool preserve_timeout_lockout =
          this->state_.timeout_lockout && this->reset_reason_ != oq_warmup::Status::DISABLED;
      this->state_ = oq_warmup::cancel(this->reset_reason_, preserve_timeout_lockout,
                                       preserve_timeout_lockout ? this->state_.timeout_reference_c : NAN,
                                       this->state_.timeout_extension_lockout);
      this->reset_pending_ = false;
    }
    this->requested_c_ = input.requested_c;
    this->state_ = oq_warmup::evaluate(input, settings, this->state_);
    if (this->state_.active) {
      this->last_session_status_ = oq_warmup::Status::WARMING;
      this->last_duration_ms_ = 0;
    } else if (was_active) {
      this->last_session_status_ = this->state_.status;
      this->last_duration_ms_ =
          std::min(static_cast<uint32_t>(input.now_ms - started_ms), oq_warmup::MAX_SUPPORTED_DURATION_MS);
    }
    const auto changed = [](float before, float after) {
      return !(std::isnan(before) && std::isnan(after)) && before != after;
    };
    return was_active != this->state_.active || previous_status != this->state_.status ||
           changed(previous_target, this->state_.target_c) || changed(previous_offset, this->state_.offset_c);
  }

  // Read-only diagnostics: keep the last result until the next session or boot.
  oq_warmup::Status session_status() const {
    if (this->reset_pending_ && this->state_.active) return this->reset_reason_;
    return this->active() ? oq_warmup::Status::WARMING : this->last_session_status_;
  }
  uint32_t session_elapsed_s(uint32_t now_ms) const {
    const uint32_t duration_ms = this->state_.active ? std::min(static_cast<uint32_t>(now_ms - this->state_.started_ms),
                                                                oq_warmup::MAX_SUPPORTED_DURATION_MS)
                                                     : this->last_duration_ms_;
    return duration_ms / 1000U;
  }

  bool active() const { return !this->reset_pending_ && this->state_.active; }
  float effective_target() const { return this->effective_target(this->requested_c_); }
  // Clamp to the latest selected goal even between lifecycle ticks.
  float effective_target(float requested_c) const {
    return this->active() ? oq_warmup::effective_target(this->state_, requested_c) : requested_c;
  }
  // A consumer may run after a selected goal changes but before update().
  // Hold the previous goal for a new raise with sufficient room gap; only update starts a session.
  ControlTarget control_target(float requested_c, float trigger_c, bool enabled, float room_c, float step_c = 0.1f,
                               bool normal_heat_demand = false, bool extension_heat_demand = false,
                               float comfort_below_c = NAN) const {
    // A lower thermostat goal cancels the limiter for consumers immediately;
    // update() remains the sole owner of the session/baseline transition.
    const bool extension = trigger_c == 0.0f && normal_heat_demand && extension_heat_demand;
    const bool active = enabled && this->active() && std::isfinite(requested_c) &&
                        requested_c >= this->state_.last_requested_c - 0.0001f &&
                        (!this->state_.extension_session || extension);
    const bool timeout_blocked =
        this->state_.timeout_lockout &&
        !oq_warmup::timeout_released(this->state_, requested_c, room_c, comfort_below_c, extension, normal_heat_demand);
    const bool pending_zero = enabled && trigger_c == 0.0f && normal_heat_demand &&
                              (!this->state_.active || this->reset_pending_) && !timeout_blocked &&
                              std::isfinite(requested_c) && std::isfinite(room_c) && std::isfinite(step_c) &&
                              step_c >= 0.1f && step_c <= 0.5f && (room_c < requested_c || extension);
    const bool pending_raise =
        enabled && !pending_zero && !this->reset_pending_ && this->state_.initialized && !this->state_.active &&
        std::isfinite(requested_c) && std::isfinite(this->state_.last_requested_c) && std::isfinite(trigger_c) &&
        trigger_c >= 0.5f && trigger_c <= 5.0f && std::isfinite(room_c) &&
        requested_c - this->state_.last_requested_c > 0.0001f && requested_c - room_c > trigger_c + 0.0001f;
    // A consumer can observe a reached step before the 1s owner resets boost.
    // Suppress the old correction immediately; keep the session's run right.
    const bool reached = active && std::isfinite(room_c) && room_c >= this->state_.target_c - 0.0001f;
    const bool above_goal = active && extension && std::isfinite(room_c) && room_c >= requested_c;
    const bool new_step = active && this->state_.above_goal && std::isfinite(room_c) && room_c < requested_c &&
                          std::isfinite(step_c) && step_c >= 0.1f && step_c <= 0.5f;
    const float baseline_c = active ? std::min(this->state_.target_c, requested_c) : NAN;
    return {pending_zero    ? std::min(requested_c, room_c + step_c)
            : pending_raise ? this->state_.last_requested_c
            : above_goal    ? requested_c
            : new_step      ? std::min(requested_c, room_c + step_c)
            : reached       ? baseline_c
            : active        ? oq_warmup::effective_target(this->state_, requested_c)
                            : requested_c,
            active || pending_raise || pending_zero, active && !reached && !above_goal && !new_step ? baseline_c : NAN};
  }
  float intermediate_target() const { return this->active() ? this->state_.target_c : NAN; }
  float offset() const { return this->active() ? this->state_.offset_c : 0.0f; }
  oq_warmup::Status status() const { return this->reset_pending_ ? this->reset_reason_ : this->state_.status; }

 private:
  oq_warmup::State state_;
  float requested_c_ = NAN;
  uint32_t last_duration_ms_ = 0;
  bool reset_pending_ = false;
  oq_warmup::Status reset_reason_ = oq_warmup::Status::IDLE;
  oq_warmup::Status last_session_status_ = oq_warmup::Status::IDLE;
};

static_assert(sizeof(Runtime) <= 56U, "Session diagnostics must remain small and allocation-free");

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_warmup_runtime
