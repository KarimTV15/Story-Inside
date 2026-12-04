"""BISR: unit tests for rom_check.py with synthetic data (no game data involved)."""
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rom_check  # noqa: E402

CONFIG = """rom_config: ../../../extract/eur/config.yaml
main_module:
  name: main
  object: ../../../build/eur/build/arm9.bin
  hash: fdf7767760fd7c9b
autoloads:
  - kind: Itcm
    name: itcm
    hash: 897ba0a3c3d44f95
  - kind: Dtcm
    name: dtcm
    hash: 823748b23ee28493
overlays:
  - id: 0
    name: ov000
    hash: 9b7125ec7980d6f9
"""


def make_header(game_code=b"CLJP", revision=0, used_size=0x10000, arm9_offset=0x4000, break_crc=False):
    h = bytearray(0x200)
    h[0:12] = b"MARIO&LUIGI3"
    h[0x0C:0x10] = game_code
    h[0x1E] = revision
    struct.pack_into("<I", h, 0x20, arm9_offset)
    struct.pack_into("<I", h, 0x80, used_size)
    crc = rom_check.crc16_modbus(h[0:0x15E]) ^ (1 if break_crc else 0)
    struct.pack_into("<H", h, 0x15E, crc)
    return bytes(h)


def write_rom(path, size, header, secure, pad=0xFF, used_size=0x10000):
    with open(path, "wb") as f:
        f.write(header)
        f.seek(0x4000)
        f.write(secure)
        f.seek(used_size)
        block = bytes([pad]) * (1 << 20)
        remaining = size - used_size
        while remaining > 0:
            n = min(remaining, len(block))
            f.write(block[:n])
            remaining -= n


class RomCheckTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_crc16_modbus_vector(self):
        self.assertEqual(rom_check.crc16_modbus(b"123456789"), 0x4B37)

    def test_secure_area_state(self):
        self.assertEqual(rom_check.secure_area_state(rom_check.SECURE_AREA_ID + bytes(0x7F8)), "decrypted")
        self.assertEqual(rom_check.secure_area_state(bytes(0x800)), "decrypted")   # zero-filled
        noisy = bytes((i * 37 + 11) % 255 + 1 for i in range(0x800))
        self.assertEqual(rom_check.secure_area_state(noisy), "encrypted")

    def test_module_hashes(self):
        m = rom_check.module_hashes(CONFIG)
        self.assertEqual(m, {"main": "fdf7767760fd7c9b", "itcm": "897ba0a3c3d44f95",
                             "dtcm": "823748b23ee28493", "ov000": "9b7125ec7980d6f9"})

    def test_real_config_lists_every_module(self):
        cfg = Path(__file__).resolve().parents[2] / "config" / "eur" / "arm9" / "config.yaml"
        if not cfg.exists():
            self.skipTest("config/eur not present")
        m = rom_check.module_hashes(cfg.read_text())
        self.assertIn("main", m)
        self.assertIn("itcm", m)
        self.assertIn("dtcm", m)
        self.assertEqual(len(m), cfg.read_text().count("hash:"))

    def test_compare_modules(self):
        exp = rom_check.module_hashes(CONFIG)
        self.assertEqual(rom_check.compare_modules(exp, dict(exp)), [])
        changed = dict(exp, ov000="0000000000000000")
        del changed["dtcm"]
        changed["ov999"] = "1"
        problems = rom_check.compare_modules(exp, changed)
        self.assertEqual(len(problems), 3)
        self.assertTrue(any(p.startswith("ov000: code differs") for p in problems))
        self.assertTrue(any(p.startswith("dtcm: missing") for p in problems))
        self.assertTrue(any(p.startswith("ov999: not part") for p in problems))

    def test_inspect_alternate_dump(self):
        rom = self.dir / "a.nds"
        noisy = bytes((i * 37 + 11) % 255 + 1 for i in range(0x800))
        write_rom(rom, rom_check.SUPPORTED_SIZE, make_header(), noisy, pad=0x00)
        info = rom_check.inspect_rom(rom, "0" * 40)
        self.assertFalse(info["reference"])
        self.assertEqual(info["secure_area"], "encrypted")
        self.assertEqual(info["padding"], "0x00")
        self.assertEqual(info["game_code"], "CLJP")

    def test_inspect_rejections(self):
        rom = self.dir / "b.nds"
        cases = [
            (make_header(game_code=b"ABCD"), rom_check.SUPPORTED_SIZE, "not Mario"),
            (make_header(game_code=b"CLJE"), rom_check.SUPPORTED_SIZE, "European"),
            (make_header(revision=1), rom_check.SUPPORTED_SIZE, "revision 1"),
            (make_header(break_crc=True), rom_check.SUPPORTED_SIZE, "checksum"),
            (make_header(), 0x20000, "Trimmed"),
        ]
        for header, size, text in cases:
            write_rom(rom, size, header, rom_check.SECURE_AREA_ID)
            with self.assertRaises(rom_check.RomCheckError) as cm:
                rom_check.inspect_rom(rom, "0" * 40)
            self.assertIn(text, str(cm.exception))
            self.assertEqual(cm.exception.code, rom_check.EXIT_WRONG_ROM)

    def test_arm7_bios_size(self):
        bios = self.dir / "biosnds7.rom"
        bios.write_bytes(bytes(100))
        with self.assertRaises(rom_check.RomCheckError) as cm:
            rom_check.check_arm7_bios(bios)
        self.assertEqual(cm.exception.code, rom_check.EXIT_NEEDS_BIOS)
        bios.write_bytes(bytes(rom_check.ARM7_BIOS_SIZE))
        self.assertEqual(rom_check.check_arm7_bios(bios), bios)
        with self.assertRaises(rom_check.RomCheckError):
            rom_check.check_arm7_bios(self.dir / "missing.rom")


