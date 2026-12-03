"""The Python chill-link simulator and the C++ protocol header agree on the wire format.

Both implementations are checked against the same golden vectors as
tests/host/oq_chill_link_logic_test.cpp, so a drift in either side fails a test.
"""

from __future__ import annotations

import math
from pathlib import Path
import re
import unittest

from scripts import chill_link_sim as link

ROOT = Path(__file__).resolve().parents[2]
HEADER = (ROOT / "openquatt/includes/control/oq_chill_link_logic.h").read_text()
HOST_TEST = (ROOT / "tests/host/oq_chill_link_logic_test.cpp").read_text()

GOLDEN_KEY = (0xFC4012F9F8288E91, 0xAC44608019E4BAED)
GOLDEN_STATUS = (
    "4f51430101a0b1c2d3e4420403020107000000080706050d0c0b0a01057b000c4368696c6c207a6f6c64657205302e34"
    "2e318ed56a9e10227f0b"
)
GOLDEN_COMMAND = "4f51430102a0b1c2d3e4010403020107000000080706050d0c0b0aa0b1c2d3e4420101b4002d8867f8cb01f358"
CONTROLLER_ID = bytes([0xA0, 0xB1, 0xC2, 0xD3, 0xE4, 0x42])
MASTER_ID = bytes([0xA0, 0xB1, 0xC2, 0xD3, 0xE4, 0x01])


