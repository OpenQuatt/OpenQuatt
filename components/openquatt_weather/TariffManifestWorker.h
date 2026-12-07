#pragma once

#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esphome::openquatt_weather {

// Callers submit from the application loop while holding https_slot. They own
// its release at their existing completion point, including on failure.
class TariffManifestWorker {
 public:
  using Job = void (*)(void*);
  static constexpr unsigned STACK_BYTES = 6144;

  bool start() {
    return task_ != nullptr ||
           xTaskCreate(run_, "oq_tariffs", STACK_BYTES, this, tskIDLE_PRIORITY + 1, &task_) == pdPASS;
  }

  bool submit_if_started(Job job, void* context) {
    if (task_ == nullptr) return false;
    context_ = context;
    job_.store(job, std::memory_order_release);
    xTaskNotifyGive(task_);
    return true;
  }

 private:
  static void run_(void* context) {
    auto& worker = *static_cast<TariffManifestWorker*>(context);
    for (;;) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      if (auto job = worker.job_.exchange(nullptr, std::memory_order_acquire)) {
        // Copy both fields before invoking a job that may release the slot.
        const auto argument = worker.context_;
        job(argument);
      }
    }
  }

  TaskHandle_t task_{};
  void* context_{};
  std::atomic<Job> job_{};
};

inline TariffManifestWorker tariff_manifest_worker;

}  // namespace esphome::openquatt_weather
