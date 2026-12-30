#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "openquatt/includes/control/oq_chill_link_logic.h"

namespace {

using namespace oq_chill_link;

constexpr uint32_t kControllerIp = 0x0a00a8c0;  // 192.168.0.10, network order
constexpr uint32_t kAttackerIp = 0x6600a8c0;    // 192.168.0.102

PeerId make_id(uint8_t last) {
  PeerId id;
  const uint8_t bytes[kIdLen] = {0xa0, 0xb1, 0xc2, 0xd3, 0xe4, last};
  memcpy(id.bytes, bytes, kIdLen);
  return id;
}

Key code_key(const char* code) {
  Key key;
  assert(derive_key(code, key));
  return key;
}

std::string hex(const uint8_t* data, size_t len) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < len; i++) {
    out += kHex[data[i] >> 4];
    out += kHex[data[i] & 0x0f];
  }
  return out;
}

Status cooling_status(const char* name = "Chill zolder") {
  Status s;
  s.active_mode = Mode::COOL;
  s.flow_ok = true;
  s.fault = false;
  s.water_out_c = 12.3f;
  strncpy(s.name, name, kMaxNameLen);
  strncpy(s.fw, "0.4.1", kMaxFwLen);
  return s;
}

uint32_t g_random = 0x5000;

// Deterministic stand-in for the hardware RNG; every call yields a new value.
uint32_t fresh() { return ++g_random; }

struct Link {
  Master master;
  Controller controller;
  uint32_t now = 1000;
  uint32_t controller_ip = kControllerIp;
  uint8_t frame[kMaxFrameLen];

  Link(const char* master_code, const char* controller_code) {
    master_init(master, make_id(0x01), 0x11111111u, 2);
    controller_init(controller, make_id(0x42), 0x22222222u, code_key(controller_code));
    master_pair(master, 0, make_id(0x42), code_key(master_code));
  }

  RxResult controller_speaks(const Status& s = cooling_status()) {
    const size_t len = controller_build_status(controller, s, now, frame, sizeof(frame));
    assert(len > 0);
    return master_receive(master, frame, len, controller_ip, now, fresh());
  }

  RxResult master_speaks(Mode mode = Mode::COOL, float setpoint = 18.0f) {
    const size_t len = master_build_command(master, 0, mode, setpoint, frame, sizeof(frame));
    assert(len == kCommandFrameLen);
    return controller_receive(controller, frame, len, now, fresh());
  }

  // Two exchanges bind both directions: each side challenges the other's session.
  void handshake(Mode mode = Mode::COOL) {
    assert(controller_speaks() == RxResult::LEARNED);
    assert(master_speaks(mode) == RxResult::LEARNED);
    assert(controller_speaks() == RxResult::ACCEPTED);
    assert(master_speaks(mode) == RxResult::ACCEPTED);
  }

  void reboot_controller(uint32_t nonce) {
    const PeerId id = controller.self;
    const Key key = controller.key;
    controller_init(controller, id, nonce, key);
  }

  void reboot_master(uint32_t nonce) {
    const MasterSlot slot = master.slots[0];
    master_init(master, make_id(0x01), nonce, 2);
    master_pair(master, 0, slot.peer, slot.key);
  }
};

void test_siphash_reference_vectors() {
  uint8_t key_bytes[16];
  uint8_t message[15];
  for (uint8_t i = 0; i < 16; i++) key_bytes[i] = i;
  for (uint8_t i = 0; i < 15; i++) message[i] = i;
  const Key key = key_from_bytes(key_bytes);
  // Vectors from the SipHash reference implementation (vectors.h, SipHash-2-4).
  assert(siphash24(key, message, 0) == 0x726fdb47dd0e0e31ULL);
  assert(siphash24(key, message, 15) == 0xa129ca6149be45e5ULL);
}

void test_pairing_code_normalization_and_key() {
  char out[kMaxCodeLen + 1];
  assert(normalize_code("7kq2-m9xd 4tpa-w1hc", out, sizeof(out)) == 16);
  assert(strcmp(out, "7KQ2M9XD4TPAW1HC") == 0);
  // Crockford look-alikes map to the same symbols on both sides.
  assert(normalize_code("OIL0-ABCD", out, sizeof(out)) == 8);
  assert(strcmp(out, "0110ABCD") == 0);
  assert(normalize_code("short", out, sizeof(out)) == 0);
  assert(normalize_code("0123456789ABCDEF0123456789ABCDEF0", out, sizeof(out)) == 0);  // 33 > max

  Key a, b, c;
  assert(derive_key("7KQ2-M9XD-4TPA-W1HC", a));
  assert(derive_key("7kq2 m9xd 4tpa w1hc", b));
  assert(derive_key("7KQ2-M9XD-4TPA-W1HD", c));
  assert(a.k0 == b.k0 && a.k1 == b.k1);
  assert(a.k0 != c.k0 || a.k1 != c.k1);
  Key unchanged;
  assert(!derive_key("1234567", unchanged));
  assert(!derive_key(nullptr, unchanged));
  assert(unchanged.k0 == 0 && unchanged.k1 == 0);

  const uint8_t random[10] = {0x00, 0x44, 0x32, 0x14, 0xc7, 0x42, 0x54, 0xb6, 0x35, 0xcf};
  char code[kPairingCodeTextLen + 1];
  format_pairing_code(random, code);
  assert(strlen(code) == kPairingCodeTextLen);
  assert(strcmp(code, "0123-4567-89AB-CDEF") == 0);
  const uint8_t ones[10] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  format_pairing_code(ones, code);
  assert(strcmp(code, "ZZZZ-ZZZZ-ZZZZ-ZZZZ") == 0);
  assert(normalize_code(code, out, sizeof(out)) == 16);
}

void test_id_format_and_parse() {
  PeerId id;
  assert(parse_id("a0:b1:c2:d3:e4:42", id));
  assert(id == make_id(0x42));
  assert(parse_id("A0B1C2D3E442", id) && id == make_id(0x42));
  assert(parse_id("a0-b1-c2-d3-e4-42", id) && id == make_id(0x42));
  char text[2 * kIdLen + 1];
  format_id(make_id(0x42), text);
  assert(strcmp(text, "a0b1c2d3e442") == 0);
  PeerId untouched = make_id(0x07);
  assert(!parse_id("a0b1c2d3e4", untouched));
  assert(!parse_id("a0b1c2d3e4f5aa", untouched));
  assert(!parse_id("a0b1c2d3e4zz", untouched));
  assert(!parse_id("000000000000", untouched));
  assert(!parse_id("", untouched));
  assert(!parse_id(nullptr, untouched));
  assert(untouched == make_id(0x07));
}

