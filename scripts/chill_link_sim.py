#!/usr/bin/env python3
"""Simulated Chill controller for the OpenQuatt chill-link protocol (version 1).

Runs a virtual controller on the local network so the Chill coordination can be
tested without hardware: it broadcasts status beacons (which also make it
discoverable), accepts authenticated commands from OpenQuatt and simulates a
water-out temperature that follows the commanded mode. It falls back to off when
commands stop, exactly like a real controller must.

The module doubles as an independent implementation of the frame contract in
openquatt/includes/control/oq_chill_link_logic.h; tests/python/test_chill_link_protocol.py
checks both against shared golden vectors. It speaks only the abstract
command/status contract, nothing Chill-hardware specific.

Example:
    python3 scripts/chill_link_sim.py --code 7KQ2-M9XD-4TPA-W1HC --name "Chill sim"
"""

from __future__ import annotations

import argparse
import math
import random
import secrets
import socket
import struct
import time
from dataclasses import dataclass, field

VERSION = 1
DEFAULT_PORT = 18530
FRAME_STATUS = 1
FRAME_COMMAND = 2
HEADER_LEN = 27
TAG_LEN = 8
MAX_NAME_LEN = 24
MAX_FW_LEN = 16
COMMAND_FRAME_LEN = HEADER_LEN + 10 + TAG_LEN
COMMAND_TIMEOUT_S = 30.0
STATUS_INTERVAL_S = 2.0
MODE_OFF, MODE_COOL, MODE_HEAT = 0, 1, 2
MODE_NAMES = {MODE_OFF: "off", MODE_COOL: "cool", MODE_HEAT: "heat"}
TANK_UNKNOWN, TANK_OK, TANK_HALF, TANK_FULL, TANK_MISSING = 0, 1, 2, 3, 4
TANK_STATES = {"unknown": TANK_UNKNOWN, "ok": TANK_OK, "half": TANK_HALF, "full": TANK_FULL, "missing": TANK_MISSING}
CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
MASK64 = (1 << 64) - 1


def _rotl(value: int, bits: int) -> int:
    return ((value << bits) | (value >> (64 - bits))) & MASK64


def siphash24(key: tuple[int, int], data: bytes) -> int:
    """SipHash-2-4 with a (k0, k1) key, returning the 64-bit tag."""
    k0, k1 = key
    v = [0x736F6D6570736575 ^ k0, 0x646F72616E646F6D ^ k1, 0x6C7967656E657261 ^ k0, 0x7465646279746573 ^ k1]

    def rounds(count: int) -> None:
        for _ in range(count):
            v[0] = (v[0] + v[1]) & MASK64
            v[1] = _rotl(v[1], 13) ^ v[0]
            v[0] = _rotl(v[0], 32)
            v[2] = (v[2] + v[3]) & MASK64
            v[3] = _rotl(v[3], 16) ^ v[2]
            v[0] = (v[0] + v[3]) & MASK64
            v[3] = _rotl(v[3], 21) ^ v[0]
            v[2] = (v[2] + v[1]) & MASK64
            v[1] = _rotl(v[1], 17) ^ v[2]
            v[2] = _rotl(v[2], 32)

    full = len(data) - len(data) % 8
    for offset in range(0, full, 8):
        m = int.from_bytes(data[offset:offset + 8], "little")
        v[3] ^= m
        rounds(2)
        v[0] ^= m
    last = ((len(data) & 0xFF) << 56) | int.from_bytes(data[full:], "little")
    v[3] ^= last
    rounds(2)
    v[0] ^= last
    v[2] ^= 0xFF
    rounds(4)
    return v[0] ^ v[1] ^ v[2] ^ v[3]


def normalize_code(code: str) -> str | None:
    """Alphanumerics, upper case, Crockford look-alikes folded; None when invalid."""
    out = []
    for ch in code.upper():
        if not (ch.isascii() and ch.isalnum()):
            continue
        out.append({"O": "0", "I": "1", "L": "1"}.get(ch, ch))
        if len(out) > 32:
            return None
    return "".join(out) if len(out) >= 8 else None