class BuildInfoTests(unittest.TestCase):
    """bisr_build.json must name the ROM, or the launcher rejects the build (0.2.1 bug)."""

    def test_build_info_fields(self):
        import setup_game
        info = setup_game.build_info("0.2.2", "AB" * 20, "cd" * 32, "modules", 42)
        for key in ("format", "bisr", "profile", "rom_sha1", "exe", "exe_sha256", "extract",
                    "verification", "seconds"):
            self.assertIn(key, info)
        self.assertEqual(info["rom_sha1"], "AB" * 20)
        self.assertEqual(info["profile"], "eur")
        self.assertEqual(info["format"], 4)
        self.assertEqual(info["exe"], "build/pc/bis_pc.exe")


@unittest.skipIf(os.name == "nt", "uses a shell script as a stand-in for dsd")
class VerifyModulesTests(unittest.TestCase):
    """setup_game.verify_modules with a fake dsd that writes a chosen config."""

    def setUp(self):
        import setup_game  # noqa: F401  (imported here: it needs the sys.path entry above)
        self.setup_game = setup_game
        self.tmp = tempfile.TemporaryDirectory()
        self.work = Path(self.tmp.name)
        (self.work / "config" / "eur" / "arm9").mkdir(parents=True)
        (self.work / "config" / "eur" / "arm9" / "config.yaml").write_text(CONFIG)
        self.extract = self.work / "extract" / "eur"
        self.extract.mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def fake_dsd(self, config_text):
        src = self.work / "generated.yaml"
        src.write_text(config_text)
        dsd = self.work / "dsd"
        dsd.write_text('#!/bin/sh\n# args: init --rom-config X --output-path OUT --build-path B\n'
                       'mkdir -p "$5/arm9" && cp "%s" "$5/arm9/config.yaml"\n' % src)
        dsd.chmod(0o755)
        return dsd

    def test_all_modules_match(self):
        dsd = self.fake_dsd(CONFIG)
        self.assertEqual(self.setup_game.verify_modules(dsd, self.work, self.extract, "AB" * 20, None), "modules")
        self.assertEqual((self.extract / ".bisr-code-verified").read_text().strip(), "AB" * 20)
        self.assertFalse((self.work / "verify").exists())

    def test_mismatch_fails_with_exit_5(self):
        dsd = self.fake_dsd(CONFIG.replace("9b7125ec7980d6f9", "1111111111111111"))
        with self.assertRaises(SystemExit) as cm:
            self.setup_game.verify_modules(dsd, self.work, self.extract, "CD" * 20, None)
        self.assertEqual(cm.exception.code, rom_check.EXIT_CODE_MISMATCH)
        self.assertFalse((self.extract / ".bisr-code-verified").exists())


if __name__ == "__main__":
    unittest.main()