void test_status_round_trip_and_tamper() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x42);
  h.nonce = 0x01020304u;
  h.seq = 7;
  h.challenge = 0x05060708u;
  h.echo = 0x0a0b0c0du;
  Status s = cooling_status("Chill \"zolder\"\n");
  s.fault = true;
  s.water_out_c = -4.25f;
  uint8_t frame[kMaxFrameLen];
  const size_t len = encode_status(h, s, key, frame, sizeof(frame));
  assert(len == kMinStatusFrameLen + strlen("Chill \"zolder\"\n") + strlen("0.4.1"));
  assert(verify_tag(frame, len, key));

  Header ph;
  Status ps;
  assert(parse_header(frame, len, ph) == Parse::OK);
  assert(ph.type == FrameType::STATUS && ph.sender == make_id(0x42));
  assert(ph.nonce == h.nonce && ph.seq == 7 && ph.challenge == h.challenge && ph.echo == h.echo);
  assert(parse_status(frame, len, ps) == Parse::OK);
  assert(ps.active_mode == Mode::COOL && ps.flow_ok && ps.fault);
  assert(std::fabs(ps.water_out_c - (-4.3f)) < 0.01f);  // 0.1 degC resolution, rounded
  assert(strcmp(ps.name, "Chill \"zolder\"?") == 0);    // control characters never cross
  assert(strcmp(ps.fw, "0.4.1") == 0);

  // The water tank state travels in the flag bits; unknown values read as unknown.
  assert(ps.tank == WaterTank::UNKNOWN);
  for (WaterTank tank : {WaterTank::OK, WaterTank::HALF, WaterTank::FULL, WaterTank::MISSING}) {
    Status with_tank = s;
    with_tank.tank = tank;
    const size_t tank_len = encode_status(h, with_tank, key, frame, sizeof(frame));
    assert(parse_status(frame, tank_len, ps) == Parse::OK && ps.tank == tank);
    assert(ps.fault && ps.flow_ok);  // neighbouring flags are untouched
  }
  // The running flag (compressor on) travels in bit 6 and leaves the other flags alone.
  {
    Status running = s;
    running.tank = WaterTank::HALF;
    running.running = true;
    const size_t running_len = encode_status(h, running, key, frame, sizeof(frame));
    assert(parse_status(frame, running_len, ps) == Parse::OK && ps.running);
    assert(ps.tank == WaterTank::HALF && ps.fault && ps.flow_ok);
    running.running = false;
    encode_status(h, running, key, frame, sizeof(frame));
    assert(parse_status(frame, running_len, ps) == Parse::OK && !ps.running && ps.tank == WaterTank::HALF);
  }
  // "Firmware update available" travels in bit 7 and leaves the other flags alone.
  {
    Status update = s;
    update.running = true;
    update.update_available = true;
    const size_t update_len = encode_status(h, update, key, frame, sizeof(frame));
    assert(parse_status(frame, update_len, ps) == Parse::OK && ps.update_available && ps.running);
    assert(ps.fault && ps.flow_ok);
    update.update_available = false;
    encode_status(h, update, key, frame, sizeof(frame));
    assert(parse_status(frame, update_len, ps) == Parse::OK && !ps.update_available && ps.running);
  }
  encode_status(h, s, key, frame, sizeof(frame));
  frame[kHeaderLen + 1] = static_cast<uint8_t>((frame[kHeaderLen + 1] & 0x07) | (7 << 3));
  assert(parse_status(frame, len, ps) == Parse::OK && ps.tank == WaterTank::UNKNOWN && !ps.running);
  assert(strcmp(water_tank_name(WaterTank::FULL), "full") == 0);
  assert(strcmp(water_tank_name(static_cast<WaterTank>(9)), "unknown") == 0);

  // Invalid water-out stays invalid instead of becoming 0 degC.
  s.water_out_c = NAN;
  const size_t len2 = encode_status(h, s, key, frame, sizeof(frame));
  assert(parse_status(frame, len2, ps) == Parse::OK && std::isnan(ps.water_out_c));

  // Any flipped bit or a different key breaks the tag.
  for (size_t i = 0; i < len2; i++) {
    frame[i] ^= 0x01;
    assert(!verify_tag(frame, len2, key));
    frame[i] ^= 0x01;
  }
  assert(!verify_tag(frame, len2, code_key("7KQ2-M9XD-4TPA-W1HD")));

  // Truncation and length lies are structural errors.
  assert(parse_status(frame, len2 - 1, ps) == Parse::MALFORMED);
  frame[kHeaderLen + 4] = kMaxNameLen + 1;
  assert(parse_status(frame, len2, ps) == Parse::MALFORMED);
  frame[kHeaderLen] = 3;
  assert(parse_status(frame, len2, ps) == Parse::MALFORMED);

  // Too little room or an invalid mode encodes nothing.
  assert(encode_status(h, cooling_status(), key, frame, kMinStatusFrameLen) == 0);
  Status bad = cooling_status();
  bad.active_mode = static_cast<Mode>(7);
  assert(encode_status(h, bad, key, frame, sizeof(frame)) == 0);
}

void test_command_round_trip() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x01);
  h.nonce = 5;
  h.seq = 9;
  h.echo = 6;
  Command c;
  c.target = make_id(0x42);
  c.mode = Mode::HEAT;
  c.enable = true;
  c.setpoint_c = 40.5f;
  uint8_t frame[kMaxFrameLen];
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  Header ph;
  Command pc;
  assert(parse_header(frame, kCommandFrameLen, ph) == Parse::OK && ph.type == FrameType::COMMAND);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK);
  assert(pc.target == make_id(0x42) && pc.mode == Mode::HEAT && pc.enable);
  assert(std::fabs(pc.setpoint_c - 40.5f) < 0.01f);

  // A non-finite setpoint can never enable the controller.
  c.setpoint_c = NAN;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK);
  assert(pc.mode == Mode::OFF && !pc.enable && std::isnan(pc.setpoint_c));

  // Enable without a mode is off; an unknown mode is malformed.
  frame[kHeaderLen + kIdLen] = 0;
  frame[kHeaderLen + kIdLen + 1] = 1;
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && !pc.enable && pc.mode == Mode::OFF);
  frame[kHeaderLen + kIdLen] = 9;
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::MALFORMED);
  assert(parse_command(frame, kCommandFrameLen - 1, pc) == Parse::MALFORMED);
}

void test_foreign_traffic_is_ignored() {
  Master m;
  master_init(m, make_id(0x01), 1, 2);
  const uint8_t packet_transport[] = {0x53, 0x55, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  assert(master_receive(m, packet_transport, sizeof(packet_transport), kControllerIp, 0, fresh()) == RxResult::IGNORED);
  uint8_t other_version[kMaxFrameLen] = {'O', 'Q', 'C', 2, 1};
  assert(master_receive(m, other_version, sizeof(other_version), kControllerIp, 0, fresh()) == RxResult::IGNORED);
  uint8_t short_frame[12] = {'O', 'Q', 'C', 1, 1};
  assert(master_receive(m, short_frame, sizeof(short_frame), kControllerIp, 0, fresh()) == RxResult::MALFORMED);
  assert(master_receive(m, nullptr, 0, kControllerIp, 0, fresh()) == RxResult::IGNORED);
}

void test_handshake_binds_both_sides() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7kq2 m9xd 4tpa w1hc");
  assert(master_link_state(link.master, 0, link.now) == LinkState::WAITING);
  // No address known yet: OpenQuatt cannot address the controller.
  uint8_t frame[kMaxFrameLen];
  assert(master_build_command(link.master, 0, Mode::COOL, 18.0f, frame, sizeof(frame)) == 0);

  // 1. The controller's first status is authentic but unbound: OpenQuatt challenges it.
  assert(link.controller_speaks() == RxResult::LEARNED);
  assert(master_link_state(link.master, 0, link.now) == LinkState::CONNECTING);
  assert(link.master.slots[0].ip == kControllerIp);
  assert(link.master.slots[0].status.active_mode == Mode::OFF);  // payload not applied
  assert(link.master.slots[0].session.challenge != 0);

  // 2. OpenQuatt's first command carries that challenge; the controller challenges back.
  assert(link.master_speaks(Mode::COOL, 18.0f) == RxResult::LEARNED);
  assert(!controller_effective_command(link.controller, link.now).enable);

  // 3. The controller echoes OpenQuatt's challenge: its session is bound, status applied.
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  assert(master_link_state(link.master, 0, link.now) == LinkState::CONNECTED);
  assert(link.master.slots[0].status.active_mode == Mode::COOL);
  assert(link.master.slots[0].status.flow_ok);

  // 4. OpenQuatt echoes the controller's challenge: the command applies.
  assert(link.master_speaks(Mode::COOL, 18.0f) == RxResult::ACCEPTED);
  const Command effective = controller_effective_command(link.controller, link.now);
  assert(effective.enable && effective.mode == Mode::COOL && std::fabs(effective.setpoint_c - 18.0f) < 0.01f);

  // Bound sessions keep flowing without further challenges.
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  assert(link.master_speaks(Mode::OFF, NAN) == RxResult::ACCEPTED);
  assert(!controller_effective_command(link.controller, link.now).enable);
}

void test_replays_within_a_session_are_rejected() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  uint8_t status[kMaxFrameLen];
  const size_t status_len = controller_build_status(link.controller, cooling_status(), link.now, status, kMaxFrameLen);
  assert(master_receive(link.master, status, status_len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);
  assert(master_receive(link.master, status, status_len, kControllerIp, link.now, fresh()) == RxResult::REJECTED);

  uint8_t command[kMaxFrameLen];
  const size_t command_len = master_build_command(link.master, 0, Mode::COOL, 18.0f, command, kMaxFrameLen);
  assert(controller_receive(link.controller, command, command_len, link.now, fresh()) == RxResult::ACCEPTED);
  assert(controller_receive(link.controller, command, command_len, link.now, fresh()) == RxResult::REJECTED);
}

// Review scenario: the controller stays up while OpenQuatt restarts many times. Commands
// recorded during OpenQuatt's first session must never apply again, and replaying them
// must not lock out the current session.
void test_old_master_sessions_never_replay() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake(Mode::COOL);
  uint8_t recorded[kMaxFrameLen];
  const size_t recorded_len = master_build_command(link.master, 0, Mode::COOL, 18.0f, recorded, kMaxFrameLen);
  assert(controller_receive(link.controller, recorded, recorded_len, link.now, fresh()) == RxResult::ACCEPTED);

  for (uint32_t boot = 0; boot < 8; boot++) {
    link.reboot_master(0x30000000u + boot);
    link.handshake(Mode::OFF);
  }
  assert(!controller_effective_command(link.controller, link.now).enable);

  for (int replay = 0; replay < 20; replay++) {
    assert(controller_receive(link.controller, recorded, recorded_len, link.now, fresh()) != RxResult::ACCEPTED);
    assert(!controller_effective_command(link.controller, link.now).enable);
  }
  // The current OpenQuatt session is still bound.
  assert(link.master_speaks(Mode::OFF, NAN) == RxResult::ACCEPTED);
  assert(link.master_speaks(Mode::HEAT, 40.0f) == RxResult::ACCEPTED);
  assert(controller_effective_command(link.controller, link.now).mode == Mode::HEAT);
}

