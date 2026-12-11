#pragma once

#include <atomic>
#include "HttpsWorker.h"

namespace esphome::openquatt_weather {

// Mailbox for tariff fetches and OTA manifest checks on the shared HTTPS worker. Callers submit
// from the application loop while holding https_slot. They own its release at their existing
// completion point, including on failure.
class TariffManifestWorker : public openquatt_common::HttpsWorkerClient {
 public:
  using Job = void (*)(void*);
  static constexpr unsigned STACK_BYTES = openquatt_common::HttpsWorker::STACK_BYTES;

  bool start() { return attached_ || (attached_ = openquatt_common::https_worker.attach(this)); }

  // Uses the shared worker once any of its clients has started it.
  bool submit_if_started(Job job, void* context) {
    if (!openquatt_common::https_worker.started() || !start()) return false;
    context_ = context;
    job_.store(job, std::memory_order_release);
    openquatt_common::https_worker.wake();
    return true;
  }

  void https_worker_service() override {
    if (auto job = job_.exchange(nullptr, std::memory_order_acquire)) {
      // Copy both fields before invoking a job that may release the slot.
      const auto argument = context_;
      job(argument);
    }
  }

 private:
  bool attached_{};
  void* context_{};
  std::atomic<Job> job_{};
};

inline TariffManifestWorker tariff_manifest_worker;

}  // namespace esphome::openquatt_weather
