#!/usr/bin/env python3
"""Write a path-to-SHA256 source/config manifest without user game data."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "installer/m18-source-manifest.json"
INCLUDE_SUFFIXES = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx",
    ".py", ".sh", ".cmake", ".md", ".json", ".ini", ".cfg", ".conf",
    ".toml", ".patch", ".txt",
}
EXCLUDED_PARTS = {
    ".git", "build", "games", "scratch", "saves", "savedata", "logs",
    "artifacts", "results", "__pycache__", ".pytest_cache", "generated",
}
EXPLICIT_NAMES = {"LICENSE", "COPYING", "COPYING.LGPLv2.1", "OFL.txt"}

files = {}
for path in sorted(ROOT.rglob("*")):
    if not path.is_file() or path.is_symlink() or path == OUTPUT:
        continue
    relative = path.relative_to(ROOT)
    if any(part in EXCLUDED_PARTS for part in relative.parts):
        continue
    if path.suffix.lower() not in INCLUDE_SUFFIXES and path.name not in EXPLICIT_NAMES:
        continue
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    files[relative.as_posix()] = digest
OUTPUT.write_text(json.dumps(files, indent=2, sort_keys=True) + "\n", encoding="utf-8")
print(f"wrote {len(files)} source/config/license hashes to {OUTPUT.relative_to(ROOT)}")
