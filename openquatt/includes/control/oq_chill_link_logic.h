#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cmath>

// OpenQuatt <-> Chill controller link protocol ("chill link", version 1).
//
// OpenQuatt coordinates external Chill cooling units over the local network. This
// header is the complete, transport-agnostic contract: frame layout,
// authentication, replay protection, discovery and per-slot link state. It holds
// no socket or ESPHome code (components/openquatt_chill_link owns the socket) and
// is exercised by tests/host/oq_chill_link_logic_test.cpp. It carries only the
// abstract command/status contract; the Chill's own RS485/Modbus protocol lives
// in the separate controller firmware and never appears here.
//
// Frame layout (multi-byte fields little endian):
//    0  3  magic "OQC"
//    3  1  protocol version (1)
//    4  1  frame type (1 = status, 2 = command, 3 = telemetry, 4 = configuration)
//    5  6  sender id (the sender's MAC address)
//   11  4  sender session nonce (random per boot, never 0)
//   15  4  sequence number (strictly increasing within a session)
//   19  4  challenge: the sender's current challenge for the receiver (0 = none)
//   23  4  echo: the latest challenge the sender has received from the receiver
//   27  .  payload
//   -8  8  SipHash-2-4 tag over every preceding byte, keyed from the pairing code
//
// Status payload (controller -> broadcast; doubles as the discovery beacon):
//   27  1  active mode (0 off, 1 cool, 2 heat)
//   28  1  flags: bit0 flow ok, bit1 fault, bit2 water-out valid,
//             bits3-5 condensate water tank (0 unknown, 1 ok, 2 half full, 3 full, 4 missing),
//             bit6 running (the unit is actively cooling or heating, compressor on),
//             bit7 firmware update available (display only; older OpenQuatt ignores it)
//   29  2  water-out temperature in 0.1 degC, signed
//   31  1  name length n (<= 24), followed by n bytes of printable ASCII
//    .  1  firmware length m (<= 16), followed by m bytes of printable ASCII
//
// Command payload (OpenQuatt -> controller, unicast to the controller's address):
//   27  6  target controller id
//   33  1  mode (0 off, 1 cool, 2 heat)
//   34  1  flags: bit0 enable, bits1-2 fan preset (0 the controller's own setting,
//             1 low, 2 normal, 3 high; only with enable), bit3 flow test (only without
//             enable: the controller runs its water-side flow test, compressor off),
//             bit4 purge (only without enable and flow test: compressor and the unit's
//             pump off so OpenQuatt's pump can push the air out), bit5 purge with the
//             water-side valve open (else closed). Older controllers ignore bits1-7, so
//             they simply stay off.
//   35  2  setpoint in 0.1 degC, signed
//   37  1  startup sound (a kStartupSounds id) the controller plays when the unit gets power; it
//             keeps the last one it received. Optional (appended field): OpenQuatt only appends
//             it for a controller that reports kFeatureStartupSound in its telemetry, because
//             older controllers reject a longer command.
//   38  1  on/off as OpenQuatt shows it (OnOff: 1 off, 2 on; 0 unknown): the user's switch for
//             this unit, also while the coordination keeps it idle or held off; off while OpenQuatt
//             does not run the unit at all. Optional (appended field, after the startup sound, which
//             is then kStartupSoundKeep when OpenQuatt sends none): OpenQuatt only appends it for a
//             controller that reports kFeatureButton.
//   39  1  button presses handled: the controller's press counter (telemetry byte 58) as OpenQuatt
//             last took it in, for this controller session. With 38 the controller shows at once what
//             its presses do: the on/off, flipped once for every press OpenQuatt has not handled yet.
//             Optional (appended field, after 38; missing while OpenQuatt does not take presses).
//
// Telemetry payload (controller -> broadcast, only while OpenQuatt commands it).
// The measurements are display values. The appended configuration acknowledgement
// and usage state are used to synchronize the user's telemetry choice. Older
// OpenQuatt versions do not know frame type 3 and ignore it quietly. Receivers
// ignore bytes after the fields they know, so fields can be appended later.
//   27  2  water-in temperature in 0.1 degC, signed (kUnknownDeci = unknown)
//   29  2  room temperature in 0.1 degC, signed
//   31  2  air-coil temperature in 0.1 degC, signed
//   33  2  compressor discharge temperature in 0.1 degC, signed
//   35  2  compressor suction temperature in 0.1 degC, signed
//   37  2  suction pressure in 0.1 bar (gauge), signed
//   39  2  fan speed in rpm (0xffff = unknown)
//   41  2  fan target speed in rpm (0xffff = unknown)
//   43  2  pump speed in rpm (0xffff = unknown)
//   45  1  relative humidity in percent (0xff = unknown)
//   46  1  active fan preset (0 unknown, 1 low, 2 normal, 3 high)
//   47  1  flags: bit0 compressor on, bit1 four-way valve reversed (heating),
//             bit2 solenoid valve open, bit3 flags valid
//   48  1  expansion valve opening in percent (0xff = unknown); optional (appended field)
//   49  1  flow test state (FlowTest); optional (appended field, missing = not supported)
//   50  1  flow test seconds running; optional (appended field)
//   51  1  purge state (PurgeState); optional (appended field, missing = not supported)
//   52  1  attention (Attention): why the unit is held off or waits; optional (appended field,
//             missing = not supported)
//   53  2  minutes the attention has lasted (0xffff = unknown); optional (appended field)
//   55  2  minutes until the controller releases the unit by itself (0xffff = not on a
//             timer); optional (appended field)
//   57  1  features: bit0 the controller takes the startup sound from the command
//             (kFeatureStartupSound), bit1 it has an on/off button (kFeatureButton);
//             optional (appended field, missing = none)
//   58  1  presses of the controller's on/off button, a counter that wraps at 256 and
//             starts at 0 when the controller starts; meaningful only with kFeatureButton.
//             OpenQuatt switches the unit on or off for each new press. Optional
//             (appended field)
//
// Configuration payload (OpenQuatt -> controller, authenticated unicast):
//   27  6  target controller id
//   33  4  nonzero request revision, unique within the sender session
//   37  1  usage request in bits 0-1 (0 keep, 1 off, 2 on); linked ID action
//             in bits 2-3 (0 keep, 1 clear, 2 set)
//   38 16  linked OpenQuatt UUID bytes, meaningful only for the set action
// Telemetry appends a configuration acknowledgement revision (4 bytes) and usage
// state (1 byte: 0 unknown, 1/2 unconfirmed off/on, 3/4 confirmed off/on).
//
// A receiver applies a payload only from an authentic frame of a bound peer
// session with a new sequence number. It binds a peer session (a nonce it has not
// bound before) only after a frame of that session echoes a fresh challenge the
// receiver issued when it first saw that session. Recorded frames of any earlier
// session echo stale challenges, so they can never bind or disturb the bound
// session; a forged or replayed frame can at worst delay a handshake. The
// controller falls back to off when no valid command arrives for
// kCommandTimeoutMs, and OpenQuatt fails closed when status goes stale.

