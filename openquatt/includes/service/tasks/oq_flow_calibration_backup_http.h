#pragma once

#include <array>
#include <string_view>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "oq_flow_calibration_backup.h"

namespace oq_flow_calibration {

constexpr char BACKUP_HTTP_PATH[] = "/openquatt/flow-calibration/backup";
constexpr size_t BACKUP_REQUEST_LENGTH = BACKUP_REQUEST_ID_LENGTH + 1 + BACKUP_CURVE_LENGTH;

// The HTTP task only copies this snapshot. Curve and configuration access stay on the ESPHome loop.
class BackupHttpState {
 public:
  using Response = std::array<char, BACKUP_REQUEST_LENGTH + 20>;
  using Restore = void (*)(std::string_view);

  void publish(const Response& state) {
    portENTER_CRITICAL(&mutex_);
    response_ = state;
    portEXIT_CRITICAL(&mutex_);
  }

  Response read() {
    portENTER_CRITICAL(&mutex_);
    const auto copy = response_;
    portEXIT_CRITICAL(&mutex_);
    return copy;
  }

  // Both registration and invocation happen on the ESPHome loop.
  Restore restore = nullptr;

 private:
  portMUX_TYPE mutex_ = portMUX_INITIALIZER_UNLOCKED;
  Response response_{';', '-', '\0'};
};

inline BackupHttpState flow_backup_http;

}  // namespace oq_flow_calibration
