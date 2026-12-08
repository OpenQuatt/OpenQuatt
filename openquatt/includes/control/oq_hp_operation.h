#pragma once

#include <cstdint>
#include <string_view>

#if defined(ESP_PLATFORM) && defined(OQ_TOPOLOGY_DUO) && OQ_TOPOLOGY_DUO
#include <nvs.h>
#endif

namespace oq_hp_operation {

enum class Mode : uint8_t { AUTO = 0, HP1 = 1, HP2 = 2, UNAVAILABLE = 3 };

inline constexpr uint8_t mask(Mode mode) {
  switch (mode) {
    case Mode::AUTO:
      return 3U;
    case Mode::HP1:
      return 1U;
    case Mode::HP2:
      return 2U;
    default:
      return 0U;
  }
}

template <typename IncidentOutputs>
inline constexpr bool peer_blocks_start(bool command_active, bool fresh_activity, const IncidentOutputs& peer) {
  if (command_active || fresh_activity || peer.running_confirmed) return true;
  using RunState = decltype(peer.run_state);
  const bool transitioning = peer.run_state == RunState::START_REQUESTED || peer.run_state == RunState::WAIT_MODE ||
                             peer.run_state == RunState::WAIT_COMPRESSOR || peer.run_state == RunState::STOPPING ||
                             peer.stop_confirmation_pending || peer.stop_unconfirmed;
  return transitioning && !peer.confirmed_link_loss_active;
}

inline constexpr Mode parse(std::string_view option) {
  if (option == "Auto (Duo)") return Mode::AUTO;
  if (option == "HP1 only") return Mode::HP1;
  if (option == "HP2 only") return Mode::HP2;
  return Mode::UNAVAILABLE;
}

inline constexpr const char* option(Mode mode) {
  if (mode == Mode::HP1) return "HP1 only";
  if (mode == Mode::HP2) return "HP2 only";
  return "Auto (Duo)";
}

#if defined(OQ_TOPOLOGY_DUO) && OQ_TOPOLOGY_DUO
// The select action, controller loops and Modbus dispatch run on the ESPHome loop.
#if defined(ESP_PLATFORM)
inline constexpr char NVS_NAMESPACE[] = "oq_hp_operation";
inline constexpr char NVS_KEY[] = "mode";
inline Mode active_mode = Mode::UNAVAILABLE;
inline bool save_failed = false;

inline bool load_complete = false;
inline void read_mode_() {
  active_mode = Mode::UNAVAILABLE;
  nvs_handle_t handle;
  const auto opened = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
  if (opened == ESP_ERR_NVS_NOT_FOUND) {
    active_mode = Mode::AUTO;
    return;
  }
  if (opened != ESP_OK) return;

  uint8_t stored = 0U;
  const auto read = nvs_get_u8(handle, NVS_KEY, &stored);
  nvs_close(handle);
  // Only an absent key identifies a new or legacy installation.
  if (read == ESP_ERR_NVS_NOT_FOUND) active_mode = Mode::AUTO;
  if (read == ESP_OK && stored <= static_cast<uint8_t>(Mode::HP2)) active_mode = static_cast<Mode>(stored);
}

inline void load() {
  load_complete = false;
  read_mode_();
  load_complete = true;
}
inline bool write_mode(nvs_handle_t handle, Mode requested) {
  // UNAVAILABLE describes lost trust in the stored choice; it is never a stored choice itself.
  if (mask(requested) == 0U) return false;
  const auto expected = static_cast<uint8_t>(requested);
  if (nvs_set_u8(handle, NVS_KEY, expected) != ESP_OK || nvs_commit(handle) != ESP_OK) return false;
  uint8_t stored = 0U;
  return nvs_get_u8(handle, NVS_KEY, &stored) == ESP_OK && stored == expected;
}

inline bool commit(Mode requested) {
  if (mask(requested) == 0U) return false;
  if (requested == active_mode && !save_failed) return true;
  nvs_handle_t handle;
  if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    save_failed = true;
    return false;
  }

  const bool committed = write_mode(handle, requested);
  // Some NVS errors are reported after a write. Revalidate the old choice if that happens.
  if (!committed && !write_mode(handle, active_mode)) active_mode = Mode::UNAVAILABLE;
  nvs_close(handle);
  if (committed) active_mode = requested;
  save_failed = !committed;
  return committed;
}

#else
// Host firmware fixtures use the same permission gate without the ESP32 storage backend.
inline Mode active_mode = Mode::AUTO;
#endif

inline Mode mode() { return active_mode; }
#else
inline constexpr Mode mode() { return Mode::AUTO; }
#endif

inline bool initialized() {
#if defined(ESP_PLATFORM) && defined(OQ_TOPOLOGY_DUO) && OQ_TOPOLOGY_DUO
  return load_complete;
#else
  return true;
#endif
}

inline uint8_t allowed_mask() {
#if defined(OQ_TOPOLOGY_DUO) && OQ_TOPOLOGY_DUO
  return mask(mode());
#else
  return 1U;
#endif
}
inline bool allows(uint8_t hp) { return hp >= 1U && hp <= 2U && (allowed_mask() & (1U << (hp - 1U))) != 0U; }

inline bool prefer_hp1(bool balanced_hp1) { return mode() == Mode::HP1 || (mode() != Mode::HP2 && balanced_hp1); }

}  // namespace oq_hp_operation