namespace oq_chill_link {

constexpr uint8_t kVersion = 1;
constexpr uint16_t kDefaultPort = 18530;
constexpr size_t kIdLen = 6;
constexpr size_t kTagLen = 8;
constexpr size_t kHeaderLen = 27;
constexpr size_t kMaxNameLen = 24;
constexpr size_t kMaxFwLen = 16;
constexpr size_t kCommandFrameLen = kHeaderLen + 10 + kTagLen;
constexpr size_t kMinStatusFrameLen = kHeaderLen + 6 + kTagLen;
constexpr size_t kMaxFrameLen = kMinStatusFrameLen + kMaxNameLen + kMaxFwLen;
constexpr size_t kConfigurationFrameLen = kHeaderLen + kIdLen + 4 + 1 + 16 + kTagLen;
static_assert(kConfigurationFrameLen <= kMaxFrameLen, "configuration must fit the shared frame buffer");
constexpr size_t kTelemetryPayloadLen = 21;
constexpr size_t kMinTelemetryFrameLen = kHeaderLen + kTelemetryPayloadLen + kTagLen;
static_assert(kMinTelemetryFrameLen + 16 <= kMaxFrameLen, "extended telemetry must fit the shared frame buffer");
constexpr int16_t kUnknownDeci = INT16_MIN;
constexpr size_t kTelemetryJsonBudget = 255;  // stays within a Home Assistant state
constexpr uint32_t kStatusIntervalMs = 2000;
constexpr uint32_t kCommandIntervalMs = 2000;
constexpr uint32_t kLinkStaleMs = 15000;
constexpr uint32_t kCommandTimeoutMs = 30000;
constexpr uint32_t kDiscoveryExpiryMs = 30000;
constexpr size_t kMinCodeLen = 8;
constexpr size_t kMaxCodeLen = 32;
constexpr size_t kPairingCodeTextLen = 19;  // XXXX-XXXX-XXXX-XXXX
constexpr size_t kMaxSlots = 4;
constexpr size_t kMaxDiscovered = 6;
constexpr size_t kDiscoveryJsonBudget = 255;  // stays within a Home Assistant state

enum class FrameType : uint8_t { STATUS = 1, COMMAND = 2, TELEMETRY = 3, CONFIGURATION = 4 };
enum class Mode : uint8_t { OFF = 0, COOL = 1, HEAT = 2 };
// Fan preset (abstract; how the controller maps it onto the unit is its business).
// DEFAULT in a command keeps the controller's own setting; in telemetry it means unknown.
enum class FanMode : uint8_t { DEFAULT = 0, LOW = 1, NORMAL = 2, HIGH = 3 };
// Water-side flow test as the controller reports it. The controller judges the result;
// UNSUPPORTED means the controller does not report it (older firmware).
enum class FlowTest : uint8_t {
  IDLE = 0,     // not run since the controller started
  RUNNING = 1,  // stopping the unit or circulating
  PASSED = 2,   // water flowed with the pump running
  NO_FLOW = 3,  // the pump ran but no flow was detected
  NO_PUMP = 4,  // the pump did not run
  ABORTED = 5,  // stopped early (cancelled, fault or lost contact with the unit)
  UNSUPPORTED = 0xff,
};
// Features a controller reports in its telemetry (appended field).
constexpr uint8_t kFeatureStartupSound = 0x01;  // takes the startup sound from the command
constexpr uint8_t kFeatureButton = 0x02;        // has an on/off button; telemetry carries its presses

// Startup sound the controller plays when the unit gets power. Ids are part of the protocol:
// never renumber or reuse one. The key is the option both sides show; the selects on both sides
// store the position of their option, so new entries go at the end of this table only;
// the tunes themselves live in the controller firmware, which falls back to its default for an
// id it does not know. kStartupSoundKeep in a command keeps the controller's own setting.
constexpr uint8_t kStartupSoundOff = 0;
constexpr uint8_t kStartupSoundDefault = 1;
constexpr uint8_t kStartupSoundCustom = 200;  // the melody the user entered on the controller
constexpr uint8_t kStartupSoundKeep = 0xff;
struct StartupSound {
  uint8_t id;
  const char* key;
};
constexpr StartupSound kStartupSounds[] = {
    {kStartupSoundOff, "uit"},
    // OpenChill's own tunes.
    {kStartupSoundDefault, "dansje"},
    {2, "oq chill"},
    {3, "zigzag"},
    {4, "bovenin"},
    {5, "schommel"},
    {6, "raketje"},
    {7, "pingpong"},
    {8, "trillertje"},
    {9, "vraag en antwoord"},
    // Public-domain classics.
    {20, "wilhelm tell"},
    {21, "bergkoning"},
    {22, "ode an die freude"},
    {23, "the entertainer"},
    {24, "westminster"},
    {25, "kleine nachtmusik"},
    {26, "fur elise"},
    {27, "alla turca"},
    {kStartupSoundCustom, "eigen melodie"},
};

// The key for an id, or nullptr for an id this side does not know.
inline const char* startup_sound_key(uint8_t id) {
  for (const auto& sound : kStartupSounds) {
    if (sound.id == id) return sound.key;
  }
  return nullptr;
}

// The id for a key, or kStartupSoundKeep for a key this side does not know.
inline uint8_t startup_sound_id(const char* key) {
  if (key == nullptr) return kStartupSoundKeep;
  for (const auto& sound : kStartupSounds) {
    if (strcmp(sound.key, key) == 0) return sound.id;
  }
  return kStartupSoundKeep;
}

// Purge request: the unit's compressor and pump stay off while OpenQuatt circulates;
// first with the water-side valve closed, then open (abstract; the controller maps it).
enum class Purge : uint8_t { NONE = 0, VALVE_CLOSED = 1, VALVE_OPEN = 2 };
// The unit's on/off as OpenQuatt shows it to the user (command byte 38).
enum class OnOff : uint8_t { UNKNOWN = 0, OFF = 1, ON = 2 };
// Purge as the controller reports it. UNSUPPORTED: older firmware.
enum class PurgeState : uint8_t {
  NONE = 0,
  STOPPING = 1,  // waiting for the compressor to stop
  VALVE_CLOSED = 2,
  VALVE_OPEN = 3,
  UNSUPPORTED = 0xff,
};
// Why the controller holds the unit off or the unit waits, as the controller judges it from
// its own reading of the unit (abstract). Display only: OpenQuatt decides on the fault flag.
// UNSUPPORTED: older firmware. A value a receiver does not know yet comes from newer firmware;
// it is kept as it is, so the receiver can tell it apart from older firmware.
enum class Attention : uint8_t {
  NONE = 0,
  UNIT_SILENT = 1,      // the controller gets no answer from the unit (fault)
  UNIT_FAULT = 2,       // the unit reports a fault (fault)
  UNIT_LOCKED = 3,      // the unit locked itself after repeated protections; a power cycle clears it (fault)
  FROST_WAIT = 4,       // after a frost protection: off until the unit has rested and its water side is warm (fault)
  FROST_PAUSE = 5,      // after repeated frost protections: off until a fixed time (fault)
  UNIT_PROTECTION = 6,  // the unit holds a temporary protection and does not start yet (no fault)
  UNSUPPORTED = 0xff,
};

inline const char* fan_mode_name(FanMode fan) {
  switch (fan) {
    case FanMode::LOW:
      return "low";
    case FanMode::NORMAL:
      return "normal";
    case FanMode::HIGH:
      return "high";
    case FanMode::DEFAULT:
    default:
      return "default";
  }
}
// Condensate water tank as reported by the controller (abstract; how it is sensed
// is the controller's business).
enum class WaterTank : uint8_t { UNKNOWN = 0, OK = 1, HALF = 2, FULL = 3, MISSING = 4 };

inline const char* water_tank_name(WaterTank tank) {
  switch (tank) {
    case WaterTank::OK:
      return "ok";
    case WaterTank::HALF:
      return "half";
    case WaterTank::FULL:
      return "full";
    case WaterTank::MISSING:
      return "missing";
    case WaterTank::UNKNOWN:
    default:
      return "unknown";
  }
}

struct PeerId {
  uint8_t bytes[kIdLen] = {0, 0, 0, 0, 0, 0};
};

inline bool operator==(const PeerId& a, const PeerId& b) { return memcmp(a.bytes, b.bytes, kIdLen) == 0; }
inline bool operator!=(const PeerId& a, const PeerId& b) { return !(a == b); }
inline bool id_is_zero(const PeerId& id) { return id == PeerId{}; }

struct Key {
  uint64_t k0 = 0;
  uint64_t k1 = 0;
};

// --- Little-endian helpers -------------------------------------------------

inline uint64_t load_le64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
  return v;
}

inline void put_u16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

inline void put_u32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

inline uint16_t get_u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

inline uint32_t get_u32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

// --- SipHash-2-4 (Aumasson & Bernstein), a keyed 64-bit MAC for short frames --

inline uint64_t rotl64(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }

inline void sip_round(uint64_t& v0, uint64_t& v1, uint64_t& v2, uint64_t& v3) {
  v0 += v1;
  v1 = rotl64(v1, 13);
  v1 ^= v0;
  v0 = rotl64(v0, 32);
  v2 += v3;
  v3 = rotl64(v3, 16);
  v3 ^= v2;
  v0 += v3;
  v3 = rotl64(v3, 21);
  v3 ^= v0;
  v2 += v1;
  v1 = rotl64(v1, 17);
  v1 ^= v2;
  v2 = rotl64(v2, 32);
}

inline uint64_t siphash24(const Key& key, const uint8_t* data, size_t len) {
  uint64_t v0 = 0x736f6d6570736575ULL ^ key.k0;
  uint64_t v1 = 0x646f72616e646f6dULL ^ key.k1;
  uint64_t v2 = 0x6c7967656e657261ULL ^ key.k0;
  uint64_t v3 = 0x7465646279746573ULL ^ key.k1;
  const size_t full = len - (len % 8);
  for (size_t i = 0; i < full; i += 8) {
    const uint64_t m = load_le64(data + i);
    v3 ^= m;
    sip_round(v0, v1, v2, v3);
    sip_round(v0, v1, v2, v3);
    v0 ^= m;
  }
  uint64_t last = static_cast<uint64_t>(len & 0xff) << 56;
  for (size_t i = 0; i < len % 8; i++) last |= static_cast<uint64_t>(data[full + i]) << (8 * i);
  v3 ^= last;
  sip_round(v0, v1, v2, v3);
  sip_round(v0, v1, v2, v3);
  v0 ^= last;
  v2 ^= 0xff;
  for (int i = 0; i < 4; i++) sip_round(v0, v1, v2, v3);
  return v0 ^ v1 ^ v2 ^ v3;
}

inline Key key_from_bytes(const uint8_t bytes[16]) { return Key{load_le64(bytes), load_le64(bytes + 8)}; }

// --- Pairing code ----------------------------------------------------------
//
// A controller shows its pairing code (generated once, e.g. "7KQ2-M9XD-4TPA-W1HC");
// the user enters it in OpenQuatt when pairing. Both sides normalise the code the
// same way (alphanumerics only, upper case, Crockford look-alikes O->0, I/L->1)
// and derive the 128-bit link key from it with a keyed SipHash expansion.

