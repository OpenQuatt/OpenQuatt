#include <cassert>

#define ESP_PLATFORM
#include "openquatt/includes/tariffs/oq_external_tariff_endpoint.h"

#include "web_server_lifetime.h"

using namespace oq_external_tariffs;
using esphome::web_server_base::WebServerBase;

struct StatusSensor {
  std::string state;
  unsigned publications{0};

  bool has_state() const { return publications != 0; }
  void publish_state(const char* value) {
    state = value;
    ++publications;
  }
};

int main() {
  WebServerBase base;
  WebServerLifetime server_lifetime(base);
  InputHandler route(base);
  base.add_handler(&route, true);
  base.init();
  auto* handler = base.get_server()->handlers.front();
  runtime().select(Commodity::ELECTRICITY, Source::API);
  runtime().select(Commodity::GAS, Source::HA);
  const auto now = clock_now().epoch_s;
  const auto period = "," + std::to_string(now) + "," + std::to_string(now + 60);
  const std::string electricity_path = "/openquatt/tariffs/electricity?quote=";
  const std::string gas_path = "/openquatt/tariffs/gas?quote=";

  const auto post = [&](std::string url, bool credentials = true, bool intent = true, size_t body_size = 0) {
    AsyncWebServerRequest request;
    request.url = std::move(url);
    request.verb = HTTP_POST;
    request.content_length = body_size;
    if (credentials) {
      request.username = "admin";
      request.password = "local-password";
    }
    if (intent) request.headers.emplace("X-OpenQuatt-Tariff", "1");
    assert(handler->canHandle(&request));
    handler->handleRequest(&request);
    return request.challenged ? 401 : request.response_code;
  };

  const auto electricity = electricity_path + "-0.123456,EUR-kWh" + period;
  const auto gas = gas_path + "24.123456,EUR-m3" + period;
  assert(post(electricity) == 401);  // No configured login.
  base.set_auth_credentials("admin", "local-password");
  assert(post(electricity, false) == 401);
  assert(post(electricity, true, false) == 403);
  assert(post(electricity, true, true, 1) == 400);
  assert(post(electricity + "&quote=anything") == 400);
  base.set_recovery_active(true);
  assert(post(electricity) == 403);
  base.set_recovery_active(false);
  assert(!runtime().current(Commodity::ELECTRICITY).valid());
  assert(post(gas) == 409);  // Only HA can supply gas at this point.
  assert(post(electricity) == 200);
  assert(post(electricity) == 200);
  assert(std::abs(runtime().current(Commodity::ELECTRICITY).eur_per_unit + 0.123456) < 1e-12);
  runtime().select(Commodity::GAS, Source::API);
  const auto gas_now = clock_now().epoch_s;
  assert(post(gas_path + "24.123456,EUR-m3," + std::to_string(gas_now) + "," + std::to_string(gas_now + 60)) == 200);
  assert(std::abs(runtime().current(Commodity::GAS).eur_per_unit - 24.123456) < 1e-12);
  assert(post(electricity_path + "unavailable") == 200);
  assert(!runtime().current(Commodity::ELECTRICITY).valid());
  assert(std::abs(runtime().current(Commodity::GAS).eur_per_unit - 24.123456) < 1e-12);
  assert(post(electricity) == 409);

  StatusSensor status;
  StatusSensor* const configured_sensor = &status;
  publish_current(Commodity::GAS, configured_sensor);
  assert(status.state == "API,24.123456," + std::to_string(gas_now + 60));
  publish_current(Commodity::GAS, configured_sensor);
  assert(status.publications == 1);
  assert(post(gas_path + "unavailable") == 200);
  publish_current(Commodity::GAS, configured_sensor);
  assert(status.state.empty() && status.publications == 2);

  AsyncWebServerRequest read;
  read.url = electricity;
  assert(!handler->canHandle(&read));
  read.verb = HTTP_POST;
  read.url = "/openquatt/tariffs/electricity-other?quote=unavailable";
  assert(!handler->canHandle(&read));
}
