#!/usr/bin/env python3
"""Start a local demo. Stop only the children launched by this invocation."""

import argparse
import os
import signal
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def stop(child):
    if child.poll() is None:
        child.terminate()
        try:
            child.wait(timeout=20)
        except subprocess.TimeoutExpired:
            print("Waiting for NetChess to finish saving…", file=sys.stderr)
            child.wait()


def interrupt(_signum, _frame):
    raise KeyboardInterrupt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--players", type=int, choices=range(1, 5), default=2)
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("Choose a port from 1 to 65535.")
    if not any(os.getenv(k) for k in ("DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM")):
        parser.error(
            "A graphical desktop or WSLg is needed. To run headless tests use make test."
        )
    engine = os.getenv("NETCHESS_STOCKFISH") or "/usr/games/stockfish"
    if not Path(engine).is_file() or not os.access(engine, os.X_OK):
        parser.error(
            "Install stockfish or set NETCHESS_STOCKFISH to its executable path."
        )
    signal.signal(signal.SIGTERM, interrupt)
    port = str(args.port)
    clients = []
    server = subprocess.Popen([str(ROOT / "server/server"), port], cwd=ROOT)
    try:
        for _ in range(150):
            time.sleep(0.05)
            if server.poll() is not None:
                raise SystemExit(
                    "Server could not start. Check the port and NETCHESS_DB."
                )
            try:
                with socket.create_connection(("127.0.0.1", args.port), timeout=0.2):
                    break
            except OSError:
                pass
        else:
            raise SystemExit("Server did not start in time.")
        if server.poll() is not None:
            raise SystemExit("The requested port is already in use.")
        cmd = [str(ROOT / "gui/build/arena"), "--port", port]
        for _ in range(args.players):
            clients.append(subprocess.Popen(cmd, cwd=ROOT))
        print(
            f"Started {args.players} windows. Close all windows or press Ctrl+C to stop.",
            flush=True,
        )
        while any(c.poll() is None for c in clients):
            if server.poll() is not None:
                raise SystemExit("Server stopped during the demo.")
            if any(c.poll() not in (None, 0) for c in clients):
                raise SystemExit(
                    "A client could not run. Check the Qt desktop configuration."
                )
            time.sleep(0.2)
        if any(c.returncode for c in clients):
            raise SystemExit("A client exited with an error.")
    except KeyboardInterrupt:
        pass
    finally:
        for child in clients:
            stop(child)
        stop(server)


if __name__ == "__main__":
    main()
