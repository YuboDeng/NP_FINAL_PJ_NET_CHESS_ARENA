#!/usr/bin/env python3
import os
import pathlib
import subprocess
import tempfile

from test_part3 import ROOT, server

with tempfile.TemporaryDirectory() as folder:
    with server(pathlib.Path(folder) / "gui.sqlite3") as (_, port):
        subprocess.run(
            [str(ROOT / "gui/build/test_gui"), str(port)],
            check=True,
            timeout=75,
            env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
        )
