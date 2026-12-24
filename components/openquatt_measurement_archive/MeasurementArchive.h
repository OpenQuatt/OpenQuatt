#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace oq_measurement_archive {

constexpr size_t kSectorBytes = 4096;
constexpr uint32_t kOffset = 0x1E0000;
constexpr size_t kContextSectors = 16;
constexpr uint32_t kMeasurementOffset = kOffset + kContextSectors * kSectorBytes;
constexpr size_t kMeasurementSectors = 359;
constexpr uint32_t kWeatherOffset = kMeasurementOffset + kMeasurementSectors * kSectorBytes;
constexpr size_t kWeatherSectors = 207;
constexpr uint32_t kSolarOffset = kWeatherOffset + kWeatherSectors * kSectorBytes;
constexpr size_t kSolarSectors = 87;
constexpr uint32_t kEndOffset = kSolarOffset + kSolarSectors * kSectorBytes;
// Keep old firmware fail-closed during an interrupted erase. It already rejects
// recording preferences above 1 when archived data are present.
constexpr uint8_t kClearPending = 2;
inline bool clear_pending(uint8_t preference) { return preference == kClearPending || preference == kClearPending + 1; }
template <typename Save, typename Read>
bool save_archive_preference(uint8_t preference, Save save, Read read) {
  uint8_t verified = UINT8_MAX;
  return save(preference) && read(verified) && verified == preference;
}

constexpr uint16_t kSchema = 1;
// Older firmware stops when it encounters a newer ring sector schema.
constexpr uint16_t kImportedSectorSchema = 2;
constexpr uint32_t kRetentionS = 180U * 86400U;
constexpr uint32_t kClockToleranceS = 2;
constexpr int16_t kMissingTemperature = INT16_MIN;
constexpr int32_t kMissingHeat = INT32_MIN;
constexpr uint16_t kMissingWind = UINT16_MAX;
constexpr uint16_t kMissingSolar = UINT16_MAX;

enum Flags : uint16_t {
  HP1_RUNNING = 1U << 0,
  HP2_RUNNING = 1U << 1,
  BOILER = 1U << 2,
  DEFROST = 1U << 3,
  COOLING = 1U << 4,
  LIMITED = 1U << 5,
  SERVICE = 1U << 6,
  UNKNOWN_OPERATION = 1U << 7,
  MISSING_HEAT = 1U << 8,
  MISSING_TEMPERATURE = 1U << 9,
  GAP = 1U << 10,
  TRANSITION = 1U << 11,
  PARTIAL = 1U << 12,
  NEW_SESSION = 1U << 13,
  SYNTHESIZED_ZERO_FLOW = 1U << 14,
};

// Prefix for a measurement context, followed by the existing installation
// context bytes. Row and sector formats stay unchanged. Contexts without this
// prefix have no recorded heat route.
enum class HeatBoundary : uint8_t { HEAT_PUMPS = 1, SYSTEM = 2 };
struct __attribute__((packed)) HeatRoute {
  uint32_t magic = 0x3252514F;  // OQR2
  HeatBoundary boundary = HeatBoundary::HEAT_PUMPS;
  uint8_t flow_source = 0, supply_source = 0, reserved = 0;
  uint32_t flow_endpoint = 0, supply_endpoint = 0;
  float supply_offset_c = 0;
};
static_assert(sizeof(HeatRoute) == 20);

