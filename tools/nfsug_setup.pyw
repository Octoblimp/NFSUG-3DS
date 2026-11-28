#!/usr/bin/env python3
"""NFSUG-3DS Data Setup (TASKS.md #9): makes the port's game data folder from an NFSU PC
install. Double-click on Windows, or `python tools/nfsug_setup.pyw`. Without a window:
`python tools/stage.py`."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nfsug_gui  # noqa: E402

nfsug_gui.main()
