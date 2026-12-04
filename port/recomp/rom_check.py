"""BISR: checks that a ROM is a usable dump of a supported release (no window, no downloads).

Supported releases (BISR 0.2.8; see RELEASES below):

  * Europe, game code CLJP, revision 0, SHA-1 5F35BFBF79A0947740795DD770D99E8EEA3AC85E:
    the dump the recompiler configuration config/eur was made from (bis-recomp), built and
    played by the BISR owner.
  * USA, game code CLJE, SHA-1 099B07D55C43601C4866D475032AB9431356CC5D: the dump the USA
    decompilation project (istornz/bowsers-inside-story-decomp, CC0-1.0) checks its
    configuration against; config/usa is derived from it (scripts/make_region_config.py).
    Its revision and file size are not published, so they are not pinned; any other dump is
    accepted only after the module-by-module code check below. UNTESTED IN GAME.

Other dumps of the same cartridge can have a different SHA-1 without containing different
game code, e.g. because:

  * the ARM9 secure area (the first 16 KiB of the ARM9 program) is stored encrypted, as on the
    cartridge, instead of decrypted, or
  * the unused space after the game data is filled with 0x00 instead of 0xFF.

A SHA-1 mismatch alone therefore says "different file", not "different game code". This module
does not skip the check. A dump with a different SHA-1 is only accepted after the game code
itself has been compared:

  1. header check: the game code of a supported release, header checksum, and the release's
     revision and size where they are known (else: rejected),
  2. dsd extracts the ROM (an encrypted secure area needs the player's own ARM7 BIOS),
  3. dsd init analyses the extracted code and computes the same per-module hash
     (64-bit fxhash of each module's code) that is stored in config/<release>/arm9/config.yaml,
  4. every module (main, ITCM, DTCM, every overlay) must match; otherwise the build stops
     and names the modules that differ. A matching header alone is never enough.
"""
import re
import struct
from collections import namedtuple
from pathlib import Path

# id: config/extract folder name; revision/size None = not known, not pinned (code check decides)
Release = namedtuple("Release", "id name game_code sha1 revision size tested")
RELEASES = {
    "eur": Release("eur", "Europe", "CLJP", "5F35BFBF79A0947740795DD770D99E8EEA3AC85E", 0, 134217728, True),
    "usa": Release("usa", "USA", "CLJE", "099B07D55C43601C4866D475032AB9431356CC5D", None, None, False),
}
# releases that exist but have no configuration (identified, not supported)
UNSUPPORTED_RELEASES = {"CLJJ": "Japan", "CLJK": "Korea"}

# BISR <= 0.2.7 names (Europe), kept for callers and tests
SUPPORTED_SHA1 = RELEASES["eur"].sha1
SUPPORTED_GAME_CODE = RELEASES["eur"].game_code
SUPPORTED_REVISION = RELEASES["eur"].revision
SUPPORTED_SIZE = RELEASES["eur"].size


def release_for_code(game_code):
    for r in RELEASES.values():
        if r.game_code == game_code:
            return r
    return None


# ds-rom: a decrypted secure area starts with this marker; an encrypted one has few zero bytes
SECURE_AREA_ID = bytes([0xFF, 0xDE, 0xFF, 0xE7, 0xFF, 0xDE, 0xFF, 0xE7])
SECURE_AREA_UNENCRYPTED_THRESHOLD = 100   # same rule as ds-rom 0.8 (Arm9::is_encrypted)

ARM7_BIOS_SIZE = 16384

# exit codes of setup_game.py
EXIT_WRONG_ROM = 3
EXIT_NEEDS_BIOS = 4
EXIT_CODE_MISMATCH = 5


class RomCheckError(Exception):
    def __init__(self, message, code=EXIT_WRONG_ROM):
        super().__init__(message)
        self.code = code


