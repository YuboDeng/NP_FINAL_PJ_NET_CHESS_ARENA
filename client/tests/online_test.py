#!/usr/bin/env python3
"""End-to-end test: runs several ./client processes against a running server.

usage: (server running)  python3 tests/online_test.py [--port 8080] [--skip-bot]
Covers: login, room create/join, seats, spectator, premove, sync, checkmate,
chat, replay, Stockfish analysis, training game against the server's Stockfish
(hint, evaluation, undo, post-game analysis), bot vs bot via matchmaking, reconnect.
"""
import argparse
import os
import queue
import random
import re
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CLIENT = os.path.join(HERE, "..", "client")
TAG = str(random.randint(1000, 9999))


class Cli:
    def __init__(self, name, port):
        self.name = name + TAG
        self.p = subprocess.Popen(
            [CLIENT, "--port", str(port), "--name", self.name, "--no-board", "--stay"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, bufsize=1)
        self.q = queue.Queue()
        self.log = []
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        for line in self.p.stdout:
            self.log.append(line.rstrip("\n"))
            self.q.put(line.rstrip("\n"))

    def cmd(self, s):
        self.p.stdin.write(s + "\n")
        self.p.stdin.flush()

    def expect(self, pattern, timeout=10.0):
        deadline = time.time() + timeout
        rx = re.compile(pattern)
        while True:
            left = deadline - time.time()
            if left <= 0:
                tail = "\n    ".join(self.log[-15:])
                raise AssertionError(f"{self.name}: timeout waiting for /{pattern}/\n    {tail}")
            try:
                line = self.q.get(timeout=left)
            except queue.Empty:
                continue
            m = rx.search(line)
            if m:
                return m

    def close(self):
        try:
            self.cmd("quit")
            self.p.wait(timeout=3)
        except Exception:
            self.p.kill()


passed = 0


def ok(msg):
    global passed
    passed += 1
    print("PASS", msg)


def room_game(port):
    a, b, c = Cli("alice", port), Cli("bob", port), Cli("carol", port)
    try:
        for x in (a, b, c):
            x.expect(r"logged in, pid=\d+")
        ok("three clients logged in")

        a.cmd("create e2e 5 casual")
        rid = a.expect(r"\* room (\d+) 'e2e'").group(1)
        b.cmd(f"join {rid}")
        b.expect(rf"\* room {rid} ")
        c.cmd(f"watch {rid}")
        c.expect(rf"\* room {rid} ")
        ok(f"room {rid} created, bob joined, carol watching")

        a.cmd("seat")
        b.cmd("seat")
        time.sleep(0.5)
        a.cmd("ready")
        b.cmd("ready")
        for x in (a, b, c):
            x.expect(r"game started, gid=(\d+)")
        ok("game started (players and spectator notified)")

        time.sleep(0.5)
        a.cmd("board")
        role = a.expect(r"you: (white|black)").group(1)
        white, black = (a, b) if role == "white" else (b, a)
        c.cmd("board")
        c.expect(r"you: spectator")
        ok(f"{white.name} is white, carol is spectator")

        # black queues a premove before white moves; it must fire on white's move
        black.cmd("e7e5")
        black.expect(r"premove set: e7e5")
        white.cmd("f2f3")
        black.expect(r"premove e7e5 sent")
        for x in (white, black, c):
            x.expect(r"move e5 \(e7e5\)")
        ok("premove converted to a move, all three boards in sync")

        # illegal and out-of-turn input is rejected locally
        black.cmd("e5e4")
        black.expect(r"cannot premove|premove set")
        black.cmd("premove off")
        c.cmd("e2e4")
        c.expect(r"not a player|no running game|cannot premove")
        ok("spectator cannot move")

        white.cmd("chat gl hf")
        c.expect(r"\[chat\] .*: gl hf")
        ok("chat reaches spectator")

        white.cmd("hint")
        white.expect(r"only available in assisted training")
        ok("no hints in a game against a person")

        white.cmd("g2g4")
        black.expect(r"move g4")
        black.cmd("d8h4")
        for x in (white, black, c):
            x.expect(r"over: black_win \(checkmate\)")
        ok("fool's mate: game over seen by everyone")

        c.cmd("replay last")
        c.expect(r"replay ply 4/4  last Qh4#")
        c.cmd("replay 2")
        c.expect(r"replay ply 2/4  last e5")
        ok("spectator replay from move list")

        c.cmd("analyze 8")
        c.expect(r"analysis done", timeout=30)
        c.expect(r"g4 .*blunder")
        ok("Stockfish post-game analysis flags 2.g4 as blunder")
    finally:
        for x in (a, b, c):
            x.close()


def bot_match(port):
    d, e = Cli("botd", port), Cli("bote", port)
    try:
        for x in (d, e):
            x.expect(r"logged in")
        d.cmd("bot 2")
        e.cmd("bot 2")
        d.cmd("quick 1")
        e.cmd("quick 1")
        for x in (d, e):
            x.expect(r"game started", timeout=15)
        ok("matchmaking paired the two bots")
        r1 = d.expect(r"over: (\w+) \((\w+)\)", timeout=200)
        e.expect(r"over: ", timeout=10)
        ok(f"bot vs bot finished: {r1.group(1)} by {r1.group(2)}")
    finally:
        d.close()
        e.close()


def training(port):
    t = Cli("train", port)
    try:
        t.expect(r"logged in")
        t.cmd("train 2 white assisted 0")
        t.expect(r"training game against the server's Stockfish started")
        t.cmd("e2e4")
        t.expect(r"move e4")
        t.expect(r"move \S+ \((?!e2e4)[a-h][1-8][a-h][1-8]", timeout=10)
        ok("server Stockfish answered in a training game")
        t.cmd("hint")
        t.expect(r"hint: \S+ \([a-h][1-8][a-h][1-8][qrbn]?\)  eval \S+ \[server\]", timeout=10)
        t.cmd("eval")
        t.expect(r"eval \S+ \(depth \d+\) \[server\]", timeout=10)
        ok("hint and evaluation from the server")
        t.cmd("undo")
        t.expect(r"move undone")
        t.expect(r"history: 0 plies")
        ok("undo back to the start position")
        t.cmd("d2d4")
        t.expect(r"move d4")
        t.expect(r"move \S+ \((?!d2d4)[a-h][1-8][a-h][1-8]", timeout=10)
        t.cmd("resign")
        t.expect(r"over: black_win \(resignation\)")
        t.cmd("analyze")
        t.expect(r"server analysis of 2 plies")
        t.expect(r"analysis done", timeout=20)
        ok("post-game analysis by the server")
    finally:
        t.close()


def reconnect(port):
    f = Cli("recon", port)
    try:
        pid = f.expect(r"logged in, pid=(\d+)").group(1)
        f.cmd("drop")
        f.expect(r"disconnected: dropped by user")
        f.expect(r"reconnecting \(attempt 1\)", timeout=5)
        f.expect(r"connected to", timeout=5)
        got = f.expect(r"session resumed, pid=(\d+)", timeout=5).group(1)
        assert got == pid, f"resumed as pid {got}, expected {pid}"
        ok("auto reconnect resumes the same session (pid kept)")
        f.cmd("players")
        f.expect(r"player " + pid + r"  recon\S*  lobby  \(you\)")
        ok("list_players shows this client")
    finally:
        f.close()


def heartbeat(port):
    f = Cli("idle", port)
    try:
        pid = f.expect(r"logged in, pid=(\d+)").group(1)
        time.sleep(35)  # the server drops connections silent for 30 s
        f.cmd("players")
        f.expect(r"player " + pid + r"  idle\S*  lobby  \(you\)")
        assert not any("disconnected" in l for l in f.log), "dropped while idle"
        ok("ping keeps an idle client connected past the 30 s timeout")
    finally:
        f.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--skip-bot", action="store_true")
    ap.add_argument("--skip-idle", action="store_true", help="skip the 35 s heartbeat test")
    args = ap.parse_args()
    if not os.path.exists(CLIENT):
        sys.exit("build the client first: make build")
    tests = [room_game, training, reconnect] + ([] if args.skip_idle else [heartbeat]) + ([] if args.skip_bot else [bot_match])
    failed = 0
    for t in tests:
        try:
            t(args.port)
        except AssertionError as ex:
            failed += 1
            print("FAIL", t.__name__, ex)
    print(f"online_test: {passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
