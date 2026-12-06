"""BISR 0.3.2: checks the diagnostic files a ROM-free harness run wrote (port_whole_app).

Every structured log starts with the version header and ends with its summary footer, event
lines have the documented format with rising SEQ numbers, the summary has every section, and no
file contains the home folder or user name of the machine. Usage: check_diag_logs.py <logs dir>"""
import os
import re
import sys
from pathlib import Path

FILES = ["game.log", "save.log", "battle.log", "hardware.log", "graphics.log", "audio.log", "performance.log"]
EVENT = re.compile(r"^\[(\d{6})\.(\d{6})\]\[SEQ:(\d{8,})\]\[T:([0-9]{2}|--|aux)\]\[(SYSTEM|ARM9|ARM7)\]"
                   r"\[([A-Z0-9]+)\]\[(TRACE|DEBUG|INFO|WARN|ERROR|CRITICAL)\] [A-Z][A-Z0-9_]+( |$)")
SECTIONS = ["SAVE", "BATTLE", "HARDWARE", "GRAPHICS", "AUDIO", "PERFORMANCE", "WARNINGS", "FINAL STATUS"]


def main():
    d = Path(sys.argv[1])
    errors = []
    private = [p for p in (os.environ.get("HOME"), os.environ.get("USERPROFILE")) if p and len(p) >= 4]
    for name in FILES:
        p = d / name
        if not p.exists():
            errors.append(f"{name} missing")
            continue
        text = p.read_text(encoding="utf-8", errors="replace")
        lines = text.splitlines()
        if not lines or not lines[0].startswith("# BISR 0.3.2"):
            errors.append(f"{name}: no version header")
        if f"# ==== end of {name}:" not in text:
            errors.append(f"{name}: no footer (shutdown did not flush it)")
        last = 0
        for line in lines:
            if line.startswith("["):
                m = EVENT.match(line)
                if not m:
                    errors.append(f"{name}: bad event line: {line[:100]}")
                    continue
                seq = int(m.group(3))
                if seq <= last:
                    errors.append(f"{name}: SEQ not rising at {seq}")
                last = seq
        for priv in private:
            if priv in text:
                errors.append(f"{name}: contains the home folder")
    summary = d / "diagnostic_summary.txt"
    if not summary.exists():
        errors.append("diagnostic_summary.txt missing")
    else:
        s = summary.read_text(encoding="utf-8")
        for sec in SECTIONS:
            if f"\n{sec}\n" not in s:
                errors.append(f"summary: section {sec} missing")
        if "Final stage:" not in s or "Log level: DETAILED" not in s:
            errors.append("summary: final stage or log level missing")
    hw = (d / "hardware.log").read_text(encoding="utf-8") if (d / "hardware.log").exists() else ""
    if "VBlanks:" not in hw:
        errors.append("hardware.log: no hardware summary in the footer")
    for e in errors:
        print("FAIL", e)
    print("check_diag_logs:", "FAILED" if errors else "all checks passed")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