class ChillLinkProtocolTest(unittest.TestCase):
    def test_siphash_reference_vectors(self) -> None:
        key = (0x0706050403020100, 0x0F0E0D0C0B0A0908)
        self.assertEqual(link.siphash24(key, b""), 0x726FDB47DD0E0E31)
        self.assertEqual(link.siphash24(key, bytes(range(15))), 0xA129CA6149BE45E5)

    def test_golden_vectors_match_the_host_test(self) -> None:
        host_test = re.sub(r'"\s*"', "", HOST_TEST)  # join adjacent C++ string literals
        self.assertIn(GOLDEN_STATUS, host_test)
        self.assertIn(GOLDEN_COMMAND, host_test)
        self.assertIn(f"0x{GOLDEN_KEY[0]:016x}ULL", HOST_TEST)
        self.assertIn(f"0x{GOLDEN_KEY[1]:016x}ULL", HOST_TEST)

    def test_key_and_frames_match_golden_vectors(self) -> None:
        key = link.derive_key("7KQ2-M9XD-4TPA-W1HC")
        self.assertEqual(key, GOLDEN_KEY)
        self.assertEqual(link.derive_key("7kq2 m9xd 4tpa w1hc"), key)
        header = link.Header(link.FRAME_STATUS, CONTROLLER_ID, 0x01020304, 7, 0x05060708, 0x0A0B0C0D)
        status = link.Status(link.MODE_COOL, True, False, 12.3, "Chill zolder", "0.4.1")
        self.assertEqual(link.encode_status(header, status, key).hex(), GOLDEN_STATUS)
        header = link.Header(link.FRAME_COMMAND, MASTER_ID, 0x01020304, 7, 0x05060708, 0x0A0B0C0D)
        command = link.Command(CONTROLLER_ID, link.MODE_COOL, True, 18.0)
        self.assertEqual(link.encode_command(header, command, key).hex(), GOLDEN_COMMAND)

    def test_golden_frames_parse_and_verify(self) -> None:
        status_frame = bytes.fromhex(GOLDEN_STATUS)
        self.assertTrue(link.verify_tag(status_frame, GOLDEN_KEY))
        header = link.parse_header(status_frame)
        status = link.parse_status(status_frame)
        self.assertEqual((header.frame_type, header.sender, header.seq), (link.FRAME_STATUS, CONTROLLER_ID, 7))
        self.assertEqual((status.active_mode, status.flow_ok, status.fault), (link.MODE_COOL, True, False))
        self.assertAlmostEqual(status.water_out_c, 12.3, places=3)
        self.assertEqual((status.name, status.fw), ("Chill zolder", "0.4.1"))
        command = link.parse_command(bytes.fromhex(GOLDEN_COMMAND))
        self.assertEqual((command.target, command.mode, command.enable), (CONTROLLER_ID, link.MODE_COOL, True))
        self.assertAlmostEqual(command.setpoint_c, 18.0, places=3)
        tampered = bytearray(status_frame)
        tampered[29] ^= 0x01
        self.assertFalse(link.verify_tag(bytes(tampered), GOLDEN_KEY))

    def test_water_tank_state_round_trips(self) -> None:
        header = link.Header(link.FRAME_STATUS, CONTROLLER_ID, 1, 1, 0, 0)
        for tank in (link.TANK_OK, link.TANK_HALF, link.TANK_FULL, link.TANK_MISSING):
            status = link.Status(link.MODE_COOL, True, True, 12.3, "Chill", "1", tank)
            parsed = link.parse_status(link.encode_status(header, status, GOLDEN_KEY))
            self.assertEqual((parsed.tank, parsed.flow_ok, parsed.fault), (tank, True, True))
        # The golden frame reports no tank state, so older frames read as unknown.
        self.assertEqual(link.parse_status(bytes.fromhex(GOLDEN_STATUS)).tank, link.TANK_UNKNOWN)

    def test_running_flag_round_trips(self) -> None:
        header = link.Header(link.FRAME_STATUS, CONTROLLER_ID, 1, 1, 0, 0)
        status = link.Status(link.MODE_COOL, True, False, 21.0, "Chill", "1", link.TANK_HALF, True)
        parsed = link.parse_status(link.encode_status(header, status, GOLDEN_KEY))
        self.assertEqual((parsed.running, parsed.tank, parsed.flow_ok), (True, link.TANK_HALF, True))
        # Older frames carry no running bit and read as not running.
        self.assertFalse(link.parse_status(bytes.fromhex(GOLDEN_STATUS)).running)
        self.assertIn("WaterTank : uint8_t { UNKNOWN = 0, OK = 1, HALF = 2, FULL = 3, MISSING = 4 }", HEADER)

    def test_pairing_codes(self) -> None:
        self.assertEqual(link.generate_pairing_code(bytes.fromhex("00443214c74254b635cf")), "0123-4567-89AB-CDEF")
        generated = link.generate_pairing_code()
        self.assertRegex(generated, r"^[0-9A-HJKMNP-TV-Z]{4}(-[0-9A-HJKMNP-TV-Z]{4}){3}$")
        self.assertEqual(link.normalize_code("OIL0-abcd"), "0110ABCD")
        self.assertIsNone(link.normalize_code("short"))
        with self.assertRaises(ValueError):
            link.derive_key("1234567")

    def test_non_finite_setpoint_never_enables(self) -> None:
        header = link.Header(link.FRAME_COMMAND, MASTER_ID, 1, 1, 0, 0)
        frame = link.encode_command(header, link.Command(CONTROLLER_ID, link.MODE_COOL, True, math.nan), GOLDEN_KEY)
        command = link.parse_command(frame)
        self.assertEqual((command.mode, command.enable), (link.MODE_OFF, False))

    def test_session_binding_and_replay(self) -> None:
        sim = link.SimulatedController(CONTROLLER_ID, "7KQ2-M9XD-4TPA-W1HC", "Chill sim")
        master_nonce, master_session, seq = 0x11111111, link.Session(), 0

        def command(mode: int, setpoint: float, nonce: int | None = None) -> bytes:
            nonlocal seq
            seq += 1
            header = link.Header(link.FRAME_COMMAND, MASTER_ID, nonce or master_nonce, seq,
                                 master_session.challenge, master_session.echo)
            return link.encode_command(header, link.Command(CONTROLLER_ID, mode, True, setpoint), sim.key)

        # Handshake: each side binds the other's session once it echoes a fresh challenge.
        first = sim.status_frame(0.0)
        self.assertEqual(master_session.accept(link.parse_header(first), 0xA1), "learned")
        self.assertEqual(sim.receive(command(link.MODE_COOL, 18.0), 1.0), "learned")
        self.assertEqual(master_session.accept(link.parse_header(sim.status_frame(2.0)), 0xA2), "accepted")
        cool = command(link.MODE_COOL, 18.0)
        self.assertEqual(sim.receive(cool, 3.0), "accepted")
        self.assertEqual(sim.effective(3.0).mode, link.MODE_COOL)
        # Replays within the session are rejected.
        self.assertEqual(sim.receive(cool, 3.0), "rejected")
        self.assertEqual(master_session.accept(link.parse_header(first), 0xA3), "rejected")
        # Commands stop: the controller falls back to off.
        self.assertIsNone(sim.effective(3.0 + link.COMMAND_TIMEOUT_S + 0.1))
        # A wrong code never authenticates.
        other = link.SimulatedController(CONTROLLER_ID, "AAAA-BBBB-CCCC-DDDD", "Chill sim")
        self.assertEqual(other.receive(command(link.MODE_COOL, 18.0), 4.0), "auth_failed")

    def test_old_sessions_never_rebind(self) -> None:
        sim = link.SimulatedController(CONTROLLER_ID, "7KQ2-M9XD-4TPA-W1HC", "Chill sim")
        recorded = None
        for boot in range(1, 9):
            master_session, seq = link.Session(), 0

            def command(mode: int) -> bytes:
                nonlocal seq
                seq += 1
                header = link.Header(link.FRAME_COMMAND, MASTER_ID, boot, seq, master_session.challenge,
                                     master_session.echo)
                return link.encode_command(header, link.Command(CONTROLLER_ID, mode, True, 18.0), sim.key)

            master_session.accept(link.parse_header(sim.status_frame(0.0)), 0x100 + boot)
            sim.receive(command(link.MODE_OFF), 0.0)
            master_session.accept(link.parse_header(sim.status_frame(0.0)), 0x200 + boot)
            frame = command(link.MODE_COOL if boot == 1 else link.MODE_OFF)
            self.assertEqual(sim.receive(frame, 0.0), "accepted")
            recorded = recorded or frame
        for _ in range(10):
            self.assertNotEqual(sim.receive(recorded, 1.0), "accepted")
        self.assertIsNone(sim.effective(1.0))

    def test_header_documents_the_same_constants(self) -> None:
        for marker in (
            f"kDefaultPort = {link.DEFAULT_PORT};",
            f"kHeaderLen = {link.HEADER_LEN};",
            f"kMaxNameLen = {link.MAX_NAME_LEN};",
            f"kMaxFwLen = {link.MAX_FW_LEN};",
            f"kCommandTimeoutMs = {int(link.COMMAND_TIMEOUT_S * 1000)};",
        ):
            self.assertIn(marker, HEADER)


if __name__ == "__main__":
    unittest.main()
