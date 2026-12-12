#!/usr/bin/env python3
"""Real server, sockets, isolated DB, no external accounts or network."""

import json
import os
import pathlib
import socket
import sqlite3
import subprocess
import tempfile
import time
import unittest
from contextlib import contextmanager

ROOT = pathlib.Path(__file__).resolve().parents[1]
TEST_PASSWORD = "local-test-84"


@contextmanager
def server(path):
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        addr = s.getsockname()
    proc = subprocess.Popen(
        [str(ROOT / "server/server"), str(addr[1])],
        env=dict(os.environ, NETCHESS_DB=str(path)),
        cwd=ROOT,
    )
    try:
        for _ in range(100):
            if proc.poll() is not None:
                raise RuntimeError("Server exited at startup")
            try:
                socket.create_connection(addr, 0.2).close()
                break
            except OSError:
                time.sleep(0.05)
        else:
            raise RuntimeError("Server not listening")
        yield addr
    finally:
        proc.terminate()
        if proc.wait(timeout=15) != 0:
            raise RuntimeError("Server failed to shut down cleanly")


class Peer:
    def __init__(self, addr):
        self.socket = socket.create_connection(addr, 10)
        self.stream = self.socket.makefile("rb")
        self.events = []

    def close(self):
        self.stream.close()
        self.socket.close()

    def send(self, typ, **kw):
        self.socket.sendall((json.dumps(dict(type=typ, **kw)) + "\n").encode())

    def receive(self, typ):
        while True:
            for i, m in enumerate(self.events):
                if m["type"] == typ:
                    return self.events.pop(i)
            data = self.stream.readline()
            if not data:
                raise RuntimeError("Disconnected")
            self.events.append(json.loads(data))

    def call(self, typ, ok=True, **kw):
        self.send(typ, **kw)
        r = self.receive("pong" if typ == "ping" else typ)
        if r["success"] != ok:
            raise AssertionError((typ, r.get("error")))
        return r