constexpr char kCodeAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

// Returns the normalised length, or 0 when the code is too short or too long.
inline size_t normalize_code(const char* code, char* out, size_t cap) {
  if (code == nullptr || out == nullptr || cap == 0) return 0;
  size_t n = 0;
  for (const char* p = code; *p != '\0'; p++) {
    char ch = *p;
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    const bool alnum = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
    if (!alnum) continue;
    if (ch == 'O') ch = '0';
    if (ch == 'I' || ch == 'L') ch = '1';
    if (n + 1 >= cap || n >= kMaxCodeLen) {
      out[0] = '\0';
      return 0;
    }
    out[n++] = ch;
  }
  out[n] = '\0';
  if (n < kMinCodeLen) {
    out[0] = '\0';
    return 0;
  }
  return n;
}

// Domain-separation keys for the expansion ("OQChillLink-KDF1" / "OQChillLink-KDF2").
inline Key kdf_key(uint8_t which) {
  uint8_t label[16] = {'O', 'Q', 'C', 'h', 'i', 'l', 'l', 'L', 'i', 'n', 'k', '-', 'K', 'D', 'F', '1'};
  label[15] = static_cast<uint8_t>('0' + which);
  return key_from_bytes(label);
}

inline bool derive_key(const char* code, Key& out) {
  char normalized[kMaxCodeLen + 1];
  const size_t n = normalize_code(code, normalized, sizeof(normalized));
  if (n == 0) return false;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(normalized);
  out.k0 = siphash24(kdf_key(1), bytes, n);
  out.k1 = siphash24(kdf_key(2), bytes, n);
  return true;
}

// Formats 80 random bits as a grouped Crockford base32 code (16 symbols).
inline void format_pairing_code(const uint8_t random[10], char out[kPairingCodeTextLen + 1]) {
  size_t o = 0;
  for (size_t symbol = 0; symbol < 16; symbol++) {
    if (symbol > 0 && symbol % 4 == 0) out[o++] = '-';
    const size_t bit = symbol * 5;
    const uint16_t window =
        static_cast<uint16_t>((random[bit / 8] << 8) | (bit / 8 + 1 < 10 ? random[bit / 8 + 1] : 0));
    out[o++] = kCodeAlphabet[(window >> (11 - bit % 8)) & 0x1f];
  }
  out[o] = '\0';
}

// --- Controller ids --------------------------------------------------------

inline void format_id(const PeerId& id, char out[2 * kIdLen + 1]) {
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < kIdLen; i++) {
    out[2 * i] = kHex[id.bytes[i] >> 4];
    out[2 * i + 1] = kHex[id.bytes[i] & 0x0f];
  }
  out[2 * kIdLen] = '\0';
}

inline int hex_value(char ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  return -1;
}

// Accepts 12 hex digits, optionally separated by ':' or '-'. An all-zero id is invalid.
inline bool parse_id(const char* text, PeerId& out) {
  if (text == nullptr) return false;
  PeerId id;
  size_t digits = 0;
  for (const char* p = text; *p != '\0'; p++) {
    if (*p == ':' || *p == '-') continue;
    const int v = hex_value(*p);
    if (v < 0 || digits >= 2 * kIdLen) return false;
    id.bytes[digits / 2] = static_cast<uint8_t>((id.bytes[digits / 2] << 4) | v);
    digits++;
  }
  if (digits != 2 * kIdLen || id_is_zero(id)) return false;
  out = id;
  return true;
}

// --- Frames ----------------------------------------------------------------

struct Header {
  FrameType type = FrameType::STATUS;
  PeerId sender;
  uint32_t nonce = 0;
  uint32_t seq = 0;
  uint32_t challenge = 0;
  uint32_t echo = 0;
};

struct Status {
  Mode active_mode = Mode::OFF;
  bool flow_ok = false;
  bool fault = false;
  float water_out_c = NAN;
  WaterTank tank = WaterTank::UNKNOWN;
  bool running = false;           // compressor on: the unit moves heat into or out of the loop
  bool update_available = false;  // the controller found newer firmware (display only)
  char name[kMaxNameLen + 1] = {};
  char fw[kMaxFwLen + 1] = {};
};

struct Command {
  PeerId target;
  Mode mode = Mode::OFF;
  bool enable = false;
  float setpoint_c = NAN;
  FanMode fan = FanMode::DEFAULT;             // DEFAULT: the controller keeps its own fan setting
  bool flow_test = false;                     // only without enable: run the water-side flow test
  Purge purge = Purge::NONE;                  // only without enable and flow test
  uint8_t startup_sound = kStartupSoundKeep;  // appended only when not kStartupSoundKeep (or with on_off)
  OnOff on_off = OnOff::UNKNOWN;              // appended when known (or with presses_handled)
  int16_t presses_handled = -1;               // 0-255: appended when known
};

struct Configuration {
  PeerId target;
  uint32_t revision = 0;
  uint8_t usage = 0;      // 0 keep, 1 off, 2 on
  uint8_t id_action = 0;  // 0 keep, 1 clear, 2 set
  uint8_t id[16] = {};
};

// Display values the controller reports while OpenQuatt commands it. NAN / -1 = unknown.
struct Telemetry {
  float water_in_c = NAN;
  float room_c = NAN;
  float air_coil_c = NAN;
  float discharge_c = NAN;
  float suction_c = NAN;
  float suction_bar = NAN;
  int32_t fan_rpm = -1;
  int32_t fan_target_rpm = -1;
  int32_t pump_rpm = -1;
  int32_t humidity_pct = -1;
  int32_t eev_pct = -1;                          // expansion valve opening (appended field)
  FlowTest flow_test = FlowTest::UNSUPPORTED;    // appended field
  int32_t flow_test_s = -1;                      // seconds the flow test has run (appended field)
  PurgeState purge = PurgeState::UNSUPPORTED;    // appended field
  Attention attention = Attention::UNSUPPORTED;  // appended field
  int32_t attention_min = -1;                    // minutes the attention has lasted (appended field)
  int32_t release_min = -1;                      // minutes until the controller releases the unit (appended field)
  uint8_t features = 0;                          // kFeature* bits (appended field)
  uint8_t button_presses = 0;                    // on/off button presses, wrapping (appended field)
  uint32_t configuration_ack = 0;
  uint8_t usage_state = 0;
  FanMode fan_mode = FanMode::DEFAULT;  // the active preset; DEFAULT = unknown
  bool flags_valid = false;             // the three relay flags below are known
  bool compressor = false;
  bool four_way = false;  // reversed: heating
  bool solenoid = false;
};

enum class Parse : uint8_t { OK = 0, FOREIGN, MALFORMED };

inline int16_t encode_deci(float celsius) {
  if (!std::isfinite(celsius)) return 0;
  float deci = celsius * 10.0f;
  if (deci > 32000.0f) deci = 32000.0f;
  if (deci < -32000.0f) deci = -32000.0f;
  return static_cast<int16_t>(lroundf(deci));
}

inline float decode_deci(uint16_t raw) { return static_cast<float>(static_cast<int16_t>(raw)) / 10.0f; }

// Telemetry values carry an explicit "unknown" instead of a validity flag per field.
inline uint16_t encode_deci_or_unknown(float value) {
  if (!std::isfinite(value)) return static_cast<uint16_t>(kUnknownDeci);
  const int16_t deci = encode_deci(value);
  return static_cast<uint16_t>(deci == kUnknownDeci ? kUnknownDeci + 1 : deci);
}

inline float decode_deci_or_unknown(uint16_t raw) {
  return static_cast<int16_t>(raw) == kUnknownDeci ? NAN : decode_deci(raw);
}

inline uint16_t encode_rpm(int32_t rpm) {
  if (rpm < 0) return 0xffff;
  return static_cast<uint16_t>(rpm > 0xfffe ? 0xfffe : rpm);
}

inline int32_t decode_rpm(uint16_t raw) { return raw == 0xffff ? -1 : static_cast<int32_t>(raw); }

inline size_t bounded_strlen(const char* s, size_t max) {
  size_t n = 0;
  while (s != nullptr && n < max && s[n] != '\0') n++;
  return n;
}

inline char printable(uint8_t ch) { return (ch >= 0x20 && ch <= 0x7e) ? static_cast<char>(ch) : '?'; }

inline void copy_printable(char* dst, const uint8_t* src, size_t n) {
  for (size_t i = 0; i < n; i++) dst[i] = printable(src[i]);
  dst[n] = '\0';
}

inline void copy_text(char* dst, size_t cap, const char* src) {
  const size_t n = bounded_strlen(src, cap - 1);
  copy_printable(dst, reinterpret_cast<const uint8_t*>(src), n);
}

inline void write_header(const Header& h, FrameType type, uint8_t* out) {
  out[0] = 'O';
  out[1] = 'Q';
  out[2] = 'C';
  out[3] = kVersion;
  out[4] = static_cast<uint8_t>(type);
  memcpy(out + 5, h.sender.bytes, kIdLen);
  put_u32(out + 11, h.nonce);
  put_u32(out + 15, h.seq);
  put_u32(out + 19, h.challenge);
  put_u32(out + 23, h.echo);
}