def derive_key(code: str) -> tuple[int, int]:
    normalized = normalize_code(code)
    if normalized is None:
        raise ValueError("pairing code needs 8 to 32 letters or digits")

    def label_key(which: str) -> tuple[int, int]:
        label = f"OQChillLink-KDF{which}".encode()
        return int.from_bytes(label[:8], "little"), int.from_bytes(label[8:], "little")

    data = normalized.encode()
    return siphash24(label_key("1"), data), siphash24(label_key("2"), data)


def generate_pairing_code(random_bytes: bytes | None = None) -> str:
    bits = int.from_bytes(random_bytes or secrets.token_bytes(10), "big")
    symbols = [CODE_ALPHABET[(bits >> (75 - 5 * i)) & 0x1F] for i in range(16)]
    return "-".join("".join(symbols[i:i + 4]) for i in range(0, 16, 4))


def _deci(celsius: float) -> int:
    if not math.isfinite(celsius):
        return 0
    deci = max(-32000.0, min(32000.0, celsius * 10.0))
    return int(math.copysign(math.floor(abs(deci) + 0.5), deci))


def _printable(text: str, limit: int) -> bytes:
    raw = text.encode("ascii", "replace")[:limit]
    return bytes(b if 0x20 <= b <= 0x7E else ord("?") for b in raw)


@dataclass
class Header:
    frame_type: int
    sender: bytes
    nonce: int
    seq: int
    challenge: int
    echo: int


@dataclass
class Status:
    active_mode: int = MODE_OFF
    flow_ok: bool = False
    fault: bool = False
    water_out_c: float = math.nan
    name: str = ""
    fw: str = ""
    tank: int = TANK_UNKNOWN
    running: bool = False  # compressor on: the unit moves heat into or out of the loop


@dataclass
class Command:
    target: bytes
    mode: int = MODE_OFF
    enable: bool = False
    setpoint_c: float = math.nan


def _header_bytes(h: Header, frame_type: int) -> bytes:
    return b"OQC" + bytes([VERSION, frame_type]) + h.sender + struct.pack("<IIII", h.nonce, h.seq, h.challenge, h.echo)


def _tagged(body: bytes, key: tuple[int, int]) -> bytes:
    return body + siphash24(key, body).to_bytes(8, "little")


def encode_status(h: Header, s: Status, key: tuple[int, int]) -> bytes:
    water_valid = math.isfinite(s.water_out_c)
    tank = s.tank if 0 <= s.tank <= TANK_MISSING else TANK_UNKNOWN
    flags = (1 if s.flow_ok else 0) | (2 if s.fault else 0) | (4 if water_valid else 0) | (tank << 3)
    flags |= 0x40 if s.running else 0
    name = _printable(s.name, MAX_NAME_LEN)
    fw = _printable(s.fw, MAX_FW_LEN)
    body = (_header_bytes(h, FRAME_STATUS) + bytes([s.active_mode, flags])
            + struct.pack("<h", _deci(s.water_out_c) if water_valid else 0)
            + bytes([len(name)]) + name + bytes([len(fw)]) + fw)
    return _tagged(body, key)


def encode_command(h: Header, c: Command, key: tuple[int, int]) -> bytes:
    enable = c.enable and c.mode != MODE_OFF and math.isfinite(c.setpoint_c)
    body = (_header_bytes(h, FRAME_COMMAND) + c.target + bytes([c.mode if enable else MODE_OFF, 1 if enable else 0])
            + struct.pack("<h", _deci(c.setpoint_c) if enable else 0))
    return _tagged(body, key)