def crc16_modbus(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def read_header(data):
    """Parses the fields of a 0x200-byte cartridge header that the check needs."""
    if len(data) < 0x160:
        raise RomCheckError("Not a Nintendo DS ROM: the file is too short.")
    crc_ok = crc16_modbus(data[0:0x15E]) == struct.unpack_from("<H", data, 0x15E)[0]
    return {
        "title": data[0:12].rstrip(b"\0").decode("ascii", "replace"),
        "game_code": data[0x0C:0x10].decode("ascii", "replace"),
        "revision": data[0x1E],
        "arm9_offset": struct.unpack_from("<I", data, 0x20)[0],
        "used_size": struct.unpack_from("<I", data, 0x80)[0],
        "header_crc_ok": crc_ok,
    }


def secure_area_state(arm9_start):
    """'decrypted' or 'encrypted' for the first 0x800 bytes of the ARM9 program (ds-rom rule)."""
    if len(arm9_start) >= 8 and arm9_start[0:8] == SECURE_AREA_ID:
        return "decrypted"
    if len(arm9_start) >= 0x800:
        zeros = arm9_start[0:0x800].count(0)
        return "encrypted" if zeros < SECURE_AREA_UNENCRYPTED_THRESHOLD else "decrypted"
    return "encrypted"


def padding_state(f, used_size, file_size):
    """'0xFF', '0x00', 'mixed' or 'none' for the bytes after the used ROM area."""
    if used_size >= file_size:
        return "none"
    f.seek(used_size)
    seen = set()
    while len(seen) < 2:
        block = f.read(1 << 20)
        if not block:
            break
        if block.count(0xFF) == len(block):
            seen.add(0xFF)
        elif block.count(0) == len(block):
            seen.add(0)
        else:
            return "mixed"
    if seen == {0xFF}:
        return "0xFF"
    if seen == {0}:
        return "0x00"
    return "mixed"


def inspect_rom(path, sha1):
    """Reads the ROM (never writes it). Returns a dict describing it ("region": the release's
    id, "reference": SHA-1 equals the release's reference dump); raises RomCheckError when the
    file is not a supported release at all."""
    path = Path(path)
    size = path.stat().st_size
    with open(path, "rb") as f:
        head = f.read(0x200)
        h = read_header(head)
        f.seek(h["arm9_offset"])
        arm9_start = f.read(0x800)
        info = dict(h, size=size, sha1=sha1, secure_area=secure_area_state(arm9_start),
                    padding=padding_state(f, h["used_size"], size))
    if not h["header_crc_ok"]:
        raise RomCheckError("Not a valid Nintendo DS ROM: the cartridge header checksum is wrong.")
    if not h["game_code"].startswith("CLJ"):
        raise RomCheckError(f"This is not Mario & Luigi: Bowser's Inside Story (game code {h['game_code']}).")
    rel = release_for_code(h["game_code"])
    if rel is None:
        where = UNSUPPORTED_RELEASES.get(h["game_code"])
        supported = ", ".join(f"{r.name} ({r.game_code})" for r in RELEASES.values())
        what = f"the {where} release" if where else "an unknown release"
        raise RomCheckError(f"Bowser's Inside Story, game code {h['game_code']} ({what}): BISR can only build "
                            f"{supported} so far.")
    if rel.revision is not None and h["revision"] != rel.revision:
        raise RomCheckError(f"{rel.name} ({rel.game_code}) revision {h['revision']}: BISR can only build "
                            f"revision {rel.revision}.")
    if rel.size is not None and size != rel.size:
        raise RomCheckError(f"The file is {size} bytes; a complete dump is {rel.size} bytes. "
                            f"Trimmed or padded ROMs cannot be used; use an untrimmed dump.")
    if size < h["used_size"]:
        raise RomCheckError(f"The file is {size} bytes, but its header says the game data takes "
                            f"{h['used_size']} bytes: the dump is incomplete or damaged.")
    info["region"] = rel.id
    info["release"] = rel.name
    info["reference"] = sha1 == rel.sha1
    return info


def describe(info):
    return (f"{info.get('release', '?')}, game code {info['game_code']}, revision {info['revision']}, {info['size']} bytes, "
            f"secure area {info['secure_area']}, padding {info['padding']}")


def check_arm7_bios(path):
    """The player's own ARM7 BIOS dump, needed only to decrypt an encrypted secure area.
    BISR never ships, copies or uploads it."""
    p = Path(path)
    if not p.is_file():
        raise RomCheckError(f"ARM7 BIOS not found: {p}", EXIT_NEEDS_BIOS)
    if p.stat().st_size != ARM7_BIOS_SIZE:
        raise RomCheckError(f"{p.name} is {p.stat().st_size} bytes; an ARM7 BIOS dump is exactly "
                            f"{ARM7_BIOS_SIZE} bytes (16 KiB).", EXIT_NEEDS_BIOS)
    return p


_MODULE_RE = re.compile(r"^\s*(?:-\s+)?(name|hash|id|kind):\s*(\S+)\s*$")


def module_hashes(config_text):
    """{module name: hash} from a dsd arm9/config.yaml (main_module, autoloads, overlays)."""
    result = {}
    name = None
    for line in config_text.splitlines():
        m = _MODULE_RE.match(line)
        if not m:
            continue
        key, value = m.groups()
        if key == "name":
            name = value
        elif key == "hash" and name is not None:
            if name in result:
                raise ValueError(f"module {name} appears twice")
            result[name] = value.strip('"\'').lower()   # BISR 0.2.8: YAML quotes all-digit hashes
            name = None
    return result


def compare_modules(expected, actual):
    """Returns a list of problems (empty = every module of the supported version matches)."""
    problems = []
    for name, h in expected.items():
        got = actual.get(name)
        if got is None:
            problems.append(f"{name}: missing in this ROM")
        elif got != h:
            problems.append(f"{name}: code differs (hash {got}, expected {h})")
    for name in actual:
        if name not in expected:
            problems.append(f"{name}: not part of the supported version")
    return problems