inline void append_tag(uint8_t* frame, size_t body_len, const Key& key) {
  const uint64_t tag = siphash24(key, frame, body_len);
  for (size_t i = 0; i < kTagLen; i++) frame[body_len + i] = static_cast<uint8_t>(tag >> (8 * i));
}

inline bool verify_tag(const uint8_t* frame, size_t len, const Key& key) {
  if (frame == nullptr || len < kHeaderLen + kTagLen) return false;
  const uint64_t tag = siphash24(key, frame, len - kTagLen);
  uint8_t diff = 0;
  for (size_t i = 0; i < kTagLen; i++) diff |= static_cast<uint8_t>(frame[len - kTagLen + i] ^ (tag >> (8 * i)));
  return diff == 0;
}

inline size_t encode_status(const Header& h, const Status& s, const Key& key, uint8_t* out, size_t cap) {
  const size_t name_len = bounded_strlen(s.name, kMaxNameLen);
  const size_t fw_len = bounded_strlen(s.fw, kMaxFwLen);
  const size_t body = kHeaderLen + 6 + name_len + fw_len;
  if (out == nullptr || cap < body + kTagLen || static_cast<uint8_t>(s.active_mode) > 2) return 0;
  write_header(h, FrameType::STATUS, out);
  size_t p = kHeaderLen;
  const bool water_valid = std::isfinite(s.water_out_c);
  out[p++] = static_cast<uint8_t>(s.active_mode);
  const uint8_t tank = static_cast<uint8_t>(s.tank) <= 4 ? static_cast<uint8_t>(s.tank) : 0;
  out[p++] = static_cast<uint8_t>((s.flow_ok ? 0x01 : 0) | (s.fault ? 0x02 : 0) | (water_valid ? 0x04 : 0) |
                                  (tank << 3) | (s.running ? 0x40 : 0) | (s.update_available ? 0x80 : 0));
  put_u16(out + p, static_cast<uint16_t>(encode_deci(s.water_out_c)));
  p += 2;
  out[p++] = static_cast<uint8_t>(name_len);
  for (size_t i = 0; i < name_len; i++) out[p++] = static_cast<uint8_t>(printable(static_cast<uint8_t>(s.name[i])));
  out[p++] = static_cast<uint8_t>(fw_len);
  for (size_t i = 0; i < fw_len; i++) out[p++] = static_cast<uint8_t>(printable(static_cast<uint8_t>(s.fw[i])));
  append_tag(out, p, key);
  return p + kTagLen;
}

// A command enables the controller only for a real mode with a finite setpoint.
inline size_t encode_command(const Header& h, const Command& c, const Key& key, uint8_t* out, size_t cap) {
  const bool handled = c.presses_handled >= 0 && c.presses_handled <= 255;
  const bool on_off = c.on_off == OnOff::OFF || c.on_off == OnOff::ON || handled;  // the presses follow on/off
  const bool sound = c.startup_sound != kStartupSoundKeep || on_off;               // on/off follows the sound
  const size_t len = kCommandFrameLen + (sound ? 1 : 0) + (on_off ? 1 : 0) + (handled ? 1 : 0);
  if (out == nullptr || cap < len || static_cast<uint8_t>(c.mode) > 2) return 0;
  const bool enable = c.enable && c.mode != Mode::OFF && std::isfinite(c.setpoint_c);
  write_header(h, FrameType::COMMAND, out);
  size_t p = kHeaderLen;
  memcpy(out + p, c.target.bytes, kIdLen);
  p += kIdLen;
  out[p++] = static_cast<uint8_t>(enable ? c.mode : Mode::OFF);
  const uint8_t fan = static_cast<uint8_t>(c.fan) <= 3 ? static_cast<uint8_t>(c.fan) : 0;
  uint8_t service = 0;
  if (c.flow_test) {
    service = 0x08;
  } else if (c.purge == Purge::VALVE_CLOSED) {
    service = 0x10;
  } else if (c.purge == Purge::VALVE_OPEN) {
    service = 0x30;
  }
  out[p++] = static_cast<uint8_t>(enable ? (0x01 | (fan << 1)) : service);
  put_u16(out + p, static_cast<uint16_t>(enable ? encode_deci(c.setpoint_c) : 0));
  p += 2;
  // Appended fields: only for a controller that reported it can take them.
  if (sound) out[p++] = c.startup_sound;
  if (on_off) out[p++] = static_cast<uint8_t>(c.on_off) <= 2 ? static_cast<uint8_t>(c.on_off) : 0;
  if (handled) out[p++] = static_cast<uint8_t>(c.presses_handled);
  append_tag(out, p, key);
  return p + kTagLen;
}

inline size_t encode_telemetry(const Header& h, const Telemetry& t, const Key& key, uint8_t* out, size_t cap) {
  const bool configuration = t.configuration_ack != 0 || t.usage_state != 0;
  if (out == nullptr || cap < kMinTelemetryFrameLen + 11 + (configuration ? 5 : 0)) return 0;
  write_header(h, FrameType::TELEMETRY, out);
  size_t p = kHeaderLen;
  const float temps[] = {t.water_in_c, t.room_c, t.air_coil_c, t.discharge_c, t.suction_c, t.suction_bar};
  for (float value : temps) {
    put_u16(out + p, encode_deci_or_unknown(value));
    p += 2;
  }
  const int32_t rpms[] = {t.fan_rpm, t.fan_target_rpm, t.pump_rpm};
  for (int32_t value : rpms) {
    put_u16(out + p, encode_rpm(value));
    p += 2;
  }
  out[p++] = t.humidity_pct < 0 ? 0xff : static_cast<uint8_t>(t.humidity_pct > 100 ? 100 : t.humidity_pct);
  out[p++] = static_cast<uint8_t>(t.fan_mode) <= 3 ? static_cast<uint8_t>(t.fan_mode) : 0;
  out[p++] =
      t.flags_valid
          ? static_cast<uint8_t>((t.compressor ? 0x01 : 0) | (t.four_way ? 0x02 : 0) | (t.solenoid ? 0x04 : 0) | 0x08)
          : 0;
  // Appended fields (older receivers skip them).
  out[p++] = t.eev_pct < 0 ? 0xff : static_cast<uint8_t>(t.eev_pct > 100 ? 100 : t.eev_pct);
  out[p++] = static_cast<uint8_t>(t.flow_test);
  out[p++] = t.flow_test_s < 0 ? 0 : static_cast<uint8_t>(t.flow_test_s > 255 ? 255 : t.flow_test_s);
  out[p++] = static_cast<uint8_t>(t.purge);
  out[p++] = static_cast<uint8_t>(t.attention);
  // Minutes use the rpm fields' coding: 0xffff = unknown.
  put_u16(out + p, encode_rpm(t.attention_min));
  p += 2;
  put_u16(out + p, encode_rpm(t.release_min));
  p += 2;
  out[p++] = t.features;
  out[p++] = t.button_presses;
  if (configuration) {
    put_u32(out + p, t.configuration_ack);
    p += 4;
    out[p++] = t.usage_state <= 4 ? t.usage_state : 0;
  }
  append_tag(out, p, key);
  return p + kTagLen;
}

inline size_t encode_configuration(const Header& h, const Configuration& c, const Key& key, uint8_t* out, size_t cap) {
  if (out == nullptr || cap < kConfigurationFrameLen || c.revision == 0 || c.usage > 2 || c.id_action > 2) return 0;
  write_header(h, FrameType::CONFIGURATION, out);
  size_t p = kHeaderLen;
  memcpy(out + p, c.target.bytes, kIdLen);
  p += kIdLen;
  put_u32(out + p, c.revision);
  p += 4;
  out[p++] = static_cast<uint8_t>(c.usage | (c.id_action << 2));
  memcpy(out + p, c.id, sizeof(c.id));
  p += sizeof(c.id);
  append_tag(out, p, key);
  return p + kTagLen;
}

// Foreign traffic (other protocols, other versions) is FOREIGN and ignored quietly;
// MALFORMED marks a chill-link frame that is structurally broken.
inline Parse parse_header(const uint8_t* buf, size_t len, Header& out) {
  if (buf == nullptr || len < 5 || buf[0] != 'O' || buf[1] != 'Q' || buf[2] != 'C' || buf[3] != kVersion) {
    return Parse::FOREIGN;
  }
  if (buf[4] != static_cast<uint8_t>(FrameType::STATUS) && buf[4] != static_cast<uint8_t>(FrameType::COMMAND) &&
      buf[4] != static_cast<uint8_t>(FrameType::TELEMETRY) &&
      buf[4] != static_cast<uint8_t>(FrameType::CONFIGURATION)) {
    return Parse::FOREIGN;
  }
  if (len < kHeaderLen + kTagLen || len > kMaxFrameLen) return Parse::MALFORMED;
  out.type = static_cast<FrameType>(buf[4]);
  memcpy(out.sender.bytes, buf + 5, kIdLen);
  out.nonce = get_u32(buf + 11);
  out.seq = get_u32(buf + 15);
  out.challenge = get_u32(buf + 19);
  out.echo = get_u32(buf + 23);
  return Parse::OK;
}

