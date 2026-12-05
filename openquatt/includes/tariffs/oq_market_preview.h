#pragma once

#include <cstdlib>
#include <string_view>

#include "oq_electricity_tariff_schedule.h"

namespace oq_electricity_tariffs {

enum class PreviewStatus { UNAVAILABLE, PENDING, READY };

inline bool market_preview_origin(std::string_view origin, std::string_view host, std::string_view intent) {
  if (host.empty() || intent != "1") return false;
  if (origin.substr(0, 8) == "https://")
    origin.remove_prefix(8);
  else if (origin.substr(0, 7) == "http://")
    origin.remove_prefix(7);
  else
    return false;
  return origin == host;
}

// All access is under the forecast mutex. Only the main loop can start a queued
// request, so an HTTP request never allocates TLS, starts a task or waits for I/O.
class MarketPreview {
 public:
  bool clear() {
    const bool running = attempt_ == Attempt::RUNNING;
    attempt_ = Attempt::NONE;
    epoch_ = first_ = 0;
    cache_until_ = 0;
    return running;
  }

  bool observe(bool allowed, bool online, Window window, uint32_t epoch, uint64_t now) {
    online_ = online;
    if (!allowed || !window.first || !epoch) return clear();
    const auto elapsed = static_cast<int64_t>((now - observed_) / 1000);
    const bool changed = first_ != window.first || std::abs(static_cast<int64_t>(epoch) - epoch_ - elapsed) > 10;
    const bool cancel = changed && clear();
    first_ = window.first;
    epoch_ = epoch;
    observed_ = now;
    return cancel;
  }

  PreviewStatus request(uint64_t now) {
    const auto current = status(now);
    if (current != PreviewStatus::UNAVAILABLE) return current;
    if (!fresh(now) || !online_ || now < retry_at_ || attempt_ == Attempt::RUNNING) return current;
    attempt_ = Attempt::QUEUED;
    deadline_ = now + kQueueMs;
    return PreviewStatus::PENDING;
  }

  PreviewStatus status(uint64_t now) const {
    if (!fresh(now)) return PreviewStatus::UNAVAILABLE;
    if (cache_until_ > now) return PreviewStatus::READY;
    return attempt_ != Attempt::NONE && deadline_ > now ? PreviewStatus::PENDING : PreviewStatus::UNAVAILABLE;
  }

  bool queued(uint64_t now) const {
    return attempt_ == Attempt::QUEUED && online_ && status(now) == PreviewStatus::PENDING;
  }

  bool start(uint64_t now) {
    if (!queued(now)) return false;
    attempt_ = Attempt::RUNNING;
    deadline_ = now + kCompletionMs;
    retry_at_ = now + kRetryMs;
    return true;
  }

  void fail_to_start(uint64_t now) {
    attempt_ = Attempt::NONE;
    retry_at_ = now + kRetryMs;
  }

  bool finish(uint32_t first, bool valid, uint64_t now) {
    if (attempt_ != Attempt::RUNNING) return false;
    attempt_ = Attempt::NONE;
    if (!valid || first != first_ || !fresh(now) || now >= deadline_) return false;
    cache_until_ = now + kRefreshMs;
    return true;
  }

  uint32_t epoch() const { return epoch_; }
  uint32_t valid_seconds(uint64_t now) const { return static_cast<uint32_t>((cache_until_ - now + 999) / 1000); }

 private:
  enum class Attempt { NONE, QUEUED, RUNNING };
  static constexpr uint64_t kQueueMs = 8000;
  // Includes the next 5 s firmware poll after the worker's 12 s I/O budget.
  static constexpr uint64_t kCompletionMs = 16000;

  bool fresh(uint64_t now) const { return epoch_ && now >= observed_ && now - observed_ <= 15000; }

  Attempt attempt_{Attempt::NONE};
  uint32_t first_{0}, epoch_{0};
  uint64_t observed_{0}, deadline_{0}, cache_until_{0}, retry_at_{0};
  bool online_{false};
};

}  // namespace oq_electricity_tariffs
