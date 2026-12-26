#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>

#include <esp_http_server.h>
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include "PsramBuffer.h"
#include "esphome/components/number/number.h"
#include "esphome/components/openquatt_web_auth/OpenQuattWebAuth.h"
#include "esphome/components/web_server/web_server.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"

namespace esphome {
namespace openquatt_entities {

struct PowerHouseRequestSnapshot {
  uint32_t sample_id{0};
  uint32_t captured_ms{0};
  bool available{false};
  bool external{false};
  bool warmup_active{false};
  float outside_c{std::numeric_limits<float>::quiet_NaN()};
  float room_c{std::numeric_limits<float>::quiet_NaN()};
  float setpoint_c{std::numeric_limits<float>::quiet_NaN()};
  float effective_target_c{std::numeric_limits<float>::quiet_NaN()};
  float comfort_memory_c{std::numeric_limits<float>::quiet_NaN()};
  float kp_w_per_k{std::numeric_limits<float>::quiet_NaN()};
  float memory_max_c{std::numeric_limits<float>::quiet_NaN()};
  float comfort_below_c{std::numeric_limits<float>::quiet_NaN()};
  float comfort_above_c{std::numeric_limits<float>::quiet_NaN()};
  float modelled_base_w{std::numeric_limits<float>::quiet_NaN()};
  float selected_feedforward_w{std::numeric_limits<float>::quiet_NaN()};
  float room_feedback_w{std::numeric_limits<float>::quiet_NaN()};
  float room_proportional_w{std::numeric_limits<float>::quiet_NaN()};
  float room_integrating_w{std::numeric_limits<float>::quiet_NaN()};
  float adaptive_w{std::numeric_limits<float>::quiet_NaN()};
  float composed_w{std::numeric_limits<float>::quiet_NaN()};
  float requested_w{std::numeric_limits<float>::quiet_NaN()};
  float warmup_intermediate_c{std::numeric_limits<float>::quiet_NaN()};
  float warmup_extra_w{std::numeric_limits<float>::quiet_NaN()};
  float warmup_adjustment_w{0.0f};
  float envelope_adjustment_w{0.0f};
  float slew_adjustment_w{0.0f};
  float water_limit_adjustment_w{0.0f};
  float recovery_floor_adjustment_w{0.0f};
  float run_extension_adjustment_w{0.0f};
  float supervisory_limit_adjustment_w{0.0f};
  uint8_t dispatch_reason_code{0};
  uint8_t hp1_level{0};
  uint8_t hp2_level{0};
};

class OpenQuattEntities : public Component {
 public:
  void set_web_server(web_server::WebServer* web_server) { this->web_server_ = web_server; }
  void set_web_auth(openquatt_web_auth::OpenQuattWebAuth* web_auth) { this->web_auth_ = web_auth; }
  void set_curve_point(size_t index, number::Number* point) {
    if (index < this->curve_points_.size()) this->curve_points_[index] = point;
  }

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override;

  void publish_power_house_snapshot(PowerHouseRequestSnapshot snapshot);
  void clear_power_house_snapshot();
  PowerHouseRequestSnapshot get_power_house_snapshot() const;
  void write_entities(httpd_req_t* req, const std::string& detail, const std::string& entities) const;
  bool curve_batch_available() const;
  bool request_is_authenticated(AsyncWebServerRequest* request) const;
  std::string get_csrf_token() const;
  bool queue_curve_batch(const std::array<float, 6>& values);

 protected:
  web_server::WebServer* web_server_{nullptr};
  openquatt_web_auth::OpenQuattWebAuth* web_auth_{nullptr};
  std::array<number::Number*, 6> curve_points_{};
  std::atomic<bool> curve_batch_pending_{false};
  mutable portMUX_TYPE power_house_snapshot_mux_ = portMUX_INITIALIZER_UNLOCKED;
  PowerHouseRequestSnapshot power_house_snapshot_{};
  uint32_t power_house_snapshot_id_{0};
};

}  // namespace openquatt_entities
}  // namespace esphome