inline uint32_t checksum(const void* bytes, size_t size) {
  auto* data = static_cast<const uint8_t*>(bytes);
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

template <typename Row>
inline void seal(Row& row) {
  row.crc = checksum(&row, offsetof(Row, crc));
}
template <typename Row>
inline bool verified(const Row& row) {
  return row.crc == checksum(&row, offsetof(Row, crc));
}

struct __attribute__((packed)) Measurement {
  uint32_t epoch;
  int32_t heat_tenth_wh;
  int16_t room_start_centi, room_end_centi, outside_mean_centi, setpoint_centi;
  uint16_t duration_s, heat_valid_s, temperature_valid_s, flags;
  uint32_t crc;
};
static_assert(sizeof(Measurement) == 28);

// Live rows may follow a restart, a pause, or history just imported by HTTP.
// Do not double-count time already present at the tail of the archive.
inline bool prepare_live_measurement(Measurement& row, uint32_t last_epoch, bool new_session) {
  const auto duration = row.duration_s;
  if (!duration || row.epoch < duration || row.epoch <= last_epoch) return false;
  const auto start = row.epoch - duration;
  if (last_epoch && start < last_epoch && last_epoch - start > kClockToleranceS) return false;
  if (last_epoch && start > last_epoch && start - last_epoch > kClockToleranceS) row.flags |= GAP;
  if (new_session) row.flags |= NEW_SESSION;
  return true;
}

struct __attribute__((packed)) Weather {
  uint32_t epoch, first_hour_epoch, current_epoch;
  uint16_t current_speed_centi, current_direction_centi, valid_mask;
  int16_t outside_centi[5];
  uint16_t speed_centi[5];
  uint8_t direction_two_degrees[5], reserved;
  uint32_t crc;
};
static_assert(sizeof(Weather) == 48);

// Sidecar keyed by the weather receipt, so existing weather records remain readable.
struct __attribute__((packed)) SolarRadiation {
  uint32_t epoch;
  uint16_t wm2[5], reserved;
  uint32_t crc;
};
static_assert(sizeof(SolarRadiation) == 20);

struct __attribute__((packed)) Header {
  uint32_t magic;
  uint16_t schema, row_size;
  uint32_t sequence, context, boot, first_epoch, reserved, crc;
};
static_assert(sizeof(Header) == 32);

struct __attribute__((packed)) Context {
  uint32_t magic;
  uint16_t size, schema;
  uint8_t bytes[1024];
  uint32_t crc;
};
static_assert(sizeof(Context) == 1036);
constexpr size_t kContextsPerSector = kSectorBytes / sizeof(Context);
constexpr size_t kContextCapacity = kContextSectors * kContextsPerSector;
constexpr uint32_t kUnregisteredContext = kContextCapacity + 1;
static_assert(kContextCapacity <= 64);

constexpr uint64_t context_bit(uint32_t id) { return id && id <= kContextCapacity ? uint64_t{1} << (id - 1) : 0; }

template <typename Row>
constexpr size_t rows_per_sector() {
  return (kSectorBytes - sizeof(Header)) / sizeof(Row);
}
static_assert((kMeasurementSectors - 1) * rows_per_sector<Measurement>() >= 180U * 288U);
static_assert((kWeatherSectors - 1) * rows_per_sector<Weather>() >= 180U * 96U);
static_assert((kSolarSectors - 1) * rows_per_sector<SolarRadiation>() >= 180U * 96U);

// All offsets are relative to the existing openquatt_data partition.
struct Flash {
  virtual ~Flash() = default;
  virtual bool read(uint32_t offset, void* data, size_t size) = 0;
  virtual bool write(uint32_t offset, const void* data, size_t size) = 0;
  virtual bool erase(uint32_t offset) = 0;
};

inline bool clear_archive_sector(Flash& flash, uint32_t offset, uint8_t* scratch) {
  if (offset < kOffset || offset >= kEndOffset || offset % kSectorBytes != 0) return false;
  const auto erased = [&] {
    return std::all_of(scratch, scratch + kSectorBytes, [](uint8_t byte) { return byte == 0xFF; });
  };
  if (!flash.read(offset, scratch, kSectorBytes)) return false;
  return erased() || (flash.erase(offset) && flash.read(offset, scratch, kSectorBytes) && erased());
}

struct SectorIndex {
  uint32_t sequence = 0, first_epoch = 0, last_epoch = 0;
  uint8_t used = 0, valid = 0;
  uint16_t context = 0, schema = 0;
};
static_assert(sizeof(SectorIndex) == 20);

struct SnapshotCursor {
  uint32_t epoch;
  uint16_t sector;
  uint8_t row;
};
static_assert(sizeof(SnapshotCursor) == 8);

enum class ImportResult { MISSING, EXISTING, STORED, FULL, INVALID, IO_ERROR };

struct ArchivePeriod {
  uint32_t first_epoch = 0, last_epoch = 0;
  size_t count = 0;
};

template <typename Row, size_t Sectors, uint32_t Offset, uint32_t Magic>
class Ring {
  static_assert(rows_per_sector<Row>() <= UINT8_MAX);

 public:
  bool open(Flash& flash, SectorIndex* index, uint8_t* scratch, uint32_t boot) {
    flash_ = &flash;
    index_ = index;
    scratch_ = scratch;
    boot_ = boot;
    healthy_ = false;
    sequence_ = last_epoch_ = 0;
    active_ = import_active_ = Sectors;
    imported_ = false;
    for (size_t i = 0; i < Sectors; ++i) {
      if (!flash.read(Offset + i * kSectorBytes, scratch, kSectorBytes)) return false;
      index[i] = {};
      Header header;
      std::memcpy(&header, scratch, sizeof(header));
      if (header.magic != Magic || !verified(header)) continue;
      if ((header.schema != kSchema && header.schema != kImportedSectorSchema) || header.row_size != sizeof(Row))
        return false;
      auto& entry = index[i];
      if (!header.context || header.context > kUnregisteredContext) return false;
      entry.sequence = header.sequence;
      entry.first_epoch = header.first_epoch;
      entry.context = static_cast<uint16_t>(header.context);
      entry.schema = header.schema;
      for (size_t row = 0; row < rows_per_sector<Row>(); ++row) {
        Row value;
        std::memcpy(&value, scratch + sizeof(Header) + row * sizeof(Row), sizeof(value));
        const auto* raw = reinterpret_cast<const uint8_t*>(&value);
        if (std::all_of(raw, raw + sizeof(value), [](uint8_t byte) { return byte == 0xFF; })) continue;
        entry.used = row + 1;
        if (verified(value) && value.epoch >= header.first_epoch) {
          if (entry.valid == 0) entry.first_epoch = value.epoch;
          ++entry.valid;
          entry.last_epoch = std::max(entry.last_epoch, value.epoch);
          last_epoch_ = std::max(last_epoch_, value.epoch);
        }
      }
      sequence_ = std::max(sequence_, header.sequence);
      if (header.reserved > (header.schema == kImportedSectorSchema ? 1U : 0U)) return false;
      auto& cursor = header.schema == kImportedSectorSchema && header.reserved == 0 ? import_active_ : active_;
      if (cursor == Sectors || header.sequence > index[cursor].sequence) cursor = i;
      imported_ |= header.schema == kImportedSectorSchema;
    }
    // Resume unused slots after reboot. The collector marks its first new
    // observation window, avoiding a wasted sector for every restart.
    next_sector_ = active_ == Sectors ? 0 : (active_ + 1) % Sectors;
    healthy_ = true;
    return true;
  }

  void open_empty(Flash& flash, SectorIndex* index, uint8_t* scratch, uint32_t boot) {
    *this = {};
    flash_ = &flash;
    index_ = index;
    scratch_ = scratch;
    boot_ = boot;
    std::fill_n(index, Sectors, SectorIndex{});
    healthy_ = true;
  }

  bool append(Row row, uint32_t context) {
    if (!healthy_ || !valid_context_(context) || !row.epoch || row.epoch <= last_epoch_) return false;
    if (!can_append_(active_, row.epoch, context)) {
      const auto target = imported_ ? select_live_sector_() : next_sector_;
      if (sequence_ == UINT32_MAX || !flash_->erase(Offset + target * kSectorBytes) ||
          !start_sector_(target, imported_ ? kImportedSectorSchema : kSchema, row.epoch, context, imported_))
        return fail_();
      if (target == import_active_) import_active_ = Sectors;
      active_ = target;
      next_sector_ = (active_ + 1) % Sectors;
    }
    return write_row_(active_, row);
  }

  ImportResult find_import_epoch(uint32_t epoch) {
    if (!healthy_) return ImportResult::IO_ERROR;
    if (!epoch) return ImportResult::INVALID;
    for (size_t sector = 0; sector < Sectors; ++sector) {
      const auto& entry = index_[sector];
      if (!entry.valid || epoch < entry.first_epoch || epoch > entry.last_epoch) continue;
      if (!flash_->read(Offset + sector * kSectorBytes, scratch_, kSectorBytes)) return ImportResult::IO_ERROR;
      Header header;
      std::memcpy(&header, scratch_, sizeof(header));
      if (!matches_(header, entry)) return ImportResult::IO_ERROR;
      for (size_t row = 0; row < entry.used; ++row) {
        Row value;
        std::memcpy(&value, scratch_ + sizeof(Header) + row * sizeof(Row), sizeof(value));
        if (value.epoch == epoch && verified(value)) return ImportResult::EXISTING;
      }
    }
    return ImportResult::MISSING;
  }

  ImportResult import(Row row, uint32_t context) {
    return import_with_context(row, [&]() { return context; });
  }

  template <typename Resolve>
  ImportResult import_with_context(Row row, Resolve resolve, bool require_registered_context = false) {
    const auto existing = find_import_epoch(row.epoch);
    if (existing != ImportResult::MISSING) return existing;
    const auto context = resolve();
    if (!context) return ImportResult::IO_ERROR;
    if (!valid_context_(context) || (require_registered_context && context == kUnregisteredContext))
      return ImportResult::FULL;
    if (!can_append_(import_active_, row.epoch, context)) {
      size_t blank = Sectors;
      for (size_t sector = 0; sector < Sectors; ++sector) {
        if (index_[sector].sequence) continue;
        if (!flash_->read(Offset + sector * kSectorBytes, scratch_, kSectorBytes)) return ImportResult::IO_ERROR;
        if (std::all_of(scratch_, scratch_ + kSectorBytes, [](uint8_t byte) { return byte == 0xFF; })) {
          blank = sector;
          break;
        }
      }
      if (blank == Sectors) return ImportResult::FULL;
      if (!start_sector_(blank, kImportedSectorSchema, row.epoch, context)) {
        fail_();
        return ImportResult::IO_ERROR;
      }
      imported_ = true;
      import_active_ = blank;
    }
    return write_row_(import_active_, row) ? ImportResult::STORED : ImportResult::IO_ERROR;
  }

  template <typename Consumer>
  bool visit(uint32_t cutoff, Consumer consume) {
    if (!healthy_) return false;
    // Iterate the circular sector order, beginning with the oldest sector.
    const size_t oldest = active_ == Sectors ? next_sector_ : (active_ + 1) % Sectors;
    for (size_t n = 0; n < Sectors; ++n) {
      const size_t i = (oldest + n) % Sectors;
      if (!index_[i].sequence) continue;
      if (!flash_->read(Offset + i * kSectorBytes, scratch_, kSectorBytes)) return fail_();
      Header header;
      std::memcpy(&header, scratch_, sizeof(header));
      if (!matches_(header, index_[i])) return fail_();
      for (size_t j = 0; j < index_[i].used; ++j) {
        Row row;
        std::memcpy(&row, scratch_ + sizeof(Header) + j * sizeof(Row), sizeof(row));
        if (verified(row) && row.epoch >= cutoff && row.epoch >= header.first_epoch && !consume(row, header))
          return false;
      }
    }
    return true;
  }

  bool healthy() const { return healthy_; }
  uint32_t last_epoch() const { return last_epoch_; }
  ArchivePeriod period() const {
    ArchivePeriod result{};
    if (!index_) return result;
    result.last_epoch = last_epoch_;
    for (size_t i = 0; i < Sectors; ++i) {
      if (!index_[i].valid) continue;
      result.count += index_[i].valid;
      if (!result.first_epoch || index_[i].first_epoch < result.first_epoch) result.first_epoch = index_[i].first_epoch;
    }
    return result;
  }
  size_t count() const { return period().count; }
  uint64_t live_contexts() const {
    uint64_t result = 0;
    if (!index_) return result;
    for (size_t i = 0; i < Sectors; ++i)
      if (index_[i].valid) result |= context_bit(index_[i].context);
    return result;
  }

  // Caller copies under the writer mutex. The reader then uses its own
  // scratch and checks the sector generation before using any captured slots.
  size_t copy_index(SectorIndex (&target)[Sectors]) const {
    if (index_)
      std::memcpy(target, index_, sizeof(target));
    else
      std::fill_n(target, Sectors, SectorIndex{});
    return active_ == Sectors ? 0 : (active_ + 1) % Sectors;
  }

  template <typename Consumer>
  static bool visit_snapshot(Flash& flash, const SectorIndex (&index)[Sectors], size_t oldest, uint32_t from,
                             uint32_t until, uint8_t* scratch, Consumer consume, SnapshotCursor* heap = nullptr) {
    for (const auto& entry : index) {
      if (entry.valid && entry.schema == kImportedSectorSchema)
        return heap && visit_merged_(flash, index, from, until, consume, heap);
    }
    // Only the final sector that starts before the requested day can overlap
    // that day. The copied index is in chronological ring order.
    size_t start = 0;
    for (size_t n = 0; n < Sectors; ++n) {
      const auto& entry = index[(oldest + n) % Sectors];
      if (entry.valid && entry.first_epoch <= from) start = n;
    }
    for (size_t n = start; n < Sectors; ++n) {
      const size_t i = (oldest + n) % Sectors;
      const auto& entry = index[i];
      if (!entry.valid || entry.first_epoch >= until) continue;
      if (entry.used > rows_per_sector<Row>() || !flash.read(Offset + i * kSectorBytes, scratch, kSectorBytes))
        return false;
      Header header;
      std::memcpy(&header, scratch, sizeof(header));
      if (!matches_(header, entry)) return false;
      for (size_t j = 0; j < entry.used; ++j) {
        Row row;
        std::memcpy(&row, scratch + sizeof(Header) + j * sizeof(Row), sizeof(row));
        if (verified(row) && row.epoch >= header.first_epoch && row.epoch >= from && row.epoch < until &&
            !consume(row, header))
          return false;
      }
    }
    return true;
  }

 private:
  static bool valid_context_(uint32_t context) { return context > 0 && context <= kUnregisteredContext; }

  bool can_append_(size_t cursor, uint32_t epoch, uint32_t context) const {
    return cursor < Sectors && index_[cursor].context == context && index_[cursor].used < rows_per_sector<Row>() &&
           epoch >= index_[cursor].first_epoch && epoch > index_[cursor].last_epoch;
  }

  size_t select_live_sector_() const {
    size_t oldest = next_sector_;
    for (size_t sector = 0; sector < Sectors; ++sector) {
      if (!index_[sector].sequence) return sector;
      if (sector != active_ && index_[sector].last_epoch < index_[oldest].last_epoch) oldest = sector;
    }
    return oldest;
  }

  bool start_sector_(size_t sector, uint16_t schema, uint32_t epoch, uint32_t context, bool live = false) {
    if (sequence_ == UINT32_MAX) return false;
    Header header{Magic, schema, sizeof(Row), sequence_ + 1, context, boot_, epoch, live ? 1U : 0U, 0};
    seal(header);
    const auto offset = Offset + sector * kSectorBytes;
    if (!flash_->write(offset, &header, sizeof(header)) || !flash_->read(offset, scratch_, sizeof(header)) ||
        std::memcmp(scratch_, &header, sizeof(header)) != 0)
      return false;
    sequence_ = header.sequence;
    index_[sector] = {sequence_, epoch, 0, 0, 0, static_cast<uint16_t>(context), schema};
    return true;
  }

  bool write_row_(size_t sector, Row row) {
    auto& entry = index_[sector];
    seal(row);
    const auto offset = Offset + sector * kSectorBytes + sizeof(Header) + entry.used * sizeof(Row);
    // Even an ambiguous write consumes the slot. Reopening reconciles flash.
    ++entry.used;
    if (!flash_->write(offset, &row, sizeof(row)) || !flash_->read(offset, scratch_, sizeof(row)) ||
        std::memcmp(scratch_, &row, sizeof(row)) != 0)
      return fail_();
    if (!entry.valid) entry.first_epoch = row.epoch;
    ++entry.valid;
    entry.last_epoch = row.epoch;
    last_epoch_ = std::max(last_epoch_, row.epoch);
    return true;
  }

  static bool matches_(const Header& header, const SectorIndex& entry) {
    return verified(header) && header.magic == Magic && header.schema == entry.schema &&
           header.row_size == sizeof(Row) && header.sequence == entry.sequence && header.context == entry.context;
  }

  static bool read_snapshot_header_(Flash& flash, size_t sector, const SectorIndex& entry, Header& header) {
    return flash.read(Offset + sector * kSectorBytes, &header, sizeof(header)) && matches_(header, entry);
  }

  static bool find_snapshot_row_(Flash& flash, const SectorIndex& entry, uint32_t from, uint32_t until,
                                 SnapshotCursor& cursor, Row& row) {
    cursor.epoch = 0;
    while (cursor.row < entry.used) {
      const auto offset = Offset + cursor.sector * kSectorBytes + sizeof(Header) + cursor.row * sizeof(Row);
      if (!flash.read(offset, &row, sizeof(row))) return false;
      if (verified(row) && row.epoch >= entry.first_epoch && row.epoch >= from) {
        if (row.epoch < until) cursor.epoch = row.epoch;
        return true;
      }
      ++cursor.row;
    }
    return true;
  }

  template <typename Consumer>
  static bool visit_merged_(Flash& flash, const SectorIndex (&index)[Sectors], uint32_t from, uint32_t until,
                            Consumer consume, SnapshotCursor* heap) {
    const auto later = [](const SnapshotCursor& a, const SnapshotCursor& b) { return a.epoch > b.epoch; };
    size_t count = 0;
    Header header;
    Row row;
    for (size_t sector = 0; sector < Sectors; ++sector) {
      const auto& entry = index[sector];
      if (!entry.valid || entry.first_epoch >= until || entry.last_epoch < from) continue;
      if (!read_snapshot_header_(flash, sector, entry, header)) return false;
      SnapshotCursor cursor{0, static_cast<uint16_t>(sector), 0};
      if (!find_snapshot_row_(flash, entry, from, until, cursor, row)) return false;
      if (cursor.epoch) heap[count++] = cursor;
    }
    std::make_heap(heap, heap + count, later);
    uint32_t previous = 0;
    while (count) {
      std::pop_heap(heap, heap + count, later);
      auto cursor = heap[--count];
      const auto& entry = index[cursor.sector];
      const auto epoch = cursor.epoch;
      if (!read_snapshot_header_(flash, cursor.sector, entry, header) ||
          !find_snapshot_row_(flash, entry, epoch, until, cursor, row) || cursor.epoch != epoch || epoch <= previous ||
          !consume(row, header))
        return false;
      previous = epoch;
      ++cursor.row;
      if (!find_snapshot_row_(flash, entry, from, until, cursor, row)) return false;
      if (cursor.epoch) {
        heap[count++] = cursor;
        std::push_heap(heap, heap + count, later);
      }
    }
    for (size_t sector = 0; sector < Sectors; ++sector) {
      const auto& entry = index[sector];
      if (entry.valid && entry.first_epoch < until && entry.last_epoch >= from &&
          !read_snapshot_header_(flash, sector, entry, header))
        return false;
    }
    return true;
  }

  bool fail_() {
    healthy_ = false;
    return false;
  }
  Flash* flash_ = nullptr;
  SectorIndex* index_ = nullptr;
  uint8_t* scratch_ = nullptr;
  uint32_t boot_ = 0, sequence_ = 0, last_epoch_ = 0;
  size_t active_ = Sectors, import_active_ = Sectors, next_sector_ = 0;
  bool healthy_ = false, imported_ = false;
};

using Measurements = Ring<Measurement, kMeasurementSectors, kMeasurementOffset, 0x314D514F>;
using WeatherHistory = Ring<Weather, kWeatherSectors, kWeatherOffset, 0x3157514F>;
using SolarHistory = Ring<SolarRadiation, kSolarSectors, kSolarOffset, 0x3153514F>;

// Slots remain immutable while either ring references them. Reclaim only
// entire unreferenced sectors. The fallback ID has no flash slot.
class Contexts {
 public:
  bool open(Flash& flash, Context& record, uint8_t* readback) {
    flash_ = &flash;
    record_ = &record;
    readback_ = readback;
    return true;
  }
  uint32_t revision() const { return revision_; }
  void invalidate() { ++revision_; }
  uint32_t bind(const void* bytes, size_t size, uint64_t live) {
    if (!size || size > sizeof(Context::bytes)) return 0;
    auto& value = *record_;
    size_t empty = kContextCapacity;
    for (size_t i = 0; i < kContextCapacity; ++i) {
      if (!flash_->read(offset_(i), &value, sizeof(value))) return 0;
      if (value.magic == 0xFFFFFFFF && empty == kContextCapacity && !(live & context_bit(i + 1))) {
        const auto* raw = reinterpret_cast<const uint8_t*>(&value);
        if (std::all_of(raw, raw + sizeof(value), [](uint8_t byte) { return byte == 0xFF; })) empty = i;
      }
      if (value.magic == kMagic && value.schema == kSchema && value.size == size && verified(value) &&
          std::memcmp(value.bytes, bytes, size) == 0)
        return i + 1;
    }
    if (empty == kContextCapacity) {
      constexpr uint64_t sector_slots = (uint64_t{1} << kContextsPerSector) - 1;
      for (size_t sector = 0; sector < kContextSectors; ++sector) {
        const size_t first = sector * kContextsPerSector;
        if (live & (sector_slots << first)) continue;
        // Readers reject a snapshot spanning any attempted slot reuse.
        ++revision_;
        if (!flash_->erase(offset_(first))) return 0;
        empty = first;
        break;
      }
      if (empty == kContextCapacity) return kUnregisteredContext;
    }
    std::memset(&value, 0, sizeof(value));
    value.magic = kMagic;
    value.schema = kSchema;
    value.size = size;
    std::memcpy(value.bytes, bytes, size);
    seal(value);
    if (!flash_->write(offset_(empty), &value, sizeof(value)) ||
        !flash_->read(offset_(empty), readback_, sizeof(value)) || std::memcmp(readback_, &value, sizeof(value)))
      return 0;
    return empty + 1;
  }

  static bool read_heat_route(Flash& flash, uint32_t id, Context& scratch, HeatRoute& route) {
    route = {};
    route.magic = 0;  // Legacy or temporarily unregistered context.
    if (id == kUnregisteredContext) return true;
    if (!read_context(flash, id, scratch)) return false;
    if (scratch.size >= sizeof(HeatRoute)) std::memcpy(&route, scratch.bytes, sizeof(route));
    if (route.magic != HeatRoute{}.magic) route.magic = 0;
    return true;
  }

  static bool read_context(Flash& flash, uint32_t id, Context& result) {
    return id > 0 && id <= kContextCapacity && flash.read(offset_(id - 1), &result, sizeof(result)) &&
           result.magic == kMagic && result.schema == kSchema && result.size > 0 &&
           result.size <= sizeof(result.bytes) && verified(result);
  }

 private:
  static constexpr uint32_t kMagic = 0x3143514F;
  static uint32_t offset_(size_t i) {
    return kOffset + (i / kContextsPerSector) * kSectorBytes + (i % kContextsPerSector) * sizeof(Context);
  }
  Flash* flash_ = nullptr;
  Context* record_ = nullptr;
  uint8_t* readback_ = nullptr;
  uint32_t revision_ = 0;
};

struct Sample {
  uint64_t monotonic_ms = 0;
  uint32_t epoch = 0, context = 0;
  float room_c = NAN, outside_c = NAN, heat_w = NAN, setpoint_c = NAN;
  uint16_t flags = 0;
};
inline int16_t temperature(double c) {
  return std::isfinite(c) && c >= -100 && c <= 150 ? static_cast<int16_t>(std::lround(c * 100)) : kMissingTemperature;
}
class Collector {
 public:
  void reset() { *this = {}; }

  bool discard_overlapping(uint32_t last_epoch) {
    if (!first_.monotonic_ms || first_.epoch >= last_epoch || last_epoch - first_.epoch <= kClockToleranceS)
      return false;
    reset();
    flags_ = GAP;
    return true;
  }

  template <typename Emit>
  bool observe(const Sample& sample, Emit emit) {
    if (!sample.epoch || !sample.monotonic_ms || !sample.context) return interrupt(emit);
    if (previous_.monotonic_ms && sample.monotonic_ms == previous_.monotonic_ms) return true;
    if (previous_.monotonic_ms) {
      const auto elapsed = static_cast<int64_t>(sample.monotonic_ms) - static_cast<int64_t>(previous_.monotonic_ms);
      if ((elapsed < 0 || elapsed > 300000 || !clock_agrees_(sample, previous_) || !clock_agrees_(sample, first_)) &&
          !interrupt(emit))
        return false;
      if (previous_.monotonic_ms && sample.context != previous_.context && !finish_partial(emit)) return false;
    }
    if (!previous_.monotonic_ms) {
      first_ = previous_ = sample;
      return true;
    }
    const uint64_t dt = sample.monotonic_ms - previous_.monotonic_ms;
    flags_ |= sample.flags | previous_.flags;
    if (sample.flags != previous_.flags || temperature(sample.setpoint_c) != temperature(previous_.setpoint_c))
      flags_ |= TRANSITION;
    if (dt <= 30000) {
      if (std::isfinite(sample.heat_w) && std::isfinite(previous_.heat_w) && std::abs(sample.heat_w) <= 50000 &&
          std::abs(previous_.heat_w) <= 50000) {
        heat_ws_ += (sample.heat_w + previous_.heat_w) * 0.5 * dt / 1000;
        heat_ms_ += dt;
      } else
        flags_ |= MISSING_HEAT;
      const bool outside_valid = std::isfinite(sample.outside_c) && std::isfinite(previous_.outside_c);
      if (outside_valid) {
        outside_sum_ += (sample.outside_c + previous_.outside_c) * 0.5 * dt;
        outside_ms_ += dt;
      }
      if (outside_valid && std::isfinite(sample.room_c) && std::isfinite(previous_.room_c))
        temperature_ms_ += dt;
      else
        flags_ |= MISSING_TEMPERATURE;
    } else
      flags_ |= GAP;
    previous_ = sample;
    const uint64_t span = sample.monotonic_ms - first_.monotonic_ms;
    if (span < 300000) return true;
    const bool success = emit_row_(span > 330000, emit);
    reset();
    first_ = previous_ = sample;
    return success;
  }

  template <typename Emit>
  bool finish_partial(Emit emit) {
    const bool has_duration = previous_.monotonic_ms > first_.monotonic_ms;
    const bool success = !has_duration || emit_row_(true, emit);
    const auto pending_gap = has_duration ? 0 : (flags_ & GAP);
    reset();
    flags_ = pending_gap;
    return success;
  }

  template <typename Emit>
  bool interrupt(Emit emit) {
    const bool interrupted = previous_.monotonic_ms || (flags_ & GAP);
    const bool success = finish_partial(emit);
    if (interrupted) flags_ = GAP;
    return success;
  }

 private:
  static bool clock_agrees_(const Sample& sample, const Sample& earlier) {
    const auto monotonic = static_cast<int64_t>(sample.monotonic_ms) - static_cast<int64_t>(earlier.monotonic_ms);
    const auto utc = (static_cast<int64_t>(sample.epoch) - earlier.epoch) * 1000;
    return std::abs(utc - monotonic) <= kClockToleranceS * 1000;
  }

  template <typename Emit>
  bool emit_row_(bool partial, Emit& emit) const {
    Measurement row{};
    row.epoch = previous_.epoch;
    row.duration_s = std::min<uint64_t>((previous_.monotonic_ms - first_.monotonic_ms) / 1000, UINT16_MAX);
    row.heat_valid_s = heat_ms_ / 1000;
    row.temperature_valid_s = temperature_ms_ / 1000;
    row.flags = flags_ | (partial ? PARTIAL : 0);
    row.heat_tenth_wh = row.heat_valid_s ? static_cast<int32_t>(std::lround(heat_ws_ / 360)) : kMissingHeat;
    row.outside_mean_centi = outside_ms_ ? temperature(outside_sum_ / outside_ms_) : kMissingTemperature;
    row.room_start_centi = temperature(first_.room_c);
    row.room_end_centi = temperature(previous_.room_c);
    row.setpoint_centi = temperature(previous_.setpoint_c);
    return emit(row, previous_.context);
  }

  Sample first_, previous_;
  double heat_ws_ = 0, outside_sum_ = 0;
  uint64_t heat_ms_ = 0, outside_ms_ = 0, temperature_ms_ = 0;
  uint16_t flags_ = 0;
};

}  // namespace oq_measurement_archive