// Review scenario: OpenQuatt stays up while the controller restarts many times. Status
// recorded during the controller's first session must never apply again, must not
// redirect commands, and must not hide the current controller's fault.
void test_old_controller_sessions_never_replay() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  uint8_t recorded[kMaxFrameLen];
  const size_t recorded_len =
      controller_build_status(link.controller, cooling_status(), link.now, recorded, kMaxFrameLen);
  assert(master_receive(link.master, recorded, recorded_len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);

  for (uint32_t boot = 0; boot < 8; boot++) {
    link.reboot_controller(0x40000000u + boot);
    link.handshake();
  }
  Status faulted = cooling_status();
  faulted.fault = true;
  faulted.flow_ok = false;
  assert(link.controller_speaks(faulted) == RxResult::ACCEPTED);

  for (int replay = 0; replay < 20; replay++) {
    assert(master_receive(link.master, recorded, recorded_len, kAttackerIp, link.now, fresh()) != RxResult::ACCEPTED);
  }
  assert(link.master.slots[0].status.fault && !link.master.slots[0].status.flow_ok);
  assert(link.master.slots[0].ip == kControllerIp);  // replays never redirect commands
  assert(link.controller_speaks(faulted) == RxResult::ACCEPTED);
  assert(link.master_speaks(Mode::OFF, NAN) == RxResult::ACCEPTED);
  assert(master_link_state(link.master, 0, link.now) == LinkState::CONNECTED);
}

void test_replay_during_handshake_only_delays_it() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  uint8_t old_status[kMaxFrameLen];
  const size_t old_len = controller_build_status(link.controller, cooling_status(), link.now, old_status, kMaxFrameLen);
  link.reboot_master(0x50000000u);
  // An old frame lands between the new master's exchanges: no lockout, the next
  // genuine exchanges complete the handshake.
  assert(link.controller_speaks() == RxResult::LEARNED);
  assert(master_receive(link.master, old_status, old_len, kAttackerIp, link.now, fresh()) != RxResult::ACCEPTED);
  for (int i = 0; i < 3 && link.master_speaks() != RxResult::ACCEPTED; i++) link.controller_speaks();
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  assert(link.master_speaks() == RxResult::ACCEPTED);
}

void test_controller_restart_with_new_address_reconnects() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  link.reboot_controller(0x60000000u);
  link.controller_ip = kAttackerIp + 1;  // DHCP handed out a new address
  assert(link.controller_speaks() == RxResult::LEARNED);
  // While the previous bound session is fresh, unbound frames never move the address.
  assert(link.master.slots[0].ip == kControllerIp);
  link.now += kLinkStaleMs + 1;
  assert(link.controller_speaks() == RxResult::LEARNED);
  assert(link.master.slots[0].ip == kAttackerIp + 1);
  assert(link.master_speaks() == RxResult::LEARNED);
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  assert(link.master_speaks() == RxResult::ACCEPTED);
}

void test_wrong_code_reports_auth_failed() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "AAAA-BBBB-CCCC-DDDD");
  assert(link.controller_speaks() == RxResult::AUTH_FAILED);
  assert(master_link_state(link.master, 0, link.now) == LinkState::AUTH_FAILED);
  assert(link.master.slots[0].ip == 0);  // never address a controller we cannot verify
  link.now += kLinkStaleMs + 1;
  assert(master_link_state(link.master, 0, link.now) == LinkState::WAITING);
}

void test_link_goes_stale_and_controller_times_out() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  assert(master_link_state(link.master, 0, link.now) == LinkState::CONNECTED);
  link.now += kLinkStaleMs;
  assert(master_link_state(link.master, 0, link.now) == LinkState::CONNECTED);
  link.now += 1;
  assert(master_link_state(link.master, 0, link.now) == LinkState::WAITING);

  assert(controller_effective_command(link.controller, link.now).enable);
  link.now += kCommandTimeoutMs - kLinkStaleMs;
  assert(!controller_linked(link.controller, link.now));
  assert(!controller_effective_command(link.controller, link.now).enable);
  assert(controller_effective_command(link.controller, link.now).mode == Mode::OFF);
}

// Review finding: without housekeeping, millis() wrapping (~49.7 days) made a stale
// timestamp look fresh again.
void test_stale_timestamps_do_not_revive_after_wrap() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.now = 0xfffffff0u;
  link.handshake();
  link.now += 0x20;  // wraps past zero and stays fresh
  assert(master_link_state(link.master, 0, link.now) == LinkState::CONNECTED);
  assert(controller_effective_command(link.controller, link.now).enable);

  const uint32_t bound_at = link.now;
  link.now = bound_at + kCommandTimeoutMs + 1;
  master_expire(link.master, link.now);
  uint8_t frame[kMaxFrameLen];
  controller_build_status(link.controller, cooling_status(), link.now, frame, sizeof(frame));  // runs expiry
  link.now = bound_at;  // one full wrap later, the same millis() value comes back
  assert(master_link_state(link.master, 0, link.now) == LinkState::WAITING);
  assert(!controller_linked(link.controller, link.now));
  assert(!controller_effective_command(link.controller, link.now).enable);
}

void test_controller_ignores_commands_for_others() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.controller_speaks();
  Controller other;
  controller_init(other, make_id(0x43), 0x55555555u, code_key("7KQ2-M9XD-4TPA-W1HC"));
  uint8_t frame[kMaxFrameLen];
  const size_t len = master_build_command(link.master, 0, Mode::COOL, 18.0f, frame, sizeof(frame));
  assert(controller_receive(other, frame, len, link.now, fresh()) == RxResult::IGNORED);
  // Status frames are not commands.
  const size_t status_len = controller_build_status(link.controller, cooling_status(), link.now, frame, sizeof(frame));
  assert(controller_receive(other, frame, status_len, link.now, fresh()) == RxResult::IGNORED);
}

void test_unpair_and_repair_reset_the_slot() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  master_unpair(link.master, 0);
  assert(master_link_state(link.master, 0, link.now) == LinkState::UNPAIRED);
  uint8_t frame[kMaxFrameLen];
  assert(master_build_command(link.master, 0, Mode::COOL, 18.0f, frame, sizeof(frame)) == 0);
  assert(link.controller_speaks() == RxResult::DISCOVERED);
  master_pair(link.master, 1, link.controller.self, link.controller.key);
  assert(master_slot_of(link.master, link.controller.self) == 1);
  assert(master_link_state(link.master, 1, link.now) == LinkState::WAITING);
  // Out-of-range slots are inert.
  master_pair(link.master, 3, link.controller.self, link.controller.key);
  assert(master_link_state(link.master, 3, link.now) == LinkState::UNPAIRED);
}

// With real controller names and firmware texts only two entries fit the budget. Paired
// controllers keep theirs, whatever their id: the web app reads their firmware and address from it.
void test_discovery_keeps_paired_controllers_within_budget() {
  Master m;
  master_init(m, make_id(0x01), 1, 2);
  uint8_t frame[kMaxFrameLen];
  const uint8_t ids[] = {0x10, 0x20, 0x30};
  for (uint8_t i = 0; i < 3; i++) {
    Controller c;
    controller_init(c, make_id(ids[i]), 7, code_key("7KQ2-M9XD-4TPA-W1HC"));
    Status st = cooling_status("Chill a1b2c3");
    strncpy(st.fw, "openchill-0.4.6", kMaxFwLen);
    const size_t len = controller_build_status(c, st, 1000 + i, frame, sizeof(frame));
    assert(master_receive(m, frame, len, kControllerIp + i, 1000 + i, fresh()) == RxResult::DISCOVERED);
  }
  master_pair(m, 0, make_id(0x30), code_key("7KQ2-M9XD-4TPA-W1HC"));
  master_pair(m, 1, make_id(0x20), code_key("7KQ2-M9XD-4TPA-W1HC"));
  char json[kDiscoveryJsonBudget + 1];
  const size_t json_len = discovery_json(m, json, sizeof(json));
  assert(json_len == strlen(json) && json_len <= kDiscoveryJsonBudget);
  assert(strstr(json, "e420\",") != nullptr && strstr(json, "e430\",") != nullptr);
  assert(strstr(json, "e410\",") == nullptr);  // the unpaired one no longer fits
}

