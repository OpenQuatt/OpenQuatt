#include "OpenQuattMeasurementArchive.h"
#include "MeasurementArchiveExport.h"
#include "BackupRequestBody.h"
#include "OpenQuattHttpStatus.h"
#include "esphome/components/openquatt_house_learning_status/OpenQuattHouseLearningStatus.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include <charconv>
#include <cstdio>
#include <ctime>
#include <esp_random.h>
#include <string_view>

namespace esphome::openquatt_measurement_archive {
namespace {
using namespace oq_measurement_archive;
constexpr char kDownloadPath[] = "/openquatt/measurement-archive/download";
constexpr char kManifestPath[] = "/openquatt/measurement-archive/backup";
constexpr char kRestorePath[] = "/openquatt/measurement-archive/restore";
constexpr char kRecoveryEpochHeader[] = "X-OpenQuatt-Recovery-Epoch";
constexpr char kArchiveEpochHeader[] = "X-OpenQuatt-Archive-Write-Epoch";
constexpr size_t kRestoreLimit = 4096;

bool matches(const char* uri, const char* path) {
  const size_t length = std::strlen(path);
  return std::strncmp(uri, path, length) == 0 && (uri[length] == '\0' || uri[length] == '?');
}

void export_error(httpd_req_t* request, const char* status, const char* error);

template <typename Archive>
auto restore_epoch_for(const Archive& archive, int) -> decltype(archive.archive_write_epoch()) {
  return archive.archive_write_epoch();
}

template <typename Archive>
uint32_t restore_epoch_for(const Archive&, long) {
  // Builds without the archive wipe feature still fence restores across reboot.
  static const uint32_t boot_epoch = esp_random();
  return boot_epoch;
}

__attribute__((noinline)) bool matches_epoch(AsyncWebServerRequest* request, const char* name, uint32_t epoch,
                                             bool required = false) {
  const auto header = request->get_header(name);
  if (!header) return !required;
  if (header->empty()) return false;
  uint32_t expected = 0;
  const char* end = header->data() + header->size();
  const auto result = std::from_chars(header->data(), end, expected);
  return result.ec == std::errc{} && result.ptr == end && expected == epoch;
}

bool read_backup_bound(std::string_view text, uint32_t& value, uint32_t limit) {
  if (text.empty()) return true;
  const char* end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value);
  return result.ec == std::errc{} && result.ptr == end && value <= limit;
}

constexpr char kArchiveChanged[] = R"({"error":"archive_changed"})";

class DownloadHandler : public AsyncWebHandler {
 public:
  explicit DownloadHandler(MeasurementArchive& archive) : archive_(archive) {}
  bool canHandle(AsyncWebServerRequest* request) const override {
    const httpd_req_t* raw = *request;
    if (!raw) return false;
    return request->method() == HTTP_GET ? matches(raw->uri, kDownloadPath) || matches(raw->uri, kManifestPath)
                                         : request->method() == HTTP_POST && matches(raw->uri, kRestorePath);
  }

