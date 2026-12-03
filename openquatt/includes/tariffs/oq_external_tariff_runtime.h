#pragma once

#include <array>
#include <cstdio>
#include <mutex>
#include <sys/time.h>

#include "../sources/oq_raw_receipt.h"
#include "oq_external_tariff_logic.h"

namespace oq_external_tariffs {

struct Clock {
  uint32_t epoch_s{0};
  uint16_t subsecond_ms{0};
};

inline Clock clock_now() {
  timeval now{};
  // Match ESPHome's real-time clock check, with room for its 32-bit wire epoch.
  if (gettimeofday(&now, nullptr) != 0 || now.tv_sec < 1546300800 || static_cast<uint64_t>(now.tv_sec) > UINT32_MAX)
    return {};
  return {static_cast<uint32_t>(now.tv_sec), static_cast<uint16_t>(now.tv_usec / 1000)};
}

class Runtime {
 public:
  void select(Commodity commodity, Source source) {
    const std::lock_guard lock(mutex_);
    channels_[static_cast<size_t>(commodity)].select(source, clock_now().epoch_s);
  }

  Ingest ingest(Commodity commodity, Source sender, std::string_view payload) {
    const auto quote = parse_quote(commodity, payload);
    const std::lock_guard lock(mutex_);
    const auto now_ms = oq_sources::monotonic_ms();
    const auto clock = clock_now();
    return channels_[static_cast<size_t>(commodity)].ingest(sender, quote, clock.epoch_s, now_ms, clock.subsecond_ms,
                                                            payload == "unavailable");
  }

  CurrentPrice current(Commodity commodity) {
    const std::lock_guard lock(mutex_);
    return channels_[static_cast<size_t>(commodity)].current(clock_now().epoch_s, oq_sources::monotonic_ms());
  }

 private:
  std::mutex mutex_;
  std::array<Channel, 2> channels_;
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

template <typename Sensor>
void publish_current(Commodity commodity, Sensor* sensor) {
  const auto price = runtime().current(commodity);
  char value[48] = "";
  if (price.valid()) {
    std::snprintf(value, sizeof(value), "%s,%.6f,%lu", price.source == Source::HA ? "HA" : "API", price.eur_per_unit,
                  static_cast<unsigned long>(price.valid_until));
  }
  if (!sensor->has_state() || sensor->state != value) sensor->publish_state(value);
}

}  // namespace oq_external_tariffs