void test_discovery_lists_expires_and_renders() {
  Master m;
  master_init(m, make_id(0x01), 1, 2);
  char json[kDiscoveryJsonBudget + 1];
  assert(discovery_json(m, json, sizeof(json)) == 2 && strcmp(json, "[]") == 0);

  Controller woonkamer, zolder;
  controller_init(woonkamer, make_id(0x52), 7, code_key("7KQ2-M9XD-4TPA-W1HC"));
  controller_init(zolder, make_id(0x42), 8, code_key("AAAA-BBBB-CCCC-DDDD"));
  uint8_t frame[kMaxFrameLen];
  size_t len = controller_build_status(woonkamer, cooling_status("Woon\\kamer"), 1000, frame, sizeof(frame));
  assert(master_receive(m, frame, len, kControllerIp, 1000, fresh()) == RxResult::DISCOVERED);
  len = controller_build_status(zolder, cooling_status("Zolder"), 5000, frame, sizeof(frame));
  assert(master_receive(m, frame, len, kControllerIp + 1, 5000, fresh()) == RxResult::DISCOVERED);
  master_pair(m, 1, make_id(0x52), code_key("7KQ2-M9XD-4TPA-W1HC"));
  discovery_json(m, json, sizeof(json));
  // Paired controllers come first, then the others by id.
  assert(strcmp(json,
                "[{\"id\":\"a0b1c2d3e452\",\"name\":\"Woon\\\\kamer\",\"fw\":\"0.4.1\",\"slot\":2,"
                "\"ip\":\"192.168.0.10\"},"
                "{\"id\":\"a0b1c2d3e442\",\"name\":\"Zolder\",\"fw\":\"0.4.1\",\"slot\":0,\"ip\":\"193.168.0.10\"}]") ==
         0);

  // A controller that reports a firmware update gets "up":1 after its firmware text.
  Status with_update = cooling_status("Zolder");
  with_update.update_available = true;
  len = controller_build_status(zolder, with_update, 5500, frame, sizeof(frame));
  assert(master_receive(m, frame, len, kControllerIp + 1, 5500, fresh()) == RxResult::DISCOVERED);
  discovery_json(m, json, sizeof(json));
  assert(strstr(json, "\"name\":\"Zolder\",\"fw\":\"0.4.1\",\"up\":1,\"slot\":0") != nullptr);
  assert(strstr(json, "\"name\":\"Woon\\\\kamer\",\"fw\":\"0.4.1\",\"slot\":2") != nullptr);

  // Entries expire after kDiscoveryExpiryMs without a beacon (master_expire includes it).
  master_expire(m, 1000 + kDiscoveryExpiryMs + 1);
  discovery_json(m, json, sizeof(json));
  assert(strstr(json, "e452") == nullptr && strstr(json, "e442") != nullptr);

  // A full table evicts the stalest entry; the rendering never exceeds the budget.
  for (uint8_t i = 0; i < 10; i++) {
    Controller c;
    controller_init(c, make_id(static_cast<uint8_t>(0x60 + i)), 9, code_key("7KQ2-M9XD-4TPA-W1HC"));
    len = controller_build_status(c, cooling_status("Chill met een lange naam"), 6000 + i, frame, sizeof(frame));
    master_receive(m, frame, len, kControllerIp, 6000 + i, fresh());
  }
  size_t used = 0;
  for (const DiscoveredPeer& entry : m.discovered) used += entry.used ? 1 : 0;
  assert(used == kMaxDiscovered);
  const size_t json_len = discovery_json(m, json, sizeof(json));
  assert(json_len == strlen(json) && json_len <= kDiscoveryJsonBudget);
  assert(json[0] == '[' && json[json_len - 1] == ']');
  assert(strstr(json, "e442") == nullptr);  // the oldest entry was evicted
  assert(discovery_json(m, json, 2) == 0);
}

void test_ipv4_text() {
  char text[16];
  format_ipv4(kControllerIp, text);
  assert(strcmp(text, "192.168.0.10") == 0);
  format_ipv4(0xffffffffu, text);
  assert(strcmp(text, "255.255.255.255") == 0);
  format_ipv4(0, text);
  assert(strcmp(text, "0.0.0.0") == 0);
}

void test_golden_frames() {
  // Fixed vectors shared with tests/python/test_chill_link_protocol.py, which checks
  // an independent Python implementation of the same contract against them.
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x42);
  h.nonce = 0x01020304u;
  h.seq = 7;
  h.challenge = 0x05060708u;
  h.echo = 0x0a0b0c0du;
  uint8_t frame[kMaxFrameLen];
  const size_t status_len = encode_status(h, cooling_status(), key, frame, sizeof(frame));
  const std::string status_hex = hex(frame, status_len);
  Command c;
  c.target = make_id(0x42);
  c.mode = Mode::COOL;
  c.enable = true;
  c.setpoint_c = 18.0f;
  h.sender = make_id(0x01);
  const size_t command_len = encode_command(h, c, key, frame, sizeof(frame));
  const std::string command_hex = hex(frame, command_len);
  if (std::getenv("OQ_CHILL_LINK_PRINT_GOLDEN") != nullptr) {
    std::printf("key %016llx %016llx\nstatus %s\ncommand %s\n", static_cast<unsigned long long>(key.k0),
                static_cast<unsigned long long>(key.k1), status_hex.c_str(), command_hex.c_str());
  }
  assert(key.k0 == 0xfc4012f9f8288e91ULL && key.k1 == 0xac44608019e4baedULL);
  assert(status_hex ==
         "4f51430101a0b1c2d3e4420403020107000000080706050d0c0b0a01057b000c4368696c6c207a6f6c64657205302e342e318ed56a9e1"
         "0227f0b");
  assert(command_hex == "4f51430102a0b1c2d3e4010403020107000000080706050d0c0b0aa0b1c2d3e4420101b4002d8867f8cb01f358");
}

Telemetry heating_telemetry() {
  Telemetry t;
  t.water_in_c = 19.0f;
  t.room_c = 10.8f;
  t.air_coil_c = 31.4f;
  t.discharge_c = 62.5f;
  t.suction_c = -3.2f;
  t.suction_bar = 2.7f;
  t.fan_rpm = 812;
  t.fan_target_rpm = 820;
  t.pump_rpm = 4910;
  t.humidity_pct = 48;
  t.eev_pct = 40;
  t.fan_mode = FanMode::NORMAL;
  t.flags_valid = true;
  t.compressor = true;
  t.four_way = true;
  t.solenoid = true;
  return t;
}

void test_telemetry_round_trip_and_unknowns() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x42);
  h.nonce = 7;
  h.seq = 9;
  uint8_t frame[kMaxFrameLen + 4];
  const size_t len = encode_telemetry(h, heating_telemetry(), key, frame, kMaxFrameLen);
  assert(len == kMinTelemetryFrameLen + 11 && verify_tag(frame, len, key));
  Header ph;
  assert(parse_header(frame, len, ph) == Parse::OK && ph.type == FrameType::TELEMETRY);
  Telemetry t;
  assert(parse_telemetry(frame, len, t) == Parse::OK);
  assert(std::fabs(t.water_in_c - 19.0f) < 0.01f && std::fabs(t.room_c - 10.8f) < 0.01f);
  assert(std::fabs(t.air_coil_c - 31.4f) < 0.01f && std::fabs(t.discharge_c - 62.5f) < 0.01f);
  assert(std::fabs(t.suction_c + 3.2f) < 0.01f && std::fabs(t.suction_bar - 2.7f) < 0.01f);
  assert(t.fan_rpm == 812 && t.fan_target_rpm == 820 && t.pump_rpm == 4910 && t.humidity_pct == 48);
  assert(t.fan_mode == FanMode::NORMAL && t.flags_valid && t.compressor && t.four_way && t.solenoid);
  assert(t.eev_pct == 40);

  // Unknown values stay unknown instead of becoming 0.
  Telemetry unknown;
  assert(encode_telemetry(h, unknown, key, frame, kMaxFrameLen) == kMinTelemetryFrameLen + 11);
  Telemetry u;
  assert(parse_telemetry(frame, kMinTelemetryFrameLen + 11, u) == Parse::OK);
  assert(u.eev_pct == -1 && u.flow_test == FlowTest::UNSUPPORTED && u.flow_test_s == -1);
  assert(u.purge == PurgeState::UNSUPPORTED && u.attention == Attention::UNSUPPORTED);
  assert(u.attention_min == -1 && u.release_min == -1 && u.features == 0 && u.button_presses == 0);
  assert(std::isnan(u.water_in_c) && std::isnan(u.room_c) && std::isnan(u.suction_bar));
  assert(u.fan_rpm == -1 && u.pump_rpm == -1 && u.humidity_pct == -1 && u.fan_mode == FanMode::DEFAULT);
  assert(!u.flags_valid && !u.compressor);
  // A real reading at the sentinel value is nudged off it, never read back as unknown.
  assert(!std::isnan(decode_deci_or_unknown(encode_deci_or_unknown(-3276.8f))));

  // A controller without the appended fields (base length) still parses, with them unknown.
  uint8_t base[kMaxFrameLen];
  assert(encode_telemetry(h, heating_telemetry(), key, base, kMaxFrameLen) == kMinTelemetryFrameLen + 11);
  append_tag(base, kMinTelemetryFrameLen - kTagLen, key);
  Telemetry b;
  assert(parse_telemetry(base, kMinTelemetryFrameLen, b) == Parse::OK && b.eev_pct == -1 && b.fan_rpm == 812);
  assert(b.flow_test == FlowTest::UNSUPPORTED && b.flow_test_s == -1 && b.purge == PurgeState::UNSUPPORTED);
  assert(b.attention == Attention::UNSUPPORTED && b.attention_min == -1 && b.release_min == -1);
  assert(b.features == 0 && b.button_presses == 0);
  // Fields appended by a newer controller are skipped; too short is malformed.
  uint8_t longer[kMaxFrameLen];
  memcpy(longer, frame, kMinTelemetryFrameLen - kTagLen);
  longer[kMinTelemetryFrameLen - kTagLen] = 0x55;
  longer[kMinTelemetryFrameLen - kTagLen + 1] = 0x66;
  append_tag(longer, kMinTelemetryFrameLen - kTagLen + 2, key);
  assert(parse_telemetry(longer, kMinTelemetryFrameLen + 2, u) == Parse::OK);
  assert(parse_telemetry(frame, kMinTelemetryFrameLen - 1, u) == Parse::MALFORMED);
  // An unknown frame type is ignored like any foreign traffic.
  frame[4] = 5;
  assert(parse_header(frame, kMinTelemetryFrameLen, ph) == Parse::FOREIGN);
}