def parse_header(frame: bytes) -> Header | None:
    if len(frame) < HEADER_LEN + TAG_LEN or frame[:3] != b"OQC" or frame[3] != VERSION:
        return None
    if frame[4] not in (FRAME_STATUS, FRAME_COMMAND):
        return None
    nonce, seq, challenge, echo = struct.unpack_from("<IIII", frame, 11)
    return Header(frame[4], bytes(frame[5:11]), nonce, seq, challenge, echo)


def verify_tag(frame: bytes, key: tuple[int, int]) -> bool:
    return len(frame) >= HEADER_LEN + TAG_LEN and siphash24(key, frame[:-TAG_LEN]).to_bytes(8, "little") == frame[-TAG_LEN:]


def parse_status(frame: bytes) -> Status | None:
    p = HEADER_LEN
    try:
        mode, flags = frame[p], frame[p + 1]
        (water,) = struct.unpack_from("<h", frame, p + 2)
        name_len = frame[p + 4]
        name = frame[p + 5:p + 5 + name_len]
        fw_len = frame[p + 5 + name_len]
        fw = frame[p + 6 + name_len:p + 6 + name_len + fw_len]
    except (IndexError, struct.error):
        return None
    if mode > 2 or name_len > MAX_NAME_LEN or fw_len > MAX_FW_LEN:
        return None
    if p + 6 + name_len + fw_len + TAG_LEN != len(frame):
        return None
    text = lambda raw: "".join(chr(b) if 0x20 <= b <= 0x7E else "?" for b in raw)  # noqa: E731
    tank = (flags >> 3) & 7
    return Status(mode, bool(flags & 1), bool(flags & 2), water / 10.0 if flags & 4 else math.nan, text(name), text(fw),
                  tank if tank <= TANK_MISSING else TANK_UNKNOWN, bool(flags & 0x40))


def parse_command(frame: bytes) -> Command | None:
    if len(frame) != COMMAND_FRAME_LEN or frame[HEADER_LEN + 6] > 2:
        return None
    mode, flags = frame[HEADER_LEN + 6], frame[HEADER_LEN + 7]
    enable = bool(flags & 1) and mode != MODE_OFF
    (setpoint,) = struct.unpack_from("<h", frame, HEADER_LEN + 8)
    return Command(bytes(frame[HEADER_LEN:HEADER_LEN + 6]), mode if enable else MODE_OFF, enable,
                   setpoint / 10.0 if enable else math.nan)


@dataclass
class Session:
    """Bind a peer session only after it echoes a fresh challenge; then require new sequence numbers."""

    nonce: int = 0
    last_seq: int = 0
    pending: int = 0
    challenge: int = 0
    echo: int = 0

    def accept(self, h: Header, fresh_challenge: int) -> str:
        if h.nonce == 0:
            return "rejected"
        if self.nonce and h.nonce == self.nonce:
            if h.seq <= self.last_seq:
                return "rejected"
            self.last_seq, self.echo = h.seq, h.challenge
            return "accepted"
        if h.nonce == self.pending and self.challenge and h.echo == self.challenge:
            self.nonce, self.last_seq, self.pending, self.echo = h.nonce, h.seq, 0, h.challenge
            return "accepted"
        if h.nonce != self.pending:
            self.pending, self.challenge = h.nonce, fresh_challenge or 1
        self.echo = h.challenge
        return "learned"