  void handleBody(AsyncWebServerRequest* request, uint8_t* data, size_t length, size_t index, size_t total) override {
    if (request->method() != HTTP_POST) return;
    const auto* auth = archive_.web_auth();
    const auto* base = web_server_base::global_web_server_base;
    const uint32_t archive_epoch = restore_epoch_for(archive_, 0);
    if (index == 0) {
      epoch_ = base ? base->recovery_epoch() : 0;
      archive_epoch_ = archive_epoch;
    } else if (archive_epoch != archive_epoch_) {
      body_.reset();
      return;
    }
    const bool allowed =
        index != 0 || (archive_.downloads_ready() && base && !base->is_recovery_active() && auth &&
                       matches_epoch(request, kRecoveryEpochHeader, epoch_) &&
                       auth->request_is_authenticated(request) && auth->request_allows_write(request, true) &&
                       matches_epoch(request, kArchiveEpochHeader, archive_epoch_, true));
    body_.append(data, length, index, total, kRestoreLimit, allowed);
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    if (!archive_.downloads_ready()) {
      openquatt_common::send_http_status(*request, openquatt_common::HttpStatus::SERVICE_UNAVAILABLE);
      return;
    }
    const auto* auth = archive_.web_auth();
    if (!auth || !auth->request_is_authenticated(request)) {
      request->requestAuthentication();
      return;
    }
    const httpd_req_t* raw = *request;
    if (request->method() == HTTP_POST) {
      const auto* base = web_server_base::global_web_server_base;
      if (!base || base->is_recovery_active() || base->recovery_epoch() != epoch_ ||
          !matches_epoch(request, kRecoveryEpochHeader, epoch_) || !auth->request_allows_write(request, true)) {
        export_error(*request, "403 Forbidden", R"({"error":"forbidden"})");
      } else if (restore_epoch_for(archive_, 0) != archive_epoch_ ||
                 !matches_epoch(request, kArchiveEpochHeader, archive_epoch_, true)) {
        export_error(*request, "409 Conflict", kArchiveChanged);
      } else if (!binary_restore_(request) || !body_.complete(raw->content_len)) {
        export_error(*request, HTTPD_400, R"({"error":"invalid_backup_body"})");
      } else {
        archive_.restore_backup(*request, body_.data(), raw->content_len, epoch_, archive_epoch_);
      }
      body_.reset();
      return;
    }
    if (matches(raw->uri, kManifestPath)) {
      archive_.backup_manifest(*request);
      return;
    }
    this->download_(request);
  }

 private:
  // Keep the GET query's string temporaries off the HTTPD stack during a restore.
  __attribute__((noinline)) void download_(AsyncWebServerRequest* request) {
    const auto date = request->arg("date");
    const bool backup = request->arg("backup") == "1";
    uint32_t from = 0, until = kDaySeconds, snapshot_revision = 0;
    if (backup && (!read_backup_bound(request->arg("from_s"), from, kDaySeconds) ||
                   !read_backup_bound(request->arg("until_s"), until, kDaySeconds) || from >= until ||
                   !read_backup_bound(request->arg("snapshot"), snapshot_revision, UINT32_MAX))) {
      export_error(*request, HTTPD_400, R"({"error":"invalid_backup_range"})");
      return;
    }
    archive_.download(*request, date.c_str(), backup, from, until, snapshot_revision);
  }

  __attribute__((noinline)) static bool binary_restore_(AsyncWebServerRequest* request) {
    const auto type = request->get_header("Content-Type");
    return type && *type == "application/octet-stream";
  }

  MeasurementArchive& archive_;
  openquatt_common::BackupRequestBody body_;
  uint32_t epoch_ = 0, archive_epoch_ = 0;
};

void send_restore_receipt(httpd_req_t* request, char* json, size_t capacity, const char* status, const char* failure,
                          unsigned written, unsigned existing, unsigned skipped, uint32_t recovery_epoch) {
  // Use the archive's PSRAM buffer and keep the decimal formatter small on HTTPD.
  char* next = json;
  char* const end = json + capacity;
  const auto append = [&](std::string_view text) {
    if (text.size() >= static_cast<size_t>(end - next)) {
      next = end;
      return;
    }
    std::memcpy(next, text.data(), text.size());
    next += text.size();
  };
  const auto number = [&](uint32_t value) {
    char digits[10];
    size_t count = 0;
    do {
      digits[count++] = '0' + value % 10;
      value /= 10;
    } while (value);
    if (count >= static_cast<size_t>(end - next)) {
      next = end;
      return;
    }
    while (count) *next++ = digits[--count];
  };
  append(failure ? R"({"ok":false,"written":)" : R"({"ok":true,"written":)");
  number(written);
  append(R"(,"existing":)");
  number(existing);
  append(R"(,"skipped":)");
  number(skipped);
  append(R"(,"recovery_epoch":)");
  number(recovery_epoch);
  if (failure) {
    append(R"(,"error":")");
    append(failure);
    append("\"");
  }
  append("}");
  if (next == end) {
    export_error(request, "500 Internal Server Error", R"({"error":"serialization_unavailable"})");
    return;
  }
  *next = '\0';
  export_error(request, failure ? status : HTTPD_200, json);
}

struct Export {
  SectorIndex measurements[kMeasurementSectors];
  SectorIndex weather[kWeatherSectors];
  SectorIndex solar[kSolarSectors];
  uint8_t sector[kSectorBytes];
  SnapshotCursor heap[kMeasurementSectors];
  Context context;
  bool used_contexts[kUnregisteredContext]{};
  char body[128 * 1024];
  size_t size = 0;
  bool overflow = false;