void test_command_carries_the_fan_preset() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x01);
  h.nonce = 1;
  h.seq = 2;
  Command c;
  c.target = make_id(0x42);
  c.mode = Mode::HEAT;
  c.enable = true;
  c.setpoint_c = 23.0f;
  c.fan = FanMode::HIGH;
  uint8_t frame[kMaxFrameLen];
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  // Bit 0 stays the enable bit, so a controller that predates the preset still runs.
  assert((frame[kHeaderLen + kIdLen + 1] & 0x01) == 0x01);
  Command pc;
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK);
  assert(pc.enable && pc.mode == Mode::HEAT && pc.fan == FanMode::HIGH);
  // Off carries no preset.
  c.mode = Mode::OFF;
  c.enable = false;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.fan == FanMode::DEFAULT);
}

// The controller's side of the flow test as the contract describes it: once per command
// interval, on its own clock, it looks at the latest command it accepted. A run starts on a
// request once the request was seen off since the last run, aborts as soon as a look finds it
// dropped, and finishes after `run_looks` looks that found it.
struct FlowTestController {
  bool done = false;
  bool running = false;
  int ran = 0;
  int finished = 0;
  int aborted = 0;

  void look(bool request, int run_looks) {
    if (!request) {
      done = false;
      if (running) aborted++;
      running = false;
      return;
    }
    if (!running && done) return;
    if (!running) {
      running = true;
      ran = 0;
    }
    if (++ran >= run_looks) {
      running = false;
      done = true;
      finished++;
    }
  }
};

// OpenQuatt sends a command every interval; the controller looks `phase_ms` later on its own
// clock and sees the latest command that has arrived by then.
struct FlowTestLink {
  explicit FlowTestLink(uint32_t phase_ms) : next_look_ms(phase_ms) {}

  // One command interval: what the gate decides, whether the frame went out, whether it
  // arrived and how late. Returns whether the command carried the request.
  bool step(bool wanted, bool went_out = true, bool arrived = true, uint32_t delay_ms = 0) {
    const bool request = flow_test_gate_request(gate, wanted);
    if (went_out) flow_test_gate_sent(gate, request);
    const bool delivered = went_out && arrived;
    const uint32_t arrival_ms = now_ms + delay_ms;
    while (next_look_ms < now_ms + kCommandIntervalMs) {
      controller.look(delivered && next_look_ms >= arrival_ms ? request : latest, 31);
      next_look_ms += kCommandIntervalMs;
    }
    if (delivered) latest = request;
    now_ms += kCommandIntervalMs;
    return request;
  }

  FlowTestGate gate;
  FlowTestController controller;
  bool latest = false;
  uint32_t now_ms = 0;
  uint32_t next_look_ms;
};

void test_flow_test_request_stays_on_for_the_run() {
  for (uint32_t phase = 0; phase < kCommandIntervalMs; phase += 50) {
    FlowTestLink link(phase);
    // A fresh request first lets the controller see it off, then stays on until the run is done
    // (about a minute): a request that dropped in between would abort the run.
    for (uint8_t i = 0; i < kFlowTestRearmCommands; i++) assert(!link.step(true));
    int on = 0;
    while (link.controller.finished == 0 && on < 100) {
      assert(link.step(true));
      on++;
    }
    assert(link.controller.finished == 1 && link.controller.aborted == 0);

    // The result ends the request (OpenQuatt switches the test off) and the operator retries
    // before the next command. The first command without the request gets lost and the next
    // ones arrive late while the request itself is on time again: the controller still sees it
    // off on one of its looks, so the retry runs instead of hanging on the latch.
    flow_test_gate_end(link.gate);
    assert(!link.step(true, true, false));
    for (uint8_t i = 1; i < kFlowTestRearmCommands; i++) assert(!link.step(true, true, true, 300));
    on = 0;
    while (link.controller.finished == 1 && on < 100) {
      assert(link.step(true));
      on++;
    }
    assert(link.controller.finished == 2 && link.controller.aborted == 0);
  }

  FlowTestLink link(700);
  // A command that never went out does not count towards re-arming.
  assert(!link.step(true, false));
  assert(!link.step(true, false));
  for (uint8_t i = 0; i < kFlowTestRearmCommands; i++) assert(!link.step(true));
  assert(link.step(true));

  // The unit is commanded to run mid-run: that command carries no request and aborts the run; a
  // request afterwards re-arms like any other.
  for (int i = 0; i < 5; i++) assert(link.step(true));
  assert(!link.step(false));
  assert(link.controller.aborted == 1 && !link.gate.on_air);
  for (uint8_t i = 1; i < kFlowTestRearmCommands; i++) assert(!link.step(true));
  assert(link.step(true));
}

void test_flow_test_command_and_report() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x01);
  h.nonce = 1;
  h.seq = 2;
  Command c;
  c.target = make_id(0x42);
  c.flow_test = true;
  uint8_t frame[kMaxFrameLen];
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  // Mode off without the enable bit: a controller that predates the flow test just stays off.
  assert(frame[kHeaderLen + kIdLen] == 0 && frame[kHeaderLen + kIdLen + 1] == 0x08);
  Command pc;
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK);
  assert(!pc.enable && pc.mode == Mode::OFF && pc.flow_test);
  // A running mode never carries the flow test.
  c.mode = Mode::HEAT;
  c.enable = true;
  c.setpoint_c = 22.0f;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.enable && !pc.flow_test);
  frame[kHeaderLen + kIdLen + 1] |= 0x08;  // even if a sender sets the bit
  append_tag(frame, kCommandFrameLen - kTagLen, key);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.enable && !pc.flow_test);

  // Over the link: the controller sees it only while commands keep arriving.
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  size_t len = master_build_command(link.master, 0, Mode::OFF, NAN, frame, sizeof(frame), FanMode::DEFAULT, true);
  assert(len == kCommandFrameLen);
  assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
  Command eff = controller_effective_command(link.controller, link.now);
  assert(eff.mode == Mode::OFF && !eff.enable && eff.flow_test);
  link.now += kCommandTimeoutMs + 1;
  eff = controller_effective_command(link.controller, link.now);
  assert(!eff.flow_test);
  // The master never asks for it together with a running mode.
  len = master_build_command(link.master, 0, Mode::COOL, 18.0f, frame, sizeof(frame), FanMode::DEFAULT, true);
  assert(parse_command(frame, len, pc) == Parse::OK && pc.enable && !pc.flow_test);

  // Report: state and seconds as appended telemetry fields.
  Telemetry t = heating_telemetry();
  t.flow_test = FlowTest::RUNNING;
  t.flow_test_s = 42;
  Header th;
  th.sender = make_id(0x42);
  len = encode_telemetry(th, t, key, frame, sizeof(frame));
  Telemetry pt;
  assert(parse_telemetry(frame, len, pt) == Parse::OK);
  assert(pt.flow_test == FlowTest::RUNNING && pt.flow_test_s == 42 && pt.eev_pct == 40);
  t.flow_test_s = 999;  // clamps
  len = encode_telemetry(th, t, key, frame, sizeof(frame));
  assert(parse_telemetry(frame, len, pt) == Parse::OK && pt.flow_test_s == 255);
  char json[kTelemetryJsonBudget + 1];
  t.flow_test = FlowTest::NO_FLOW;
  t.flow_test_s = 60;
  assert(telemetry_json(t, json, sizeof(json)) > 0);
  assert(std::string(json).find(",\"xt\":3,\"xs\":60}") != std::string::npos);
  // The worst case still fits a Home Assistant state.
  Telemetry worst = t;
  worst.water_in_c = worst.room_c = worst.air_coil_c = worst.discharge_c = worst.suction_c = worst.suction_bar =
      -999.9f;
  worst.fan_rpm = worst.fan_target_rpm = worst.pump_rpm = 65534;
  worst.humidity_pct = worst.eev_pct = 100;
  worst.fan_mode = FanMode::NORMAL;
  worst.flow_test_s = 255;
  worst.purge = PurgeState::VALVE_OPEN;
  worst.attention = Attention::UNIT_PROTECTION;
  worst.attention_min = worst.release_min = 65534;
  worst.features = 0xff;
  assert(telemetry_json(worst, json, sizeof(json)) > 0);
}

