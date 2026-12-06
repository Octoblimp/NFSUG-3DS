#!/usr/bin/env python3
"""NFSUG-3DS Mod Packer (TASKS.md #9): turns a PC mod into the 3DS port's files, in
<GameDir>/mods/<name>. Double-click on Windows, or `python tools/nfsug_mods.pyw`. Without a
window: `python tools/stage.py --mod <folder>`."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nfsug_gui  # noqa: E402

nfsug_gui.main("mods")