class Integration(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.db = pathlib.Path(d.name) / "arena.db"

    def peer(self, addr, name=None):
        p = Peer(addr)
        self.addCleanup(p.close)
        if name:
            p.call("register", username=name, password=TEST_PASSWORD)
            p.session = p.call("login", username=name.lower(), password=TEST_PASSWORD)
        return p

    def test_accounts_and_takeover(self):
        with server(self.db) as addr:
            p = self.peer(addr, "Alice")
            q = self.peer(addr)
            q.call("register", False, username="aLIce", password=TEST_PASSWORD)
            q.call("login", False, username="Alice", password="not-the-password")
            q.send("login", username="Alice", password=TEST_PASSWORD)
            q.call("guest_login", False, username="ignored")
            p.call("ping")
            resp = q.receive("login")
            self.assertEqual(resp["pid"], p.session["pid"])
            p.receive("force_logout")
            p.call("get_profile", False)
            q.close()
            time.sleep(0.05)
            p.call("resume", False, resume_token=p.session["resume_token"])
            t = p.call("resume", resume_token=resp["resume_token"])
            self.assertNotEqual(t["resume_token"], resp["resume_token"])
            self.assertTrue(p.call("get_session_state")["registered"])
            p.call("logout")
            p.call("get_history", False)

    def test_rated_persistence_history_and_analysis(self):
        with server(self.db) as addr:
            a = self.peer(addr, "Alice")
            b = self.peer(addr, "Bobby")
            c = self.peer(addr, "Carol")
            for i in range(2):
                for p in [a, b]:
                    p.call("join_matchmaking", mode="rated", minutes=3)
                for p in (a, b):
                    p.events = [
                        e
                        for e in p.events
                        if e["type"] != "game_state"
                        or not e["revision"]
                        and not e["result"]
                    ]
                g = a.receive("game_state")
                self.assertEqual(b.receive("game_state")["gid"], g["gid"])
                white, black = (a, b) if g["white"] == a.session["pid"] else (b, a)
                white.call("make_move", gid=g["gid"], revision=0, uci="e2e4")
                black.call("make_move", gid=g["gid"], revision=1, uci="e7e5")
                b.call("resign", gid=g["gid"])
                f = a.receive("game_finished")
                self.assertTrue(f["rating"])
                b.receive("game_finished")
                self.assertEqual(
                    a.call("get_profile")["ratings"]["blitz"]["games"], i + 1
                )
            for i in range(2):
                ev = a.receive("game_storage")
                self.assertEqual(ev["status"], "saved")
            rid = ev["record_id"]
            h = a.call("get_history", kind="pvp", limit=1)
            self.assertTrue(h["more"])
            self.assertEqual(h["rows"][0]["record_id"], rid)
            self.assertGreater(h["rows"][0]["delta"], 0)
            self.assertEqual(c.call("get_history", uid=a.session["uid"])["rows"], [])
            c.call("get_record", False, record_id=rid, uid=a.session["uid"])
            c.call("analyze_record", False, record_id=rid, ply=1)
            self.assertEqual(
                a.call("get_leaderboard", category="blitz")["rows"][0]["username"],
                "Alice",
            )
            self.assertEqual(a.call("get_profile")["stats"]["pvp"]["wins"], 2)
            a.call("get_history", False, limit=-1)
            a.call("get_leaderboard", False, category="all")
        with server(self.db) as addr:
            p = self.peer(addr)
            p.call("login", username="ALICE", password=TEST_PASSWORD)
            ratings = p.call("get_profile")["ratings"]
            self.assertEqual(ratings["blitz"]["games"], 2)
            self.assertEqual(ratings["bullet"]["rating"], 1200)
            g = p.call("get_record", record_id=rid)
            self.assertEqual([m["uci"] for m in g["history"]], ["e2e4", "e7e5"])
            self.assertGreater(g["history"][0]["white_time"], 0)
            self.assertEqual(g["result"]["reason"], "resignation")
            self.assertNotEqual(g["rating"]["white"]["old_rating"], 1200)
            p.call("analyze_record", record_id=rid, ply=1)
            self.assertTrue(p.receive("post_game_analysis_result")["success"])

    def test_memory_first_and_manual_retry(self):
        # Keep a real writer lock through the retry limit. Login sees a stale
        # disk snapshot while a second game uses the in-memory Elo.
        with server(self.db) as addr:
            a = self.peer(addr, "Alpha")
            b = self.peer(addr, "Bravo")
            observer = self.peer(addr, "Viewer")
            with sqlite3.connect(self.db) as lock:
                lock.execute("BEGIN IMMEDIATE")
                for i in range(2):
                    for peer in (a, b):
                        peer.call("join_matchmaking", mode="rated", minutes=3)
                    g = a.receive("game_state")
                    while g["result"] is not None:
                        g = a.receive("game_state")
                    b.call("resign", gid=g["gid"])
                    a.receive("game_finished")
                    b.receive("game_finished")
                    if not i:
                        self.assertEqual(
                            a.receive("game_storage")["status"], "retrying"
                        )
                        a.call("logout")
                        a.session = a.call(
                            "login", username="ALPHA", password=TEST_PASSWORD
                        )
                        self.assertTrue(a.session["pending"])
                        self.assertEqual(
                            a.session["ratings"]["blitz"], {"rating": 1220, "games": 1}
                        )
                self.assertEqual(a.receive("game_storage")["status"], "retrying")
                self.assertEqual(a.receive("game_storage")["status"], "failed")
                profile = a.call("get_profile")
                self.assertTrue(profile["pending"])
                self.assertEqual(
                    profile["ratings"]["blitz"], {"rating": 1238, "games": 2}
                )
                self.assertEqual(a.call("get_history")["rows"], [])
                self.assertEqual(
                    observer.call("retry_storage", False)["error"], "not_participant"
                )
                lock.rollback()
            a.call("retry_storage")
            records = [a.receive("game_storage") for _ in range(2)]
            self.assertEqual([r["status"] for r in records], ["saved", "saved"])
            self.assertLess(records[0]["record_id"], records[1]["record_id"])
            self.assertEqual(len(a.call("get_history")["rows"]), 2)
            self.assertFalse(a.call("get_profile")["pending"])
            rank = a.call("get_leaderboard", category="blitz")["rows"][0]
            self.assertEqual((rank["rating"], rank["games"]), (1238, 2))
            a.call("retry_storage", False)

    def test_training(self):
        with server(self.db) as addr:
            a = self.peer(addr, "Alpha")
            for mode in ["assisted", "challenge"]:
                gid = a.call(
                    "create_training_game",
                    mode=mode,
                    difficulty=3,
                    minutes=0,
                    color="white",
                )["gid"]
                a.receive("game_state")
                if mode == "assisted":
                    for what in ["hint", "evaluation"]:
                        a.call("request_" + what, gid=gid, revision=0)
                        self.assertTrue(a.receive(what + "_result")["success"])
                    a.call("make_move", gid=gid, revision=0, uci="e2e4")
                    a.receive("move_made")
                    a.receive("move_made")
                    a.call("undo_move", gid=gid, revision=2)
                else:
                    a.call("request_hint", False, gid=gid, revision=0)
                a.call("resign", gid=gid)
                ev = a.receive("game_storage")
                rec = a.call("get_record", record_id=ev["record_id"])
                self.assertEqual(rec["history"], [])
                self.assertEqual(rec["settings"]["difficulty"], 3)
                self.assertEqual(rec["kind"], mode)
                self.assertEqual(rec["black_player"]["type"], "ai")
                self.assertEqual(
                    [rec[k] for k in ("undos", "hints", "evaluations")],
                    [int(mode == "assisted")] * 3,
                )
                self.assertEqual(len(a.call("get_history", kind=mode)["rows"]), 1)
            self.assertEqual(a.call("get_profile")["ratings"]["rapid"]["games"], 0)

    def test_guest_room_and_retry(self):
        with server(self.db) as addr:
            a = self.peer(addr, "Alpha")
            b = self.peer(addr)
            b.call("guest_login", username="Guest")
            rid = a.call(
                "create_room",
                mode="casual",
                name="Study",
                minutes=5,
                rated=False,
                is_private=False,
            )["rid"]
            b.call("join_room", rid=rid)
            for p in (a, b):
                p.call("take_seat")
                p.call("set_ready", ready=True)
            gid = a.receive("game_state")["gid"]
            with sqlite3.connect(self.db) as lock:
                lock.execute("BEGIN IMMEDIATE")
                b.call("resign", gid=gid)
                self.assertEqual(a.receive("game_storage")["status"], "retrying")
                b.call("ping")
                lock.rollback()
            saved = a.receive("game_storage")
            self.assertEqual(saved["status"], "saved")
            g = a.call("get_record", record_id=saved["record_id"])
            self.assertEqual(g["settings"]["room_name"], "Study")
            self.assertFalse(g["rating"])
            b.call("get_history", False)
            self.assertEqual(len(a.call("get_history")["rows"]), 1)
            self.assertEqual(len(b.call("get_leaderboard")["rows"]), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