inline Parse parse_configuration(const uint8_t* buf, size_t len, Configuration& out) {
  if (buf == nullptr || len != kConfigurationFrameLen) return Parse::MALFORMED;
  size_t p = kHeaderLen;
  memcpy(out.target.bytes, buf + p, kIdLen);
  p += kIdLen;
  out.revision = get_u32(buf + p);
  p += 4;
  const uint8_t flags = buf[p++];
  out.usage = flags & 0x03;
  out.id_action = (flags >> 2) & 0x03;
  if (out.revision == 0 || (flags & 0xf0) != 0 || out.usage > 2 || out.id_action > 2) return Parse::MALFORMED;
  memcpy(out.id, buf + p, sizeof(out.id));
  return Parse::OK;
}

inline Parse parse_status(const uint8_t* buf, size_t len, Status& out) {
  if (buf == nullptr || len < kMinStatusFrameLen || len > kMaxFrameLen) return Parse::MALFORMED;
  size_t p = kHeaderLen;
  const uint8_t mode = buf[p++];
  const uint8_t flags = buf[p++];
  const uint16_t water = get_u16(buf + p);
  p += 2;
  if (mode > 2) return Parse::MALFORMED;
  const size_t name_len = buf[p++];
  if (name_len > kMaxNameLen || p + name_len + 1 + kTagLen > len) return Parse::MALFORMED;
  const size_t name_at = p;
  p += name_len;
  const size_t fw_len = buf[p++];
  if (fw_len > kMaxFwLen || p + fw_len + kTagLen != len) return Parse::MALFORMED;
  out.active_mode = static_cast<Mode>(mode);
  out.flow_ok = (flags & 0x01) != 0;
  out.fault = (flags & 0x02) != 0;
  out.water_out_c = (flags & 0x04) != 0 ? decode_deci(water) : NAN;
  const uint8_t tank = static_cast<uint8_t>((flags >> 3) & 0x07);
  out.tank = tank <= 4 ? static_cast<WaterTank>(tank) : WaterTank::UNKNOWN;
  out.running = (flags & 0x40) != 0;
  out.update_available = (flags & 0x80) != 0;
  copy_printable(out.name, buf + name_at, name_len);
  copy_printable(out.fw, buf + p, fw_len);
  return Parse::OK;
}

// Accepts trailing bytes before the tag: fields appended by a newer OpenQuatt.
inline Parse parse_command(const uint8_t* buf, size_t len, Command& out) {
  if (buf == nullptr || len < kCommandFrameLen || len > kMaxFrameLen) return Parse::MALFORMED;
  size_t p = kHeaderLen;
  memcpy(out.target.bytes, buf + p, kIdLen);
  p += kIdLen;
  const uint8_t mode = buf[p++];
  const uint8_t flags = buf[p++];
  if (mode > 2) return Parse::MALFORMED;
  out.enable = (flags & 0x01) != 0 && mode != 0;
  out.mode = out.enable ? static_cast<Mode>(mode) : Mode::OFF;
  out.setpoint_c = out.enable ? decode_deci(get_u16(buf + p)) : NAN;
  out.fan = out.enable ? static_cast<FanMode>((flags >> 1) & 0x03) : FanMode::DEFAULT;
  out.flow_test = !out.enable && (flags & 0x08) != 0;
  out.purge = out.enable || out.flow_test || (flags & 0x10) == 0 ? Purge::NONE
              : (flags & 0x20) != 0                              ? Purge::VALVE_OPEN
                                                                 : Purge::VALVE_CLOSED;
  p += 2;
  // Appended fields: present only from an OpenQuatt that knows them.
  out.startup_sound = p < len - kTagLen ? buf[p] : kStartupSoundKeep;
  p++;
  const uint8_t on_off = p < len - kTagLen ? buf[p] : 0;
  out.on_off = on_off == 1 ? OnOff::OFF : on_off == 2 ? OnOff::ON : OnOff::UNKNOWN;
  p++;
  out.presses_handled = p < len - kTagLen ? buf[p] : -1;
  return Parse::OK;
}

// Accepts trailing bytes before the tag: fields appended by a newer controller.
inline Parse parse_telemetry(const uint8_t* buf, size_t len, Telemetry& out) {
  if (buf == nullptr || len < kMinTelemetryFrameLen || len > kMaxFrameLen) return Parse::MALFORMED;
  size_t p = kHeaderLen;
  float* temps[] = {&out.water_in_c, &out.room_c, &out.air_coil_c, &out.discharge_c, &out.suction_c, &out.suction_bar};
  for (float* value : temps) {
    *value = decode_deci_or_unknown(get_u16(buf + p));
    p += 2;
  }
  int32_t* rpms[] = {&out.fan_rpm, &out.fan_target_rpm, &out.pump_rpm};
  for (int32_t* value : rpms) {
    *value = decode_rpm(get_u16(buf + p));
    p += 2;
  }
  const uint8_t humidity = buf[p++];
  out.humidity_pct = humidity <= 100 ? humidity : -1;
  const uint8_t fan = buf[p++];
  out.fan_mode = fan <= 3 ? static_cast<FanMode>(fan) : FanMode::DEFAULT;
  const uint8_t flags = buf[p++];
  out.flags_valid = (flags & 0x08) != 0;
  out.compressor = out.flags_valid && (flags & 0x01) != 0;
  out.four_way = out.flags_valid && (flags & 0x02) != 0;
  out.solenoid = out.flags_valid && (flags & 0x04) != 0;
  // Appended fields: present only from controllers that know them.
  const size_t body_end = len - kTagLen;
  if (p < body_end) {
    const uint8_t eev = buf[p++];
    out.eev_pct = eev <= 100 ? eev : -1;
  }
  if (p < body_end) {
    const uint8_t state = buf[p++];
    out.flow_test =
        state <= static_cast<uint8_t>(FlowTest::ABORTED) ? static_cast<FlowTest>(state) : FlowTest::UNSUPPORTED;
  }
  if (p < body_end) {
    const uint8_t seconds = buf[p++];
    out.flow_test_s = out.flow_test != FlowTest::UNSUPPORTED ? seconds : -1;
  }
  if (p < body_end) {
    const uint8_t purge = buf[p++];
    out.purge = purge <= static_cast<uint8_t>(PurgeState::VALVE_OPEN) ? static_cast<PurgeState>(purge)
                                                                      : PurgeState::UNSUPPORTED;
  }
  if (p < body_end) {
    const uint8_t attention = buf[p++];
    out.attention = static_cast<Attention>(attention);
  }
  if (body_end - p >= 2) {
    out.attention_min = out.attention != Attention::UNSUPPORTED ? decode_rpm(get_u16(buf + p)) : -1;
    p += 2;
  }
  if (body_end - p >= 2) {
    out.release_min = out.attention != Attention::UNSUPPORTED ? decode_rpm(get_u16(buf + p)) : -1;
    p += 2;
  }
  if (p < body_end) out.features = buf[p++];
  if (p < body_end) out.button_presses = buf[p++];
  if (body_end - p >= 4) {
    out.configuration_ack = get_u32(buf + p);
    p += 4;
  }
  if (p < body_end) out.usage_state = buf[p] <= 4 ? buf[p] : 0;
  return Parse::OK;
}

// --- Session: binding and replay protection --------------------------------

struct Session {
  uint32_t nonce = 0;      // the bound peer session whose payloads are applied (0 = none)
  uint32_t last_seq = 0;   // highest sequence number applied within that session
  uint32_t pending = 0;    // peer session seen but not yet bound
  uint32_t challenge = 0;  // this side's challenge for `pending`, sent in every outgoing frame
  uint32_t echo = 0;       // the peer's latest challenge, echoed in every outgoing frame
};

enum class Accept : uint8_t { REJECTED = 0, LEARNED, ACCEPTED };

// Call only for frames whose tag verified. `fresh_challenge` is a new random value,
// used only when the frame starts an unbound peer session. LEARNED means authentic
// but not (yet) bound: the peer's challenge is echoed back, the payload ignored.
inline Accept session_accept(Session& s, const Header& h, uint32_t fresh_challenge) {
  if (h.nonce == 0) return Accept::REJECTED;
  if (s.nonce != 0 && h.nonce == s.nonce) {
    if (h.seq <= s.last_seq) return Accept::REJECTED;  // replay or reordering within the session
    s.last_seq = h.seq;
    s.echo = h.challenge;
    return Accept::ACCEPTED;
  }
  if (h.nonce == s.pending && s.challenge != 0 && h.echo == s.challenge) {
    s.nonce = h.nonce;
    s.last_seq = h.seq;
    s.pending = 0;
    s.echo = h.challenge;
    return Accept::ACCEPTED;
  }
  if (h.nonce != s.pending) {
    s.pending = h.nonce;
    s.challenge = fresh_challenge != 0 ? fresh_challenge : 1;
  }
  s.echo = h.challenge;
  return Accept::LEARNED;
}

// --- Timestamps --------------------------------------------------------------

struct Seen {
  bool valid = false;
  uint32_t ms = 0;
};