class SimulatedController:
    def __init__(self, controller_id: bytes, code: str, name: str, fw: str = "sim-1") -> None:
        self.id = controller_id
        self.key = derive_key(code)
        self.name = name
        self.fw = fw
        self.nonce = random.randint(1, 0xFFFFFFFF)
        self.seq = 0
        self.session = Session()
        self.command: Command | None = None
        self.command_at = 0.0
        self.water = 20.0
        self.fault = False
        self.flow_ok = True
        self.tank = TANK_OK
        self.room_demand = True  # the Chill's own thermostat wants to run

    def effective(self, now: float) -> Command | None:
        if self.command is None or not self.command.enable or now - self.command_at > COMMAND_TIMEOUT_S:
            return None
        return self.command

    def receive(self, frame: bytes, now: float) -> str:
        h = parse_header(frame)
        if h is None or h.frame_type != FRAME_COMMAND:
            return "ignored"
        cmd = parse_command(frame)
        if cmd is None:
            return "malformed"
        if cmd.target != self.id:
            return "ignored"
        if not verify_tag(frame, self.key):
            return "auth_failed"
        verdict = self.session.accept(h, random.randint(1, 0xFFFFFFFF))
        if verdict == "accepted":
            self.command, self.command_at = cmd, now
        return verdict

    def status_frame(self, now: float) -> bytes:
        cmd = self.effective(now)
        mode = cmd.mode if cmd else MODE_OFF
        # Like a real Chill: its compressor runs while commanded and its room asks for it.
        # Cooling rejects heat into the loop (water rises), heating extracts it (water falls).
        running = mode != MODE_OFF and self.room_demand and not self.fault
        target = {MODE_COOL: 40.0, MODE_HEAT: 10.0}.get(mode, 20.0) if running else 20.0
        self.water += (target - self.water) * 0.1
        self.seq += 1
        h = Header(FRAME_STATUS, self.id, self.nonce, self.seq, self.session.challenge, self.session.echo)
        # Its own pump only runs while the unit is active.
        status = Status(mode, mode != MODE_OFF and self.flow_ok, self.fault, self.water, self.name, self.fw, self.tank,
                        running)
        return encode_status(h, status, self.key)


def _parse_id(text: str) -> bytes:
    digits = text.replace(":", "").replace("-", "")
    raw = bytes.fromhex(digits)
    if len(raw) != 6 or raw == bytes(6):
        raise argparse.ArgumentTypeError("controller id needs 12 hex digits")
    return raw


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--code", help="pairing code (default: generate one)")
    parser.add_argument("--name", default="Chill sim")
    parser.add_argument("--id", type=_parse_id, default=None, help="controller id, 12 hex digits")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--fault", action="store_true", help="report a fault")
    parser.add_argument("--no-flow", action="store_true", help="report no water flow")
    parser.add_argument("--room-satisfied", action="store_true", help="the Chill's own room needs nothing (idle)")
    parser.add_argument("--tank", choices=sorted(TANK_STATES), default="ok", help="condensate water tank state")
    parser.add_argument("--duration", type=float, default=0.0, help="stop after N seconds (0 = run forever)")
    args = parser.parse_args()

    code = args.code or generate_pairing_code()
    controller_id = args.id or bytes([0x02]) + secrets.token_bytes(5)
    sim = SimulatedController(controller_id, code, args.name)
    sim.fault, sim.flow_ok, sim.tank = args.fault, not args.no_flow, TANK_STATES[args.tank]
    sim.room_demand = not args.room_satisfied
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind(("", args.port))
    sock.settimeout(0.2)
    print(f"id {controller_id.hex()}  name {args.name!r}  pairing code {code}  port {args.port}", flush=True)

    started = next_status = time.monotonic()
    last_mode = None
    while not args.duration or time.monotonic() - started < args.duration:
        now = time.monotonic()
        if now >= next_status:
            sock.sendto(sim.status_frame(now), ("255.255.255.255", args.port))
            next_status = now + STATUS_INTERVAL_S
            cmd = sim.effective(now)
            mode = (MODE_NAMES[cmd.mode], cmd.setpoint_c) if cmd else ("off", None)
            if mode != last_mode:
                print(f"{time.strftime('%H:%M:%S')} mode {mode[0]}" + (f" setpoint {mode[1]:.1f}" if mode[1] else ""),
                      flush=True)
                last_mode = mode
        try:
            frame, (address, _port) = sock.recvfrom(256)
        except socket.timeout:
            continue
        verdict = sim.receive(frame, time.monotonic())
        if verdict not in ("ignored",):
            print(f"{time.strftime('%H:%M:%S')} command from {address}: {verdict}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