  bool text(std::string_view value) {
    if (value.size() >= sizeof(body) - size) {
      overflow = true;
      return false;
    }
    std::memcpy(body + size, value.data(), value.size());
    size += value.size();
    body[size] = '\0';
    return true;
  }
  bool number(uint32_t value) {
    char digits[10];
    const auto result = std::to_chars(digits, digits + sizeof(digits), value);
    return result.ec == std::errc{} && text({digits, static_cast<size_t>(result.ptr - digits)});
  }

  template <typename... Args>
  bool append(const char* format, Args... args) {
    const int n = std::snprintf(body + size, sizeof(body) - size, format, args...);
    if (n < 0) return false;
    if (static_cast<size_t>(n) >= sizeof(body) - size) {
      overflow = true;
      return false;
    }
    size += n;
    return true;
  }
  bool bytes(const void* value, size_t count) {
    if (count > (sizeof(body) - size - 1) / 2) {
      overflow = true;
      return false;
    }
    constexpr char digits[] = "0123456789abcdef";
    const auto* data = static_cast<const uint8_t*>(value);
    for (size_t i = 0; i < count; ++i) {
      body[size++] = digits[data[i] >> 4];
      body[size++] = digits[data[i] & 15U];
    }
    return true;
  }
  template <typename Row>
  bool backup_record(const Row& row, uint32_t context_id, bool first) {
    if (!context_id || context_id > kUnregisteredContext) return false;
    used_contexts[context_id - 1] = true;
    return text(first ? "[" : ",[") && number(row.epoch) && text(",") && number(context_id) && text(",\"") &&
           bytes(&row, sizeof(row)) && text("\"]");
  }
  bool block(const Measurement& r, uint32_t context_id, bool first) {
    if (!context_id || context_id > kUnregisteredContext) return false;
    used_contexts[context_id - 1] = true;
    return append("%s[%u,%u,%d,%d,%d,%d,%d,%u,%u,%u,%u]", first ? "" : ",", static_cast<unsigned>(r.epoch),
                  static_cast<unsigned>(context_id), static_cast<int>(r.heat_tenth_wh), r.room_start_centi,
                  r.room_end_centi, r.outside_mean_centi, r.setpoint_centi, r.duration_s, r.heat_valid_s,
                  r.temperature_valid_s, r.flags);
  }
  bool forecast(const Weather& r, bool first) {
    if (!append("%s[%u,%u,%u,%u,%u,%u", first ? "" : ",", static_cast<unsigned>(r.epoch),
                static_cast<unsigned>(r.first_hour_epoch), static_cast<unsigned>(r.current_epoch),
                r.current_speed_centi, r.current_direction_centi, r.valid_mask))
      return false;
    for (size_t index = 0; index < 5; ++index)
      if (!append(",[%d,%u,%u]", r.outside_centi[index], r.speed_centi[index], r.direction_two_degrees[index]))
        return false;
    return append("]");
  }
};

void export_error(httpd_req_t* request, const char* status, const char* error) {
  if (httpd_resp_set_status(request, status) != ESP_OK ||
      httpd_resp_set_type(request, "application/json; charset=utf-8") != ESP_OK ||
      httpd_resp_set_hdr(request, "Cache-Control", "no-store") != ESP_OK ||
      httpd_resp_sendstr(request, error) != ESP_OK)
    shutdown(httpd_req_to_sockfd(request), SHUT_RDWR);
}
}  // namespace

void MeasurementArchive::setup_endpoint() {
  if (learning_endpoint_) learning_endpoint_->set_archive_handler(new DownloadHandler(*this));
}

void MeasurementArchive::enable_downloads() {
#ifdef USE_WEBSERVER_AUTH
  if (!web_auth_ || web_auth_->get_credential_source().empty()) return;
#endif
  downloads_ready_.store(true);
}