void test_attention_report() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x42);
  uint8_t frame[kMaxFrameLen];
  Telemetry t = heating_telemetry();
  t.purge = PurgeState::NONE;
  t.attention = Attention::FROST_PAUSE;
  t.attention_min = 12;
  t.release_min = 18;
  size_t len = encode_telemetry(h, t, key, frame, sizeof(frame));
  assert(len == kMinTelemetryFrameLen + 11 && verify_tag(frame, len, key));
  Telemetry pt;
  assert(parse_telemetry(frame, len, pt) == Parse::OK);
  assert(pt.attention == Attention::FROST_PAUSE && pt.attention_min == 12 && pt.release_min == 18);
  char json[kTelemetryJsonBudget + 1];
  assert(telemetry_json(t, json, sizeof(json)) > 0);
  assert(std::string(json).find(",\"pg\":0,\"at\":5,\"am\":12,\"aw\":18}") != std::string::npos);

  // Nothing to report is reported as such; unknown minutes are left out.
  t.attention = Attention::NONE;
  t.attention_min = t.release_min = -1;
  len = encode_telemetry(h, t, key, frame, sizeof(frame));
  assert(parse_telemetry(frame, len, pt) == Parse::OK);
  assert(pt.attention == Attention::NONE && pt.attention_min == -1 && pt.release_min == -1);
  assert(telemetry_json(t, json, sizeof(json)) > 0);
  assert(std::string(json).find(",\"at\":0}") != std::string::npos);

  // Minutes clamp below the unknown marker.
  t.attention = Attention::UNIT_PROTECTION;
  t.attention_min = 100000;
  len = encode_telemetry(h, t, key, frame, sizeof(frame));
  assert(parse_telemetry(frame, len, pt) == Parse::OK && pt.attention_min == 65534);

  // An attention a receiver does not know yet (newer firmware) is kept, with its minutes; only
  // 0xff means a controller without the field.
  frame[kMinTelemetryFrameLen + 4 - kTagLen] = 0x40;
  append_tag(frame, len - kTagLen, key);
  assert(parse_telemetry(frame, len, pt) == Parse::OK);
  assert(static_cast<uint8_t>(pt.attention) == 0x40 && pt.attention_min == 65534);
  assert(telemetry_json(pt, json, sizeof(json)) > 0);
  assert(std::string(json).find("\"at\":64,\"am\":65534") != std::string::npos);
  frame[kMinTelemetryFrameLen + 4 - kTagLen] = 0xff;
  append_tag(frame, len - kTagLen, key);
  assert(parse_telemetry(frame, len, pt) == Parse::OK);
  assert(pt.attention == Attention::UNSUPPORTED && pt.attention_min == -1 && pt.release_min == -1);

  // A frame cut after the attention byte keeps the attention, without minutes.
  t.attention = Attention::UNIT_SILENT;
  len = encode_telemetry(h, t, key, frame, sizeof(frame));
  append_tag(frame, kMinTelemetryFrameLen + 5 - kTagLen, key);
  Telemetry cut;
  assert(parse_telemetry(frame, kMinTelemetryFrameLen + 5, cut) == Parse::OK);
  assert(cut.attention == Attention::UNIT_SILENT && cut.attention_min == -1 && cut.release_min == -1);
}

void test_purge_command_and_report() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x01);
  Command c;
  c.target = make_id(0x42);
  uint8_t frame[kMaxFrameLen];
  Command pc;
  // Valve closed, then open: off commands that older controllers just obey as off.
  c.purge = Purge::VALVE_CLOSED;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  assert(frame[kHeaderLen + kIdLen] == 0 && frame[kHeaderLen + kIdLen + 1] == 0x10);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && !pc.enable && pc.purge == Purge::VALVE_CLOSED);
  c.purge = Purge::VALVE_OPEN;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  assert(frame[kHeaderLen + kIdLen + 1] == 0x30);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.purge == Purge::VALVE_OPEN && !pc.flow_test);
  // The flow test wins over a purge; a running mode carries neither.
  c.flow_test = true;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.flow_test && pc.purge == Purge::NONE);
  frame[kHeaderLen + kIdLen + 1] = 0x38;  // both bits from a sender: still only the flow test
  append_tag(frame, kCommandFrameLen - kTagLen, key);
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.flow_test && pc.purge == Purge::NONE);
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  size_t len = master_build_command(link.master, 0, Mode::HEAT, 22.0f, frame, sizeof(frame), FanMode::DEFAULT, false,
                                    Purge::VALVE_OPEN);
  assert(parse_command(frame, len, pc) == Parse::OK && pc.enable && pc.purge == Purge::NONE);
  len = master_build_command(link.master, 0, Mode::OFF, NAN, frame, sizeof(frame), FanMode::DEFAULT, false,
                             Purge::VALVE_OPEN);
  assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
  assert(controller_effective_command(link.controller, link.now).purge == Purge::VALVE_OPEN);
  link.now += kCommandTimeoutMs + 1;  // only while commands keep arriving
  assert(controller_effective_command(link.controller, link.now).purge == Purge::NONE);
  // Report.
  Telemetry t = heating_telemetry();
  t.purge = PurgeState::VALVE_CLOSED;
  Header th;
  th.sender = make_id(0x42);
  len = encode_telemetry(th, t, key, frame, sizeof(frame));
  Telemetry pt;
  assert(parse_telemetry(frame, len, pt) == Parse::OK && pt.purge == PurgeState::VALVE_CLOSED);
  char json[kTelemetryJsonBudget + 1];
  assert(telemetry_json(t, json, sizeof(json)) > 0 && std::string(json).find("\"pg\":2}") != std::string::npos);
}

void test_telemetry_only_from_the_bound_session() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  uint8_t frame[kMaxFrameLen];
  // Before the handshake: authentic but no bound session, so it is not applied.
  size_t len = controller_build_telemetry(link.controller, heating_telemetry(), frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::REJECTED);
  assert(master_telemetry(link.master, 0, link.now) == nullptr);
  link.handshake();
  len = controller_build_telemetry(link.controller, heating_telemetry(), frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);
  const Telemetry* t = master_telemetry(link.master, 0, link.now);
  assert(t != nullptr && t->fan_rpm == 812);
  // A replay is rejected; status keeps flowing on the shared sequence numbers.
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::REJECTED);
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  // Telemetry never moves the link state or the address.
  link.now += kLinkStaleMs + 1;
  len = controller_build_telemetry(link.controller, heating_telemetry(), frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, 0x0a0b0c0du, link.now, fresh()) == RxResult::ACCEPTED);
  assert(master_link_state(link.master, 0, link.now) != LinkState::CONNECTED);
  assert(link.master.slots[0].ip == kControllerIp);
  assert(master_telemetry(link.master, 0, link.now) == nullptr);  // not connected: nothing shown
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  assert(master_telemetry(link.master, 0, link.now) != nullptr);
  // It goes stale with the link and is forgotten.
  link.now += kLinkStaleMs + 1;
  master_expire(link.master, link.now);
  assert(master_telemetry(link.master, 0, link.now) == nullptr);
  assert(link.master.slots[0].telemetry.fan_rpm == -1);
  // Wrong key: authentication fails; unpaired sender: ignored.
  Controller stranger;
  controller_init(stranger, make_id(0x42), 0x33333333u, code_key("ZZZZ-ZZZZ-ZZZZ-ZZZZ"));
  len = controller_build_telemetry(stranger, heating_telemetry(), frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::AUTH_FAILED);
  controller_init(stranger, make_id(0x77), 0x33333333u, code_key("7KQ2-M9XD-4TPA-W1HC"));
  len = controller_build_telemetry(stranger, heating_telemetry(), frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::IGNORED);
}

