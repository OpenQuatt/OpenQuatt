#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esphome::openquatt_common {

// A component whose jobs run on the shared HTTPS worker. It keeps its own mailbox.
class HttpsWorkerClient {
 public:
  // Worker task only. Runs a requested job to the end, or does short idle work. Called after
  // every wake-up and at least every HttpsWorker::IDLE_POLL_MS.
  virtual void https_worker_service() = 0;

 protected:
  ~HttpsWorkerClient() = default;
};

// One persistent task for the HTTPS clients: weather, dynamic tariffs, OTA manifest checks and the
// cloud. They already take turns through the shared HTTPS slot, so one internal stack serves them
// all instead of one per component. A job must never wait on this task for another client's job:
// take what it needs (such as the slot) on the main loop before submitting it.
class HttpsWorker {
 public:
  // The TLS handshake runs on this stack, so it stays in internal RAM.
  static constexpr uint32_t STACK_BYTES = 6144;
  static constexpr uint32_t IDLE_POLL_MS = 250;
  static constexpr size_t MAX_CLIENTS = 4;

  // Main loop. Creates the task on first use; false when it cannot be created.
  bool start() {
    if (task_.load(std::memory_order_acquire) != nullptr) return true;
    TaskHandle_t task = nullptr;
    if (xTaskCreate(run_, "oq_https", STACK_BYTES, this, tskIDLE_PRIORITY + 1, &task) != pdPASS) return false;
    task_.store(task, std::memory_order_release);
    return true;
  }

  bool started() const { return task_.load(std::memory_order_acquire) != nullptr; }

  // Main loop. Starts the task if needed and adds the client once; clients are permanent.
  bool attach(HttpsWorkerClient* client) {
    if (!start()) return false;
    const size_t count = count_.load(std::memory_order_relaxed);
    for (size_t index = 0; index < count; ++index) {
      if (clients_[index] == client) return true;
    }
    if (count == MAX_CLIENTS) return false;
    clients_[count] = client;
    count_.store(count + 1, std::memory_order_release);
    return true;
  }

  // Any task: service the clients now instead of at the next poll.
  void wake() {
    TaskHandle_t task = task_.load(std::memory_order_acquire);
    if (task != nullptr) xTaskNotifyGive(task);
  }

  // Worker task.
  void service_clients() {
    const size_t count = count_.load(std::memory_order_acquire);
    for (size_t index = 0; index < count; ++index) clients_[index]->https_worker_service();
  }

 private:
  static void run_(void* argument) {
    auto& worker = *static_cast<HttpsWorker*>(argument);
    for (;;) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(IDLE_POLL_MS));
      worker.service_clients();
    }
  }

  std::atomic<TaskHandle_t> task_{nullptr};
  std::atomic<size_t> count_{0};
  // Written by the main loop before count_ covers the entry; never changed afterwards.
  HttpsWorkerClient* clients_[MAX_CLIENTS]{};
};

inline HttpsWorker https_worker;

}  // namespace esphome::openquatt_common