void MeasurementArchive::download(httpd_req_t* request, const char* date, bool backup, uint32_t from_s,
                                  uint32_t until_s, uint32_t snapshot_revision) {
  uint32_t start;
  if (!utc_day(date, start)) {
    export_error(request, HTTPD_400, R"({"error":"invalid_utc_date"})");
    return;
  }
  if (backup && (from_s >= until_s || until_s > kDaySeconds)) {
    export_error(request, HTTPD_400, R"({"error":"invalid_backup_range"})");
    return;
  }
  if (orphaned_) {
    export_error(request, "410 Gone", R"({"error":"archive_unlinked"})");
    return;
  }
  openquatt_common::PsramObjectArray<Export, 1> buffer;
  if (!state_ || !buffer.allocate()) {
    export_error(request, "503 Service Unavailable", R"({"error":"storage_unavailable"})");
    return;
  }
  auto& out = buffer[0];
  size_t measure_first, weather_first, solar_first = 0;
  ArchivePeriod weather_period;
  bool solar_opened;
  uint32_t context_revision, backup_revision, archive_epoch;
  {
    std::unique_lock<std::mutex> lock(index_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
      export_error(request, "503 Service Unavailable", R"({"error":"archive_busy"})");
      return;
    }
    if (!index_ready_ || (backup && archive_preference_blocked_.load())) {
      lock.unlock();
      export_error(request, "503 Service Unavailable", R"({"error":"storage_unavailable"})");
      return;
    }
    archive_epoch = restore_epoch_for(*this, 0);
    backup_revision = backup_revision_;
    if (backup && snapshot_revision && snapshot_revision != backup_revision) {
      lock.unlock();
      export_error(request, "409 Conflict", kArchiveChanged);
      return;
    }
    measure_first = state_[0].measurements.copy_index(out.measurements);
    weather_first = state_[0].weather.copy_index(out.weather);
    weather_period = state_[0].weather.period();
    solar_opened = state_[0].solar_opened;
    if (solar_opened) solar_first = state_[0].solar.copy_index(out.solar);
    context_revision = state_[0].contexts.revision();
  }
  const uint32_t until = start + kDaySeconds;
  if (backup) {
    const auto visit = [&](auto ring, const auto& index, size_t oldest, const char* prefix) {
      bool first = true;
      return out.text(prefix) && decltype(ring)::visit_snapshot(
                                     *this, index, oldest, start + from_s, start + until_s, out.sector,
                                     [&](const auto& row, const Header& header) {
                                       const bool ok = out.backup_record(row, header.context, first);
                                       first = false;
                                       return ok;
                                     },
                                     out.heap);
    };
    bool ok = solar_opened && out.text(R"({"schema":2,"date_utc":")") && out.text(date) && out.text("\"") &&
              visit(Measurements{}, out.measurements, measure_first, R"(,"measurements":[)") &&
              visit(WeatherHistory{}, out.weather, weather_first, R"(],"weather":[)") &&
              visit(SolarHistory{}, out.solar, solar_first, R"(],"solar":[)") && out.text(R"(],"contexts":[)");
    bool first = true;
    for (size_t i = 0; ok && i < kContextCapacity; ++i) {
      if (!out.used_contexts[i]) continue;
      ok = Contexts::read_context(*this, i + 1, out.context) && out.text(first ? "[" : ",[") && out.number(i + 1) &&
           out.text(",\"") && out.bytes(out.context.bytes, out.context.size) && out.text("\"]");
      first = false;
    }
    ok = ok && out.text("]}");
    bool stable = false;
    bool busy = true;
    bool changed = false;
    {
      const std::unique_lock<std::mutex> lock(index_mutex_, std::try_to_lock);
      if (lock.owns_lock()) {
        stable = index_ready_ && !archive_preference_blocked_.load();
        busy = state_[0].contexts.revision() != context_revision;
        changed = backup_revision_ != backup_revision || restore_epoch_for(*this, 0) != archive_epoch;
      }
    }
    if (changed) {
      export_error(request, "409 Conflict", kArchiveChanged);
      return;
    }
    if (busy) {
      export_error(request, "503 Service Unavailable", R"({"error":"archive_busy"})");
      return;
    }
    if (out.overflow && stable) {
      export_error(request, "413 Payload Too Large", R"({"error":"archive_range_too_large"})");
      return;
    }
    if (!ok || !stable) {
      export_error(request, "503 Service Unavailable", R"({"error":"archive_snapshot_unavailable"})");
      return;
    }
    export_error(request, HTTPD_200, out.body);
    return;
  }
  bool first = true;
  const bool complete =
      out.append(
          R"({"schema":1,"date_utc":"%s","measurement_fields":["end_epoch_s","heat_context_id","heat_tenth_wh","room_start_centi_c","room_end_centi_c","outside_mean_centi_c","setpoint_centi_c","duration_s","heat_valid_s","temperature_valid_s","flags"],"measurements":[)",
          date) &&
      Measurements::visit_snapshot(
          *this, out.measurements, measure_first, start, until, out.sector,
          [&](const Measurement& row, const Header& header) {
            const bool ok = out.block(row, header.context, first);
            first = false;
            return ok;
          },
          out.heap);
  if (!complete || !out.append(R"(],"heat_contexts":[)")) {
    export_error(request, "503 Service Unavailable", R"({"error":"archive_snapshot_unavailable"})");
    return;
  }
  first = true;
  for (size_t i = 0; i < kUnregisteredContext; ++i) {
    if (!out.used_contexts[i]) continue;
    HeatRoute route;
    if (!Contexts::read_heat_route(*this, i + 1, out.context, route) ||
        !out.append(
            R"(%s{"id":%zu,"route":"%s","flow_source":%u,"supply_source":%u,"flow_endpoint":%u,"supply_endpoint":%u,"supply_offset_c":%.6f})",
            first ? "" : ",", i + 1,
            !route.magic                             ? "unknown"
            : route.boundary == HeatBoundary::SYSTEM ? "system"
                                                     : "heat_pumps",
            route.magic ? route.flow_source : 0, route.magic ? route.supply_source : 0,
            route.magic ? static_cast<unsigned>(route.flow_endpoint) : 0,
            route.magic ? static_cast<unsigned>(route.supply_endpoint) : 0,
            route.magic && std::isfinite(route.supply_offset_c) ? route.supply_offset_c : 0.0)) {
      export_error(request, "503 Service Unavailable", R"({"error":"archive_context_unavailable"})");
      return;
    }
    first = false;
  }
  first = true;
  if (!out.append(
          R"(],"weather_fields":["fetched_epoch_s","first_hour_epoch_s","current_wind_epoch_s","current_wind_centi_mps","current_direction_centi_deg","hourly_direction_mask","hour_0","hour_1","hour_2","hour_3","hour_4"],"weather_hour_fields":["outside_centi_c","wind_centi_mps","direction_2deg"],"weather":[)") ||
      !WeatherHistory::visit_snapshot(
          *this, out.weather, weather_first, start, until, out.sector,
          [&](const Weather& row, const Header&) {
            const bool ok = out.forecast(row, first);
            first = false;
            return ok;
          },
          out.heap)) {
    export_error(request, "503 Service Unavailable", R"({"error":"archive_snapshot_unavailable"})");
    return;
  }
  first = true;
  const uint32_t solar_from = std::max(start, weather_period.first_epoch);
  const uint32_t solar_until = weather_period.last_epoch < until ? weather_period.last_epoch + 1 : until;
  const size_t weather_body_end = out.size;
  bool complete_solar = false;
  if (out.append(
          R"(],"solar_fields":["fetched_epoch_s","first_hour_epoch_s","hour_0_w_m2","hour_1_w_m2","hour_2_w_m2","hour_3_w_m2","hour_4_w_m2"],"solar":[)")) {
    const size_t solar_body_start = out.size;
    const bool solar_available =
        solar_opened && (solar_from >= solar_until ||
                         SolarHistory::visit_snapshot(
                             *this, out.solar, solar_first, solar_from, solar_until, out.sector,
                             [&](const SolarRadiation& row, const Header&) {
                               const bool ok = export_solar_forecast(
                                   row, first, [&](auto format, auto... args) { return out.append(format, args...); });
                               first = false;
                               return ok;
                             },
                             out.heap));
    if (!solar_available) out.size = solar_body_start;
    complete_solar = out.append(solar_available ? R"(],"solar_available":true})" : R"(],"solar_available":false})");
  }
  if (!complete_solar) {
    // The original day export also fits without the optional solar data.
    out.size = weather_body_end;
    if (!out.append("]}")) {
      export_error(request, "503 Service Unavailable", R"({"error":"archive_snapshot_unavailable"})");
      return;
    }
  }
  bool consistent;
  {
    const std::unique_lock<std::mutex> lock(index_mutex_, std::try_to_lock);
    consistent = lock.owns_lock() && index_ready_ && state_[0].contexts.revision() == context_revision;
  }
  if (!consistent || restore_epoch_for(*this, 0) != archive_epoch) {
    export_error(request, "503 Service Unavailable", R"({"error":"archive_snapshot_unavailable"})");
    return;
  }
  if (httpd_resp_set_type(request, "application/json; charset=utf-8") != ESP_OK ||
      httpd_resp_set_hdr(request, "Content-Disposition", "attachment; filename=\"openquatt-meetarchief.json\"") !=
          ESP_OK ||
      httpd_resp_set_hdr(request, "Cache-Control", "no-store") != ESP_OK ||
      httpd_resp_send(request, out.body, out.size) != ESP_OK)
    shutdown(httpd_req_to_sockfd(request), SHUT_RDWR);
}
void MeasurementArchive::backup_manifest(httpd_req_t* request) {
  if (orphaned_) {
    export_error(request, "410 Gone", R"({"error":"archive_unlinked"})");
    return;
  }
  std::unique_lock<std::mutex> lock(index_mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    export_error(request, "503 Service Unavailable", R"({"error":"archive_busy"})");
    return;
  }
  if (!index_ready_ || archive_preference_blocked_.load() || !state_[0].solar_opened ||
      !state_[0].measurements.healthy() || !state_[0].weather.healthy() || !state_[0].solar.healthy()) {
    lock.unlock();
    export_error(request, "503 Service Unavailable", R"({"error":"storage_unavailable"})");
    return;
  }
  const auto measurements = state_[0].measurements.period();
  const auto weather = state_[0].weather.period();
  const auto solar = state_[0].solar.period();
  const uint32_t backup_revision = backup_revision_;
  const uint32_t archive_epoch = restore_epoch_for(*this, 0);
  lock.unlock();
  char json[224];
  const int length = std::snprintf(
      json, sizeof(json),
      R"({"schema":2,"snapshot_revision":%u,"archive_write_epoch":%u,"measurements":[%u,%u,%zu],"weather":[%u,%u,%zu],"solar":[%u,%u,%zu]})",
      static_cast<unsigned>(backup_revision), static_cast<unsigned>(archive_epoch),
      static_cast<unsigned>(measurements.first_epoch), static_cast<unsigned>(measurements.last_epoch),
      measurements.count, static_cast<unsigned>(weather.first_epoch), static_cast<unsigned>(weather.last_epoch),
      weather.count, static_cast<unsigned>(solar.first_epoch), static_cast<unsigned>(solar.last_epoch), solar.count);
  if (length < 0 || static_cast<size_t>(length) >= sizeof(json)) {
    export_error(request, "500 Internal Server Error", R"({"error":"serialization_unavailable"})");
    return;
  }
  export_error(request, HTTPD_200, json);
}