inline Seen seen_at(uint32_t now_ms) { return Seen{true, now_ms}; }

inline bool seen_within(const Seen& s, uint32_t now_ms, uint32_t window_ms) {
  return s.valid && static_cast<uint32_t>(now_ms - s.ms) <= window_ms;
}

// Forget a timestamp once it is stale, so millis() wrapping (~49.7 days) can never
// make it look fresh again. Call at least once per wrap period.
inline void seen_expire(Seen& s, uint32_t now_ms, uint32_t window_ms) {
  if (!seen_within(s, now_ms, window_ms)) s = Seen{};
}

enum class RxResult : uint8_t { IGNORED = 0, MALFORMED, DISCOVERED, AUTH_FAILED, REJECTED, LEARNED, ACCEPTED };

// --- OpenQuatt (master) side -------------------------------------------------

// DISABLED is never derived here: the transport reports it while Chill support is
// switched off and its socket is closed.
enum class LinkState : uint8_t { UNPAIRED = 0, WAITING, AUTH_FAILED, CONNECTING, CONNECTED, DISABLED };

inline const char* link_state_name(LinkState state) {
  switch (state) {
    case LinkState::WAITING:
      return "waiting";
    case LinkState::AUTH_FAILED:
      return "auth_failed";
    case LinkState::CONNECTING:
      return "connecting";
    case LinkState::CONNECTED:
      return "connected";
    case LinkState::DISABLED:
      return "disabled";
    case LinkState::UNPAIRED:
    default:
      return "unpaired";
  }
}

struct MasterSlot {
  bool paired = false;
  PeerId peer;
  Key key;
  Session session;
  uint32_t ip = 0;  // IPv4 (network order) of the controller's last authentic frame
  Seen frame;       // any frame from the paired id
  Seen authentic;   // tag verified
  Seen accepted;    // bound and applied
  Status status;
  Seen telemetry_seen;  // last telemetry applied (bound session only)
  Telemetry telemetry;
  uint32_t telemetry_nonce = 0;  // the controller session `telemetry` came from
};

struct DiscoveredPeer {
  bool used = false;
  PeerId id;
  char name[kMaxNameLen + 1] = {};
  char fw[kMaxFwLen + 1] = {};
  bool update_available = false;
  uint32_t ip = 0;
  uint32_t last_seen_ms = 0;
};

struct Master {
  PeerId self;
  uint32_t nonce = 0;
  uint32_t tx_seq = 0;
  uint8_t slot_count = 0;
  MasterSlot slots[kMaxSlots];
  DiscoveredPeer discovered[kMaxDiscovered];
};

inline void master_init(Master& m, const PeerId& self, uint32_t nonce, uint8_t slot_count) {
  m = Master{};
  m.self = self;
  m.nonce = nonce;
  m.slot_count = slot_count > kMaxSlots ? static_cast<uint8_t>(kMaxSlots) : slot_count;
}

// (Re)pairing always starts a clean session; unpairing forgets everything.
inline void master_pair(Master& m, size_t slot, const PeerId& peer, const Key& key) {
  if (slot >= m.slot_count) return;
  m.slots[slot] = MasterSlot{};
  m.slots[slot].paired = true;
  m.slots[slot].peer = peer;
  m.slots[slot].key = key;
}

inline void master_unpair(Master& m, size_t slot) {
  if (slot < m.slot_count) m.slots[slot] = MasterSlot{};
}

inline int master_slot_of(const Master& m, const PeerId& id) {
  for (size_t i = 0; i < m.slot_count; i++) {
    if (m.slots[i].paired && m.slots[i].peer == id) return static_cast<int>(i);
  }
  return -1;
}

inline void discovery_observe(Master& m, const PeerId& id, const Status& s, uint32_t ip, uint32_t now_ms) {
  DiscoveredPeer* target = nullptr;
  for (DiscoveredPeer& entry : m.discovered) {
    if (entry.used && entry.id == id) target = &entry;
  }
  for (size_t i = 0; target == nullptr && i < kMaxDiscovered; i++) {
    if (!m.discovered[i].used) target = &m.discovered[i];
  }
  if (target == nullptr) {
    target = &m.discovered[0];
    for (DiscoveredPeer& entry : m.discovered) {
      if (static_cast<uint32_t>(now_ms - entry.last_seen_ms) > static_cast<uint32_t>(now_ms - target->last_seen_ms)) {
        target = &entry;
      }
    }
  }
  target->used = true;
  target->id = id;
  copy_text(target->name, sizeof(target->name), s.name);
  copy_text(target->fw, sizeof(target->fw), s.fw);
  target->update_available = s.update_available;
  target->ip = ip;
  target->last_seen_ms = now_ms;
}

inline void discovery_expire(Master& m, uint32_t now_ms) {
  for (DiscoveredPeer& entry : m.discovered) {
    if (entry.used && static_cast<uint32_t>(now_ms - entry.last_seen_ms) > kDiscoveryExpiryMs) entry = DiscoveredPeer{};
  }
}

// Telemetry is applied only from the session that status already bound: it never takes
// part in discovery, binding or the link state.
inline RxResult master_receive_telemetry(Master& m, const Header& h, const uint8_t* buf, size_t len, uint32_t now_ms) {
  const int index = master_slot_of(m, h.sender);
  if (index < 0) return RxResult::IGNORED;
  MasterSlot& slot = m.slots[index];
  if (!verify_tag(buf, len, slot.key)) return RxResult::AUTH_FAILED;
  Session& session = slot.session;
  if (session.nonce == 0 || h.nonce != session.nonce || h.seq <= session.last_seq) return RxResult::REJECTED;
  Telemetry t;
  if (parse_telemetry(buf, len, t) != Parse::OK) return RxResult::MALFORMED;
  session.last_seq = h.seq;
  session.echo = h.challenge;
  slot.telemetry = t;
  slot.telemetry_seen = seen_at(now_ms);
  slot.telemetry_nonce = h.nonce;
  return RxResult::ACCEPTED;
}

// `fresh_challenge` must be a new random value per call (used only for a new peer session).
inline RxResult master_receive(Master& m, const uint8_t* buf, size_t len, uint32_t src_ip, uint32_t now_ms,
                               uint32_t fresh_challenge) {
  Header h;
  const Parse header = parse_header(buf, len, h);
  if (header == Parse::FOREIGN) return RxResult::IGNORED;
  if (header != Parse::OK) return RxResult::MALFORMED;
  if (h.sender == m.self) return RxResult::IGNORED;
  if (h.type == FrameType::TELEMETRY) return master_receive_telemetry(m, h, buf, len, now_ms);
  if (h.type != FrameType::STATUS) return RxResult::IGNORED;
  Status s;
  if (parse_status(buf, len, s) != Parse::OK) return RxResult::MALFORMED;
  // Discovery is unauthenticated by design: it only lists who is out there.
  discovery_observe(m, h.sender, s, src_ip, now_ms);
  const int index = master_slot_of(m, h.sender);
  if (index < 0) return RxResult::DISCOVERED;
  MasterSlot& slot = m.slots[index];
  slot.frame = seen_at(now_ms);
  if (!verify_tag(buf, len, slot.key)) return RxResult::AUTH_FAILED;
  const Accept accept = session_accept(slot.session, h, fresh_challenge);
  if (accept == Accept::REJECTED) return RxResult::REJECTED;
  slot.authentic = seen_at(now_ms);
  if (accept == Accept::LEARNED) {
    // An unbound frame may be a replay from anywhere: it only supplies the address
    // while no bound session is live (first contact, or the controller restarted).
    if (!seen_within(slot.accepted, now_ms, kLinkStaleMs)) slot.ip = src_ip;
    return RxResult::LEARNED;
  }
  slot.ip = src_ip;
  slot.status = s;
  slot.accepted = seen_at(now_ms);
  return RxResult::ACCEPTED;
}

// Housekeeping: forget stale timestamps and discovery entries. Call periodically.
inline void master_expire(Master& m, uint32_t now_ms) {
  for (size_t i = 0; i < m.slot_count; i++) {
    seen_expire(m.slots[i].frame, now_ms, kLinkStaleMs);
    seen_expire(m.slots[i].authentic, now_ms, kLinkStaleMs);
    seen_expire(m.slots[i].accepted, now_ms, kLinkStaleMs);
    seen_expire(m.slots[i].telemetry_seen, now_ms, kLinkStaleMs);
    if (!m.slots[i].telemetry_seen.valid) m.slots[i].telemetry = Telemetry{};
  }
  discovery_expire(m, now_ms);
}

inline LinkState master_link_state(const Master& m, size_t slot, uint32_t now_ms) {
  if (slot >= m.slot_count || !m.slots[slot].paired) return LinkState::UNPAIRED;
  const MasterSlot& s = m.slots[slot];
  if (seen_within(s.accepted, now_ms, kLinkStaleMs)) return LinkState::CONNECTED;
  if (seen_within(s.authentic, now_ms, kLinkStaleMs)) return LinkState::CONNECTING;
  if (seen_within(s.frame, now_ms, kLinkStaleMs)) return LinkState::AUTH_FAILED;
  return LinkState::WAITING;
}

