#!/usr/bin/env python3
"""Thin wrapper delegating to shift-engine/tools/re/runtime-parity-analyzer.py with --game fm3."""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

TARGET = Path(r"C:\Users\neri\code\shift-engine\tools\re\runtime-parity-analyzer.py")


def main() -> int:
    args = list(sys.argv[1:])
    if "--game" not in args:
        args = ["--game", "fm3", *args]
    return subprocess.call([sys.executable, str(TARGET), *args], env=os.environ.copy())


if __name__ == "__main__":
    raise SystemExit(main())