template <typename Row, typename Ring>
void MeasurementArchive::restore_rows_(httpd_req_t* request, const uint8_t* bytes, size_t size, uint16_t context_size,
                                       uint32_t now, uint32_t recovery_epoch, uint32_t archive_epoch,
                                       Ring State::* ring) {
  const auto records = bytes + context_size;
  const auto records_size = size - context_size;
  if (!records_size || records_size % sizeof(Row) != 0) {
    export_error(request, HTTPD_400, R"({"error":"invalid_backup_rows"})");
    return;
  }
  Row row;
  uint32_t previous = 0;
  for (size_t offset = 0; offset < records_size; offset += sizeof(Row)) {
    std::memcpy(&row, records + offset, sizeof(Row));
    if (!verified(row) || row.epoch < 1577836800U || row.epoch > now || row.epoch <= previous) {
      export_error(request, HTTPD_400, R"({"error":"invalid_backup_rows"})");
      return;
    }
    previous = row.epoch;
  }
  unsigned written = 0, existing = 0, skipped = 0;
  uint32_t resolved_context = 0, context_revision = 0;
  const char* failure = nullptr;
  const char* status = "503 Service Unavailable";
  const auto* base = web_server_base::global_web_server_base;
  const auto recovery_changed = [&]() {
    return !base || base->is_recovery_active() || base->recovery_epoch() != recovery_epoch;
  };
  for (size_t offset = 0; offset < records_size; offset += sizeof(Row)) {
    std::memcpy(&row, records + offset, sizeof(Row));
    std::unique_lock<std::mutex> lock(index_mutex_, std::try_to_lock);
    if (restore_epoch_for(*this, 0) != archive_epoch) {
      if (lock.owns_lock()) lock.unlock();
      export_error(request, "409 Conflict", kArchiveChanged);
      return;
    }
    if (recovery_changed()) {
      failure = "recovery_changed";
      status = "403 Forbidden";
      break;
    }
    if (!lock.owns_lock()) {
      failure = "archive_busy";
      break;
    }
    if (!index_ready_ || archive_preference_blocked_.load()) {
      failure = "storage_unavailable";
      break;
    }
    auto& state = state_[0];
    const auto result = (state.*ring)
                            .import_with_context(
                                row,
                                [&]() -> uint32_t {
                                  if (!context_size) return kUnregisteredContext;
                                  if (!resolved_context || context_revision != state.contexts.revision()) {
                                    resolved_context = state.contexts.bind(bytes, context_size, live_contexts_());
                                    context_revision = state.contexts.revision();
                                  }
                                  return resolved_context;
                                },
                                context_size != 0);
    if (result == ImportResult::STORED) {
      invalidate_backup_snapshot_();
      ++written;
    } else if (result == ImportResult::EXISTING) {
      ++existing;
    } else if (result == ImportResult::FULL) {
      ++skipped;
    } else {
      invalidate_backup_snapshot_();
      failure = "storage_unavailable";
      break;
    }
  }
  if (restore_epoch_for(*this, 0) != archive_epoch) {
    export_error(request, "409 Conflict", kArchiveChanged);
    return;
  }
  // Publish once per confirmed batch or prefix. Publishing also takes the index mutex.
  if (written) restored_rows_.store(true);
  auto& json = state_[0].restore_receipt;
  send_restore_receipt(request, json, sizeof(json), status, failure, written, existing, skipped, recovery_epoch);
}