void test_on_off() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x01);
  uint8_t frame[kMaxFrameLen];
  Command c;
  c.target = make_id(0x42);
  Command pc;

  // The user's on/off follows the sound byte; without a sound that byte keeps the controller's own.
  c.on_off = OnOff::ON;
  size_t len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 2 && verify_tag(frame, len, key));
  assert(parse_command(frame, len, pc) == Parse::OK);
  assert(pc.on_off == OnOff::ON && pc.startup_sound == kStartupSoundKeep && !pc.enable);
  c.on_off = OnOff::OFF;
  c.startup_sound = 5;
  len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 2 && parse_command(frame, len, pc) == Parse::OK);
  assert(pc.on_off == OnOff::OFF && pc.startup_sound == 5);
  assert(encode_command(h, c, key, frame, kCommandFrameLen + 1) == 0);  // no room for both bytes
  // Unknown is not sent; a command with only the sound (or nothing) carries no on/off.
  c.on_off = OnOff::UNKNOWN;
  len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 1 && parse_command(frame, len, pc) == Parse::OK && pc.on_off == OnOff::UNKNOWN);
  c.startup_sound = kStartupSoundKeep;
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  // A value this version does not know reads as unknown.
  c.on_off = OnOff::ON;
  len = encode_command(h, c, key, frame, sizeof(frame));
  frame[kCommandFrameLen + 2 - kTagLen - 1] = 7;
  append_tag(frame, kCommandFrameLen + 2 - kTagLen, key);
  assert(parse_command(frame, len, pc) == Parse::OK && pc.on_off == OnOff::UNKNOWN);

  // The handled presses follow the on/off byte (0 when unknown); every count 0-255 travels.
  c.on_off = OnOff::UNKNOWN;
  c.presses_handled = 0;
  len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 3 && parse_command(frame, len, pc) == Parse::OK);
  assert(pc.presses_handled == 0 && pc.on_off == OnOff::UNKNOWN && pc.startup_sound == kStartupSoundKeep);
  c.on_off = OnOff::ON;
  c.presses_handled = 255;
  len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 3 && parse_command(frame, len, pc) == Parse::OK);
  assert(pc.presses_handled == 255 && pc.on_off == OnOff::ON);
  assert(encode_command(h, c, key, frame, kCommandFrameLen + 2) == 0);
  c.presses_handled = 256;  // out of range: not sent
  len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 2 && parse_command(frame, len, pc) == Parse::OK && pc.presses_handled == -1);
  c.presses_handled = -1;

  // Over the link the controller sees it while the unit is held off, and loses it with the link.
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  len = master_build_command(link.master, 0, Mode::OFF, NAN, frame, sizeof(frame), FanMode::DEFAULT, false, Purge::NONE,
                             kStartupSoundKeep, OnOff::ON);
  assert(len == kCommandFrameLen + 2);
  assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
  Command eff = controller_effective_command(link.controller, link.now);
  assert(eff.mode == Mode::OFF && eff.on_off == OnOff::ON && eff.startup_sound == kStartupSoundKeep);
  len = master_build_command(link.master, 0, Mode::HEAT, 21.0f, frame, sizeof(frame), FanMode::DEFAULT, false,
                             Purge::NONE, kStartupSoundKeep, OnOff::ON);
  assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
  eff = controller_effective_command(link.controller, link.now);
  assert(eff.mode == Mode::HEAT && eff.on_off == OnOff::ON && eff.presses_handled == -1);
  len = master_build_command(link.master, 0, Mode::OFF, NAN, frame, sizeof(frame), FanMode::DEFAULT, false, Purge::NONE,
                             kStartupSoundKeep, OnOff::OFF, 7);
  assert(len == kCommandFrameLen + 3);
  assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
  eff = controller_effective_command(link.controller, link.now);
  assert(eff.on_off == OnOff::OFF && eff.presses_handled == 7);
  link.now += kCommandTimeoutMs + 1;
  eff = controller_effective_command(link.controller, link.now);
  assert(eff.on_off == OnOff::UNKNOWN && eff.presses_handled == -1);
}

void test_startup_sound() {
  const Key key = code_key("7KQ2-M9XD-4TPA-W1HC");
  Header h;
  h.sender = make_id(0x01);
  uint8_t frame[kMaxFrameLen];
  Command c;
  c.target = make_id(0x42);
  c.mode = Mode::COOL;
  c.enable = true;
  c.setpoint_c = 18.0f;

  // Without a sound the command keeps the length older controllers accept.
  assert(encode_command(h, c, key, frame, sizeof(frame)) == kCommandFrameLen);
  Command pc;
  assert(parse_command(frame, kCommandFrameLen, pc) == Parse::OK && pc.startup_sound == kStartupSoundKeep);

  // With a sound it gains one byte, for every mode and also while off.
  c.startup_sound = 21;
  size_t len = encode_command(h, c, key, frame, sizeof(frame));
  assert(len == kCommandFrameLen + 1 && verify_tag(frame, len, key));
  assert(parse_command(frame, len, pc) == Parse::OK);
  assert(pc.startup_sound == 21 && pc.mode == Mode::COOL && pc.enable && std::fabs(pc.setpoint_c - 18.0f) < 0.01f);
  c.mode = Mode::OFF;
  c.enable = false;
  c.startup_sound = kStartupSoundOff;
  len = encode_command(h, c, key, frame, sizeof(frame));
  assert(parse_command(frame, len, pc) == Parse::OK && pc.startup_sound == kStartupSoundOff && !pc.enable);
  // A buffer without room for the appended byte encodes nothing.
  assert(encode_command(h, c, key, frame, kCommandFrameLen) == 0);
  // Fields a newer OpenQuatt appends after the sound are skipped.
  uint8_t longer[kMaxFrameLen];
  memcpy(longer, frame, kCommandFrameLen + 1 - kTagLen);
  longer[kCommandFrameLen + 1 - kTagLen] = 0x77;
  append_tag(longer, kCommandFrameLen + 2 - kTagLen, key);
  assert(parse_command(longer, kCommandFrameLen + 2, pc) == Parse::OK && pc.startup_sound == kStartupSoundOff);

  // The master only appends the sound it is given.
  Master m;
  m.self = make_id(0x01);
  m.nonce = 3;
  m.slot_count = 1;
  m.slots[0].paired = true;
  m.slots[0].ip = 0x0a00000a;
  m.slots[0].peer = make_id(0x42);
  m.slots[0].key = key;
  assert(master_build_command(m, 0, Mode::HEAT, 21.0f, frame, sizeof(frame)) == kCommandFrameLen);
  len = master_build_command(m, 0, Mode::HEAT, 21.0f, frame, sizeof(frame), FanMode::HIGH, false, Purge::NONE, 1);
  assert(len == kCommandFrameLen + 1 && parse_command(frame, len, pc) == Parse::OK);
  assert(pc.startup_sound == 1 && pc.fan == FanMode::HIGH && pc.mode == Mode::HEAT);

  // Over the link the controller sees the sound while the unit is commanded off, too.
  {
    Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
    link.handshake();
    len = master_build_command(link.master, 0, Mode::OFF, NAN, frame, sizeof(frame), FanMode::DEFAULT, false,
                               Purge::NONE, 22);
    assert(len == kCommandFrameLen + 1);
    assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
    Command eff = controller_effective_command(link.controller, link.now);
    assert(eff.mode == Mode::OFF && !eff.enable && eff.startup_sound == 22);
    len = master_build_command(link.master, 0, Mode::HEAT, 21.0f, frame, sizeof(frame), FanMode::DEFAULT, false,
                               Purge::NONE, 23);
    assert(controller_receive(link.controller, frame, len, link.now, fresh()) == RxResult::ACCEPTED);
    eff = controller_effective_command(link.controller, link.now);
    assert(eff.mode == Mode::HEAT && eff.startup_sound == 23);
    // A stale link carries no sound.
    link.now += kCommandTimeoutMs + 1;
    assert(controller_effective_command(link.controller, link.now).startup_sound == kStartupSoundKeep);
  }

  // The controller reports in its telemetry that it takes the sound.
  Header th;
  th.sender = make_id(0x42);
  Telemetry t = heating_telemetry();
  t.features = kFeatureStartupSound;
  len = encode_telemetry(th, t, key, frame, sizeof(frame));
  Telemetry pt;
  assert(parse_telemetry(frame, len, pt) == Parse::OK && pt.features == kFeatureStartupSound);
  char json[kTelemetryJsonBudget + 1];
  assert(telemetry_json(t, json, sizeof(json)) > 0);
  assert(std::string(json).find(",\"fe\":1}") != std::string::npos);
  // A controller without the fields reports no features and no button presses.
  append_tag(frame, len - 2 - kTagLen, key);
  Telemetry older;
  assert(parse_telemetry(frame, len - 2, older) == Parse::OK && older.features == 0 && older.button_presses == 0);

  // A controller with an on/off button reports its press counter after the features.
  t.features = kFeatureStartupSound | kFeatureButton;
  t.button_presses = 255;
  len = encode_telemetry(th, t, key, frame, sizeof(frame));
  assert(parse_telemetry(frame, len, pt) == Parse::OK);
  assert(pt.features == (kFeatureStartupSound | kFeatureButton) && pt.button_presses == 255);
  // Without the counter byte (features only) the count reads 0.
  append_tag(frame, len - 1 - kTagLen, key);
  Telemetry features_only;
  assert(parse_telemetry(frame, len - 1, features_only) == Parse::OK);
  assert(features_only.features == (kFeatureStartupSound | kFeatureButton) && features_only.button_presses == 0);

  // Ids and keys map both ways; ids are unique and unknown ones stay unknown.
  for (const auto& sound : kStartupSounds) {
    assert(startup_sound_id(sound.key) == sound.id);
    assert(std::string(startup_sound_key(sound.id)) == sound.key);
    assert(sound.id != kStartupSoundKeep);
  }
  assert(std::string(startup_sound_key(kStartupSoundDefault)) == "dansje");
  assert(startup_sound_key(150) == nullptr && startup_sound_id("star wars") == kStartupSoundKeep);
  assert(startup_sound_id(nullptr) == kStartupSoundKeep);
}