// Fresh telemetry from a connected slot, or nullptr.
inline const Telemetry* master_telemetry(const Master& m, size_t slot, uint32_t now_ms) {
  if (master_link_state(m, slot, now_ms) != LinkState::CONNECTED) return nullptr;
  const MasterSlot& s = m.slots[slot];
  return seen_within(s.telemetry_seen, now_ms, kLinkStaleMs) ? &s.telemetry : nullptr;
}

// A button report counts only while it is this fresh (two reports plus a margin), so a press from
// before a gap in the reports is never applied late.
constexpr uint32_t kButtonReportMaxAgeMs = 2 * kStatusIntervalMs + 1000;

// The on/off button of a connected controller (kFeatureButton): its press counter and the
// controller session that counter belongs to (it restarts at 0 with each session). False without
// a fresh report from a controller with a button.
inline bool master_button(const Master& m, size_t slot, uint32_t now_ms, uint8_t& presses, uint32_t& session) {
  const Telemetry* t = master_telemetry(m, slot, now_ms);
  if (t == nullptr || (t->features & kFeatureButton) == 0) return false;
  const MasterSlot& s = m.slots[slot];
  if (!seen_within(s.telemetry_seen, now_ms, kButtonReportMaxAgeMs)) return false;
  presses = t->button_presses;
  session = s.telemetry_nonce;
  return true;
}

// Builds the next command frame for a paired slot whose address is known; 0 otherwise.
inline size_t master_build_command(Master& m, size_t slot, Mode mode, float setpoint_c, uint8_t* out, size_t cap,
                                   FanMode fan = FanMode::DEFAULT, bool flow_test = false, Purge purge = Purge::NONE,
                                   uint8_t startup_sound = kStartupSoundKeep, OnOff on_off = OnOff::UNKNOWN,
                                   int16_t presses_handled = -1) {
  if (slot >= m.slot_count || !m.slots[slot].paired || m.slots[slot].ip == 0) return 0;
  MasterSlot& s = m.slots[slot];
  Header h;
  h.sender = m.self;
  h.nonce = m.nonce;
  h.seq = ++m.tx_seq;
  h.challenge = s.session.challenge;
  h.echo = s.session.echo;
  Command c;
  c.target = s.peer;
  c.mode = mode;
  c.enable = mode != Mode::OFF;
  c.setpoint_c = setpoint_c;
  c.fan = fan;
  c.flow_test = mode == Mode::OFF && flow_test;
  c.purge = mode == Mode::OFF && !c.flow_test ? purge : Purge::NONE;
  c.startup_sound = startup_sound;
  c.on_off = on_off;
  c.presses_handled = presses_handled;
  return encode_command(h, c, s.key, out, cap);
}

inline size_t master_build_configuration(Master& m, size_t slot, Configuration c, uint8_t* out, size_t cap) {
  if (slot >= m.slot_count || !m.slots[slot].paired || m.slots[slot].ip == 0) return 0;
  MasterSlot& s = m.slots[slot];
  Header h;
  h.sender = m.self;
  h.nonce = m.nonce;
  h.seq = ++m.tx_seq;
  h.challenge = s.session.challenge;
  h.echo = s.session.echo;
  c.target = s.peer;
  return encode_configuration(h, c, s.key, out, cap);
}

// Flow test request per slot. The controller aborts a run as soon as the request drops, and
// starts the next run only after it saw the request off; it keeps the last outcome until then.
// It looks at the latest command it accepted once per command interval, on its own clock. So
// once a request is on the air it stays on in every command, and a new request (also a retry
// right after a result) waits for this many commands without it: even with one of them lost,
// the request is off for longer than one of the controller's intervals.
constexpr uint8_t kFlowTestRearmCommands = 3;

struct FlowTestGate {
  bool on_air = false;   // the last command that went out carried the request
  uint8_t off_sent = 0;  // commands that went out without it since (saturates)
};

// Whether the next command carries the request, given that the operator wants a flow test.
inline bool flow_test_gate_request(const FlowTestGate& g, bool wanted) {
  return wanted && (g.on_air || g.off_sent >= kFlowTestRearmCommands);
}

// Records a command that actually went out.
inline void flow_test_gate_sent(FlowTestGate& g, bool flow_test) {
  g.on_air = flow_test;
  if (flow_test)
    g.off_sent = 0;
  else if (g.off_sent < kFlowTestRearmCommands)
    g.off_sent++;
}

// The operator's request ended (switched off, result reported or timed out). The next request
// is a new run even when no command went out in between.
inline void flow_test_gate_end(FlowTestGate& g) { g.on_air = false; }

inline size_t json_append(char* out, size_t cap, size_t at, const char* text) {
  const size_t n = strlen(text);
  if (at + n >= cap) return 0;
  memcpy(out + at, text, n);
  out[at + n] = '\0';
  return at + n;
}

inline size_t json_append_string(char* out, size_t cap, size_t at, const char* text) {
  if (at + 1 >= cap) return 0;
  out[at++] = '"';
  for (const char* p = text; *p != '\0'; p++) {
    const bool escape = *p == '"' || *p == '\\';
    if (at + (escape ? 2 : 1) + 1 >= cap) return 0;
    if (escape) out[at++] = '\\';
    out[at++] = *p;
  }
  if (at + 1 >= cap) return 0;
  out[at++] = '"';
  out[at] = '\0';
  return at;
}

// Dotted-quad text of an IPv4 address held in network byte order.
inline void format_ipv4(uint32_t ip, char out[16]) {
  size_t o = 0;
  for (int octet = 0; octet < 4; octet++) {
    const uint8_t value = static_cast<uint8_t>(ip >> (8 * octet));
    if (octet > 0) out[o++] = '.';
    if (value >= 100) out[o++] = static_cast<char>('0' + value / 100);
    if (value >= 10) out[o++] = static_cast<char>('0' + (value / 10) % 10);
    out[o++] = static_cast<char>('0' + value % 10);
  }
  out[o] = '\0';
}

// One decimal, without printf (float formatting is not available everywhere).
inline size_t json_append_deci(char* out, size_t cap, size_t at, float value) {
  const int32_t deci = static_cast<int32_t>(lroundf(value * 10.0f));
  const uint32_t magnitude = static_cast<uint32_t>(deci < 0 ? -deci : deci);
  char text[16];
  size_t n = 0;
  char digits[12];
  size_t d = 0;
  uint32_t whole = magnitude / 10;
  do {
    digits[d++] = static_cast<char>('0' + whole % 10);
    whole /= 10;
  } while (whole > 0 && d < sizeof(digits));
  if (deci < 0) text[n++] = '-';
  while (d > 0) text[n++] = digits[--d];
  text[n++] = '.';
  text[n++] = static_cast<char>('0' + magnitude % 10);
  text[n] = '\0';
  return json_append(out, cap, at, text);
}

inline size_t json_append_uint(char* out, size_t cap, size_t at, uint32_t value) {
  char text[12];
  char digits[12];
  size_t d = 0;
  do {
    digits[d++] = static_cast<char>('0' + value % 10);
    value /= 10;
  } while (value > 0 && d < sizeof(digits));
  size_t n = 0;
  while (d > 0) text[n++] = digits[--d];
  text[n] = '\0';
  return json_append(out, cap, at, text);
}

// Renders telemetry for the web UI as a compact object with short keys; unknown values are
// left out: {"wi":19.0,"rt":10.8,"ac":31.4,"td":62.5,"ts":-3.2,"ps":2.7,"fr":812,"ft":820,
// "pr":4910,"rh":48,"ev":40,"fm":"normal","co":1,"4w":1,"sv":1,"xt":1,"xs":42,"pg":0,"at":5,"am":12,
// "aw":18}. xt is the flow test state (FlowTest) and xs its seconds, pg the purge state (PurgeState),
// at the attention (Attention) with am its minutes and aw the minutes until release; each left out
// when unsupported or unknown. Returns 0 if it does not fit.
inline size_t telemetry_json(const Telemetry& t, char* out, size_t cap) {
  if (out == nullptr || cap < 3) return 0;
  size_t at = json_append(out, cap, 0, "{");
  bool first = true;
  const auto key = [&](const char* name) {
    if (at == 0) return;
    at = json_append(out, cap, at, first ? "\"" : ",\"");
    if (at) at = json_append(out, cap, at, name);
    if (at) at = json_append(out, cap, at, "\":");
    first = false;
  };
  const struct {
    const char* name;
    float value;
  } decis[] = {{"wi", t.water_in_c},  {"rt", t.room_c},    {"ac", t.air_coil_c},
               {"td", t.discharge_c}, {"ts", t.suction_c}, {"ps", t.suction_bar}};
  for (const auto& field : decis) {
    if (!std::isfinite(field.value)) continue;
    key(field.name);
    if (at) at = json_append_deci(out, cap, at, field.value);
  }
  const struct {
    const char* name;
    int32_t value;
  } counts[] = {
      {"fr", t.fan_rpm}, {"ft", t.fan_target_rpm}, {"pr", t.pump_rpm}, {"rh", t.humidity_pct}, {"ev", t.eev_pct}};
  for (const auto& field : counts) {
    if (field.value < 0) continue;
    key(field.name);
    if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(field.value));
  }
  if (t.fan_mode != FanMode::DEFAULT) {
    key("fm");
    if (at) at = json_append_string(out, cap, at, fan_mode_name(t.fan_mode));
  }
  if (t.flags_valid) {
    key("co");
    if (at) at = json_append(out, cap, at, t.compressor ? "1" : "0");
    key("4w");
    if (at) at = json_append(out, cap, at, t.four_way ? "1" : "0");
    key("sv");
    if (at) at = json_append(out, cap, at, t.solenoid ? "1" : "0");
  }
  if (t.flow_test != FlowTest::UNSUPPORTED) {
    key("xt");
    if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(t.flow_test));
    key("xs");
    if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(t.flow_test_s < 0 ? 0 : t.flow_test_s));
  }
  if (t.purge != PurgeState::UNSUPPORTED) {
    key("pg");
    if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(t.purge));
  }
  if (t.attention != Attention::UNSUPPORTED) {
    key("at");
    if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(t.attention));
    if (t.attention_min >= 0) {
      key("am");
      if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(t.attention_min));
    }
    if (t.release_min >= 0) {
      key("aw");
      if (at) at = json_append_uint(out, cap, at, static_cast<uint32_t>(t.release_min));
    }
  }
  if (t.features != 0) {
    key("fe");
    if (at) at = json_append_uint(out, cap, at, t.features);
  }
  if (at) at = json_append(out, cap, at, "}");
  return at;
}