void MeasurementArchive::restore_backup(httpd_req_t* request, const uint8_t* bytes, size_t size,
                                        uint32_t recovery_epoch, uint32_t archive_epoch) {
  if (!state_) {
    export_error(request, "503 Service Unavailable", R"({"error":"archive_unavailable"})");
    return;
  }
  const auto now = std::time(nullptr);
  if (now < 1577836800 || static_cast<uint64_t>(now) > UINT32_MAX) {
    export_error(request, "409 Conflict", R"({"error":"time_unavailable"})");
    return;
  }
  if (size < 4 || bytes[0] != 2 || bytes[1] > 2) {
    export_error(request, HTTPD_400, R"({"error":"invalid_backup_body"})");
    return;
  }
  const uint16_t context_size = bytes[2] | (static_cast<uint16_t>(bytes[3]) << 8);
  if (context_size > sizeof(Context::bytes) || context_size >= size - 4 || (bytes[1] == 2 && context_size)) {
    export_error(request, HTTPD_400, R"({"error":"invalid_backup_context"})");
    return;
  }
  if (bytes[1] == 0) {
    restore_rows_<Measurement>(request, bytes + 4, size - 4, context_size, now, recovery_epoch, archive_epoch,
                               &State::measurements);
  } else if (bytes[1] == 1) {
    restore_rows_<Weather>(request, bytes + 4, size - 4, context_size, now, recovery_epoch, archive_epoch,
                           &State::weather);
  } else {
    restore_rows_<SolarRadiation>(request, bytes + 4, size - 4, context_size, now, recovery_epoch, archive_epoch,
                                  &State::solar);
  }
}
}  // namespace esphome::openquatt_measurement_archive