void test_telemetry_json() {
  char json[kTelemetryJsonBudget + 1];
  assert(telemetry_json(heating_telemetry(), json, sizeof(json)) > 0);
  assert(std::string(json) ==
         "{\"wi\":19.0,\"rt\":10.8,\"ac\":31.4,\"td\":62.5,\"ts\":-3.2,\"ps\":2.7,\"fr\":812,\"ft\":820,\"pr\":4910,"
         "\"rh\":48,\"ev\":40,\"fm\":\"normal\",\"co\":1,\"4w\":1,\"sv\":1}");
  Telemetry unknown;
  assert(telemetry_json(unknown, json, sizeof(json)) == 2 && std::string(json) == "{}");
  Telemetry small;
  small.room_c = -0.04f;  // rounds to -0.0: stays a valid number
  small.fan_rpm = 0;
  assert(telemetry_json(small, json, sizeof(json)) > 0);
  assert(std::string(json) == "{\"rt\":0.0,\"fr\":0}" || std::string(json) == "{\"rt\":-0.0,\"fr\":0}");
  small.room_c = -0.5f;
  assert(telemetry_json(small, json, sizeof(json)) > 0 && std::string(json) == "{\"rt\":-0.5,\"fr\":0}");
  // Too small a buffer renders nothing rather than a truncated object.
  assert(telemetry_json(heating_telemetry(), json, 40) == 0);
}

}  // namespace

void test_button_reports() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  uint8_t frame[kMaxFrameLen];
  uint8_t presses = 0;
  uint32_t session = 0;
  link.handshake();
  Telemetry t = heating_telemetry();
  // A controller without a button reports none.
  size_t len = controller_build_telemetry(link.controller, t, frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);
  assert(!master_button(link.master, 0, link.now, presses, session));
  // With a button: the counter and the session it counts in.
  t.features = kFeatureButton;
  t.button_presses = 1;
  len = controller_build_telemetry(link.controller, t, frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);
  assert(master_button(link.master, 0, link.now, presses, session) && presses == 1);
  const uint32_t first_session = session;
  // Too old a report counts as a gap, though the link is still connected.
  link.now += kButtonReportMaxAgeMs + 1;
  assert(link.controller_speaks() == RxResult::ACCEPTED);
  assert(!master_button(link.master, 0, link.now, presses, session));
  // The controller restarts: until its first report of the new session, the old report keeps
  // the old session, so its count is never read as the new session's.
  len = controller_build_telemetry(link.controller, t, frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);
  link.reboot_controller(0x60000000u);
  link.handshake();
  assert(master_button(link.master, 0, link.now, presses, session));
  assert(presses == 1 && session == first_session);
  t.button_presses = 0;
  len = controller_build_telemetry(link.controller, t, frame, sizeof(frame));
  assert(master_receive(link.master, frame, len, kControllerIp, link.now, fresh()) == RxResult::ACCEPTED);
  assert(master_button(link.master, 0, link.now, presses, session));
  assert(presses == 0 && session != first_session);
}

void test_configuration_sync() {
  Link link("7KQ2-M9XD-4TPA-W1HC", "7KQ2-M9XD-4TPA-W1HC");
  link.handshake();
  Configuration config;
  config.revision = 42;
  config.usage = 2;
  config.id_action = 2;
  for (size_t i = 0; i < sizeof(config.id); ++i) config.id[i] = static_cast<uint8_t>(i);
  const size_t len = master_build_configuration(link.master, 0, config, link.frame, sizeof(link.frame));
  assert(len > 0);
  assert(controller_receive(link.controller, link.frame, len, link.now, fresh()) == RxResult::ACCEPTED);
  assert(link.controller.configuration.revision == 42 && link.controller.configuration.usage == 2);
  assert(link.controller.configuration.id_action == 2 && link.controller.configuration.id[15] == 15);
  assert(controller_receive(link.controller, link.frame, len, link.now, fresh()) == RxResult::REJECTED);
  const size_t tampered_len = master_build_configuration(link.master, 0, config, link.frame, sizeof(link.frame));
  link.frame[kHeaderLen + kIdLen + 5] ^= 1;
  assert(controller_receive(link.controller, link.frame, tampered_len, link.now, fresh()) == RxResult::AUTH_FAILED);
  assert(link.controller.configuration.revision == 42 && link.controller.configuration.id[0] == 0);
  Configuration parsed;
  assert(parse_configuration(link.frame, len - 1, parsed) == Parse::MALFORMED);
  link.frame[kHeaderLen + kIdLen + 4] = 0xff;
  assert(parse_configuration(link.frame, len, parsed) == Parse::MALFORMED);
  config.revision = 43;
  config.usage = 0;
  config.id_action = 1;
  const size_t clear_len = master_build_configuration(link.master, 0, config, link.frame, sizeof(link.frame));
  assert(controller_receive(link.controller, link.frame, clear_len, link.now, fresh()) == RxResult::ACCEPTED);
  assert(link.controller.configuration.revision == 43 && link.controller.configuration.id_action == 1);
  assert(link.controller.configuration.usage == 0);
  config.revision = 0;
  assert(master_build_configuration(link.master, 0, config, link.frame, sizeof(link.frame)) == 0);
  config.revision = 44;
  config.usage = 3;
  assert(master_build_configuration(link.master, 0, config, link.frame, sizeof(link.frame)) == 0);

  Telemetry report;
  report.configuration_ack = 42;
  report.usage_state = 4;
  const size_t telemetry_len = controller_build_telemetry(link.controller, report, link.frame, sizeof(link.frame));
  assert(telemetry_len == kMinTelemetryFrameLen + 16);
  assert(master_receive(link.master, link.frame, telemetry_len, kControllerIp, link.now, fresh()) ==
         RxResult::ACCEPTED);
  const Telemetry* actual = master_telemetry(link.master, 0, link.now);
  assert(actual != nullptr && actual->configuration_ack == 42 && actual->usage_state == 4);
}

int main() {
  test_siphash_reference_vectors();
  test_pairing_code_normalization_and_key();
  test_id_format_and_parse();
  test_status_round_trip_and_tamper();
  test_command_round_trip();
  test_foreign_traffic_is_ignored();
  test_handshake_binds_both_sides();
  test_replays_within_a_session_are_rejected();
  test_old_master_sessions_never_replay();
  test_old_controller_sessions_never_replay();
  test_replay_during_handshake_only_delays_it();
  test_controller_restart_with_new_address_reconnects();
  test_wrong_code_reports_auth_failed();
  test_link_goes_stale_and_controller_times_out();
  test_stale_timestamps_do_not_revive_after_wrap();
  test_controller_ignores_commands_for_others();
  test_unpair_and_repair_reset_the_slot();
  test_discovery_lists_expires_and_renders();
  test_discovery_keeps_paired_controllers_within_budget();
  test_ipv4_text();
  test_golden_frames();
  test_telemetry_round_trip_and_unknowns();
  test_command_carries_the_fan_preset();
  test_flow_test_command_and_report();
  test_flow_test_request_stays_on_for_the_run();
  test_purge_command_and_report();
  test_attention_report();
  test_telemetry_only_from_the_bound_session();
  test_telemetry_json();
  test_startup_sound();
  test_on_off();
  test_button_reports();
  test_configuration_sync();
  return 0;
}