// Renders the discovered controllers, paired ones first and each group sorted by id, as
// [{"id":"a0b1c2d3e4f5","name":"…","fw":"…","slot":0,"ip":"192.168.1.20"},…]
// (slot 0 = not paired). "up":1 follows "fw" only when the controller reports a firmware
// update, so the list stays within the budget. The address comes from an unauthenticated beacon: it only
// helps the user find the controller's own page. Entries that would push the text
// past `cap` are left out; paired controllers come first so they always keep their entry.
inline size_t discovery_json(const Master& m, char* out, size_t cap) {
  if (out == nullptr || cap < 3) return 0;
  const DiscoveredPeer* order[kMaxDiscovered];
  bool paired[kMaxDiscovered];
  size_t count = 0;
  for (const DiscoveredPeer& entry : m.discovered) {
    if (!entry.used) continue;
    const bool entry_paired = master_slot_of(m, entry.id) >= 0;
    size_t at = count++;
    while (at > 0 && (paired[at - 1] < entry_paired || (paired[at - 1] == entry_paired &&
                                                        memcmp(order[at - 1]->id.bytes, entry.id.bytes, kIdLen) > 0))) {
      order[at] = order[at - 1];
      paired[at] = paired[at - 1];
      at--;
    }
    order[at] = &entry;
    paired[at] = entry_paired;
  }
  size_t len = 1;
  out[0] = '[';
  out[1] = '\0';
  bool first = true;
  for (size_t i = 0; i < count; i++) {
    char item[192];
    char id[2 * kIdLen + 1];
    char slot[8];
    char ip[16];
    format_id(order[i]->id, id);
    format_ipv4(order[i]->ip, ip);
    const int index = master_slot_of(m, order[i]->id);
    slot[0] = static_cast<char>('0' + (index < 0 ? 0 : index + 1));
    slot[1] = '\0';
    size_t n = json_append(item, sizeof(item), 0, first ? "{\"id\":\"" : ",{\"id\":\"");
    if (n) n = json_append(item, sizeof(item), n, id);
    if (n) n = json_append(item, sizeof(item), n, "\",\"name\":");
    if (n) n = json_append_string(item, sizeof(item), n, order[i]->name);
    if (n) n = json_append(item, sizeof(item), n, ",\"fw\":");
    if (n) n = json_append_string(item, sizeof(item), n, order[i]->fw);
    if (n && order[i]->update_available) n = json_append(item, sizeof(item), n, ",\"up\":1");
    if (n) n = json_append(item, sizeof(item), n, ",\"slot\":");
    if (n) n = json_append(item, sizeof(item), n, slot);
    if (n) n = json_append(item, sizeof(item), n, ",\"ip\":\"");
    if (n) n = json_append(item, sizeof(item), n, ip);
    if (n) n = json_append(item, sizeof(item), n, "\"}");
    if (n == 0 || len + n + 1 >= cap) continue;
    memcpy(out + len, item, n);
    len += n;
    out[len] = '\0';
    first = false;
  }
  out[len++] = ']';
  out[len] = '\0';
  return len;
}

// --- Controller side -----------------------------------------------------------
//
// Used by controller firmware (and the test mock) to answer OpenQuatt: it accepts
// only authentic, bound, fresh commands addressed to its own id and falls back to
// off when none arrive for kCommandTimeoutMs.

struct Controller {
  PeerId self;
  uint32_t nonce = 0;
  uint32_t tx_seq = 0;
  Key key;
  Session session;
  Seen command_seen;
  Command command;
  Configuration configuration;
  uint32_t configuration_session = 0;
};

inline void controller_init(Controller& c, const PeerId& self, uint32_t nonce, const Key& key) {
  c = Controller{};
  c.self = self;
  c.nonce = nonce;
  c.key = key;
}

// `fresh_challenge` must be a new random value per call (used only for a new peer session).
inline RxResult controller_receive(Controller& c, const uint8_t* buf, size_t len, uint32_t now_ms,
                                   uint32_t fresh_challenge) {
  Header h;
  const Parse header = parse_header(buf, len, h);
  if (header == Parse::FOREIGN) return RxResult::IGNORED;
  if (header != Parse::OK) return RxResult::MALFORMED;
  if (h.type == FrameType::CONFIGURATION) {
    Configuration config;
    if (parse_configuration(buf, len, config) != Parse::OK) return RxResult::MALFORMED;
    if (config.target != c.self) return RxResult::IGNORED;
    if (!verify_tag(buf, len, c.key)) return RxResult::AUTH_FAILED;
    const Accept accept = session_accept(c.session, h, fresh_challenge);
    if (accept == Accept::REJECTED) return RxResult::REJECTED;
    if (accept == Accept::LEARNED) return RxResult::LEARNED;
    c.configuration = config;
    c.configuration_session = h.nonce;
    return RxResult::ACCEPTED;
  }
  if (h.type != FrameType::COMMAND) return RxResult::IGNORED;
  Command cmd;
  if (parse_command(buf, len, cmd) != Parse::OK) return RxResult::MALFORMED;
  if (cmd.target != c.self) return RxResult::IGNORED;
  if (!verify_tag(buf, len, c.key)) return RxResult::AUTH_FAILED;
  const Accept accept = session_accept(c.session, h, fresh_challenge);
  if (accept == Accept::REJECTED) return RxResult::REJECTED;
  if (accept == Accept::LEARNED) return RxResult::LEARNED;
  c.command = cmd;
  c.command_seen = seen_at(now_ms);
  return RxResult::ACCEPTED;
}

// Housekeeping: forget a stale command for good. controller_build_status calls it.
inline void controller_expire(Controller& c, uint32_t now_ms) {
  seen_expire(c.command_seen, now_ms, kCommandTimeoutMs);
  if (!c.command_seen.valid) c.command = Command{};
}

inline bool controller_linked(const Controller& c, uint32_t now_ms) {
  return seen_within(c.command_seen, now_ms, kCommandTimeoutMs);
}

// The command to execute right now: the last accepted one, or off once it is stale.
inline Command controller_effective_command(const Controller& c, uint32_t now_ms) {
  Command off;
  off.target = c.self;
  if (!controller_linked(c, now_ms)) return off;
  if (!c.command.enable) {
    off.flow_test = c.command.flow_test;          // the flow test only runs while commands keep arriving
    off.purge = c.command.purge;                  // so does the purge
    off.startup_sound = c.command.startup_sound;  // a setting, also while the unit is off
    off.on_off = c.command.on_off;                // the user's switch, also while the unit is held off
    off.presses_handled = c.command.presses_handled;
    return off;
  }
  return c.command;
}

// Call every kStatusIntervalMs; `now_ms` also drives the stale-command housekeeping.
inline size_t controller_build_status(Controller& c, const Status& s, uint32_t now_ms, uint8_t* out, size_t cap) {
  controller_expire(c, now_ms);
  Header h;
  h.sender = c.self;
  h.nonce = c.nonce;
  h.seq = ++c.tx_seq;
  h.challenge = c.session.challenge;
  h.echo = c.session.echo;
  return encode_status(h, s, c.key, out, cap);
}

// Telemetry for OpenQuatt; send it only while controller_linked() (it shares the
// sequence numbers with status, so build both from the same Controller).
inline size_t controller_build_telemetry(Controller& c, const Telemetry& t, uint8_t* out, size_t cap) {
  Header h;
  h.sender = c.self;
  h.nonce = c.nonce;
  h.seq = ++c.tx_seq;
  h.challenge = c.session.challenge;
  h.echo = c.session.echo;
  return encode_telemetry(h, t, c.key, out, cap);
}

}  // namespace oq_chill_link
