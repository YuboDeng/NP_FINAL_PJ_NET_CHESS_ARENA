#!/usr/bin/env python3
"""NetChess Arena unified application and robustness tests (standard library only).

Start a fresh disposable local development server before running this suite.
  python3 tests/test_application.py -v
  python3 tests/test_application.py -v -f --server-pid PID
  python3 tests/test_application.py -v --slow
  python3 tests/test_application.py -v -k crash --server-pid PID

--server-pid enables local Linux/WSL process fault injection and FD saturation.
Never point these tests at a shared or production server.
Original exact-order regression tests and asynchronous integration tests are
kept separate to preserve both kinds of assertions.
Phase 1 adds A93-A101 and F24; Session Token adds A102-A106.
Heartbeat adds A107-A109; A108/A109 require --slow (real 30-second timeout).
Session token integration adds A102-A106.
"""

import argparse
from collections import deque
import json
import re
import signal
import sys
import uuid
from pathlib import Path
import os
import select
import socket
import time
import threading
import unittest

HOST = "127.0.0.1"
PORT = 8080
TIMEOUT = 5
ASYNC_TIMEOUT = 45.0
SLOW = False
TRACE = False
SERVER_PID = None
START_FEN = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
UCI = re.compile(r'^[a-h][1-8][a-h][1-8][qrbn]?$')


def frame(request):
    return (json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8")


class Keepalive:
    """Opt-in test-only ping sender; the test thread remains the sole reader."""
    def __init__(self, sock, send_lock):
        self.sock = sock
        self.send_lock = send_lock
        self.stop = threading.Event()
        self.thread = None

    def start(self):
        if self.thread is not None:
            return
        def run():
            while not self.stop.wait(10):
                try:
                    with self.send_lock:
                        if self.stop.is_set():
                            return
                        self.sock.sendall(frame({'type': 'ping'}))
                except OSError:
                    return  # EOF/timeout will be detected by the test reader.
        self.thread = threading.Thread(target=run, daemon=True)
        self.thread.start()

    def close(self):
        self.stop.set()
        if self.thread is not None:
            # No concurrent ping may remain after the socket is closed.
            self.thread.join(timeout=1)

    def is_pong(self, msg):
        return self.thread is not None and msg == {'type': 'pong', 'success': True}


class Client:
    def __init__(self):
        self.sock = socket.create_connection((HOST, PORT), timeout=TIMEOUT)
        self.reader = self.sock.makefile("rb")
        self.send_lock = threading.Lock()
        self.keepalive = Keepalive(self.sock, self.send_lock)

    def close(self):
        self.keepalive.close()
        self.reader.close()
        self.sock.close()

    def send(self, request):
        with self.send_lock:
            self.sock.sendall(frame(request))

    def receive(self):
        while True:
            line = self.reader.readline()
            if not line:
                raise AssertionError("Server closed the connection before replying")
            if not line.endswith(b"\n"):
                raise AssertionError("Response is missing its newline delimiter")
            msg = json.loads(line)
            if not self.keepalive.is_pong(msg):
                return msg

    def request(self, request):
        self.send(request)
        return self.receive()


class ApplicationTests(unittest.TestCase):
    def client(self):
        client = Client()
        self.addCleanup(client.close)
        # Long legacy tests need live peers to keep sending heartbeats.
        # The new heartbeat tests deliberately control every ping themselves.
        if self._testMethodName.split('_')[1] in {'39', '65', '66', '73', '82', '92', '101'}:
            client.keepalive.start()
        return client

    def login(self, client, username="Alice"):
        response = client.request({
            "type": "guest_login",
            "username": username
        })

        self.assertEqual(response.get("type"), "guest_login")
        self.assertIs(response.get("success"), True)

        pid = response.get("pid")

        self.assertIs(type(pid), int)
        self.assertGreaterEqual(pid, 0)

        # Session token
        token = response.get("resume_token")

        self.assertIsInstance(token, str)
        self.assertRegex(token, r"^[0-9a-f]{64}$")

        client.resume_token = token

        return pid

    def assert_error(self, response, response_type, error):
        self.assertEqual(response.get("type"), response_type)
        self.assertIs(response.get("success"), False)
        self.assertEqual(response.get("error"), error)

    def test_01_guest_login(self):
        self.login(self.client())

    def test_02_duplicate_login(self):
        c = self.client()
        self.login(c)
        self.assert_error(c.request({"type": "guest_login", "username": "Bob"}),
                          "guest_login", "guest_login_failed")

    def test_03_empty_username(self):
        c = self.client()
        self.assert_error(c.request({"type": "guest_login", "username": ""}),
                          "guest_login", "guest_login_failed")
        self.login(c)

    def test_04_invalid_requests(self):
        c = self.client()
        for request in ({"type": "guest_login"},
                        {"type": "guest_login", "username": 123},
                        {}, {"type": 123}, [], None):
            with self.subTest(request=request):
                self.assert_error(c.request(request), "error", "invalid_request")
        self.login(c)

    def test_05_malformed_json(self):
        c = self.client()
        c.sock.sendall(b'not valid JSON\n')
        self.assert_error(c.receive(), "error", "invalid_request")
        self.login(c)

    def test_06_unknown_request(self):
        c = self.client()
        self.assert_error(c.request({"type": "not_a_command"}),
                          "not_a_command", "not_logged_in")
        self.login(c)
        self.assert_error(c.request({"type": "not_a_command"}),
                          "error", "unknown_request")

    def test_07_logout_without_login(self):
        c = self.client()
        self.assert_error(c.request({"type": "logout"}), "logout", "not_logged_in")

    def test_08_logout_and_relogin(self):
        c = self.client()
        old_pid = self.login(c)
        response = c.request({"type": "logout"})
        self.assertEqual(response.get("type"), "logout")
        self.assertIs(response.get("success"), True)
        self.assert_error(c.request({"type": "logout"}), "logout", "not_logged_in")
        new_pid = self.login(c, "Bob")
        self.assertNotEqual(old_pid, new_pid)

    def test_09_multiple_clients(self):
        a, b = self.client(), self.client()
        self.assertNotEqual(self.login(a, "Alice"), self.login(b, "Alice"))
        self.assertIs(a.request({"type": "logout"}).get("success"), True)
        self.assert_error(b.request({"type": "guest_login", "username": "Bob"}),
                          "guest_login", "guest_login_failed")
        self.assertIs(b.request({"type": "logout"}).get("success"), True)

    def test_10_fragmented_message(self):
        c = self.client()
        data = frame({"type": "guest_login", "username": "Alice"})
        c.sock.sendall(data[:-1])
        readable, _, _ = select.select([c.sock], [], [], 0.2)
        self.assertFalse(readable, "Server replied before receiving the delimiter")
        c.sock.sendall(data[-1:])
        response = c.receive()
        self.assertEqual(response.get("type"), "guest_login")
        self.assertIs(response.get("success"), True)

    def test_11_coalesced_messages(self):
        c = self.client()
        c.sock.sendall(frame({"type": "guest_login", "username": "Alice"})
                       + frame({"type": "logout"})
                       + frame({"type": "guest_login", "username": "Bob"}))
        first, second, third = c.receive(), c.receive(), c.receive()
        self.assertEqual(first.get("type"), "guest_login")
        self.assertIs(first.get("success"), True)
        self.assertEqual(second.get("type"), "logout")
        self.assertIs(second.get("success"), True)
        self.assertEqual(third.get("type"), "guest_login")
        self.assertIs(third.get("success"), True)
        self.assertNotEqual(first["pid"], third["pid"])

    def test_12_utf8_username(self):
        self.login(self.client(), "西洋棋玩家")

    def test_13_disconnect_then_new_connection(self):
        with socket.create_connection((HOST, PORT), timeout=TIMEOUT) as sock:
            with sock.makefile("rb") as reader:
                sock.sendall(frame({"type": "guest_login", "username": "Alice"}))
                response = json.loads(reader.readline())
                self.assertIs(response.get("success"), True)
                old_pid = response["pid"]
        self.assertNotEqual(old_pid, self.login(self.client(), "Alice"))


    def test_14_authentication_gate(self):
        c = self.client()
        for kind in ("create_room", "join_room", "make_move"):
            with self.subTest(kind=kind):
                self.assert_error(c.request({"type": kind}), kind, "not_logged_in")
        self.login(c)

    def test_15_forged_pid_cannot_logout_other_player(self):
        a, b, anonymous = self.client(), self.client(), self.client()
        a_pid = self.login(a, "Alice")
        b_pid = self.login(b, "Bob")
        self.assertNotEqual(a_pid, b_pid)
        self.assert_error(anonymous.request({"type": "logout", "pid": b_pid}),
                          "logout", "not_logged_in")
        self.assertIs(a.request({"type": "logout", "pid": b_pid}).get("success"), True)
        self.assert_error(a.request({"type": "logout"}), "logout", "not_logged_in")
        self.assertIs(b.request({"type": "logout"}).get("success"), True)

    def test_16_authentication_revoked_in_same_buffer(self):
        c = self.client()
        self.login(c)
        c.sock.sendall(frame({"type": "logout"})
                       + frame({"type": "create_room"})
                       + frame({"type": "logout"}))
        response = c.receive()
        self.assertEqual(response.get("type"), "logout")
        self.assertIs(response.get("success"), True)
        self.assert_error(c.receive(), "create_room", "not_logged_in")
        self.assert_error(c.receive(), "logout", "not_logged_in")
        self.login(c, "Bob")


    # Basic Room Integration. Each successful test removes its own rooms.
    def room_request(self, **overrides):
        request = {"type": "create_room", "name": "Regression Room",
                   "is_private": False, "mode": "casual", "minutes": 10,
                   "rated": False}
        request.update(overrides)
        return request

    def create_room(self, c, **overrides):
        c.send(self.room_request(**overrides))
        state = self.receive_room_state(c)
        response = c.receive()
        self.assertEqual(response.get("type"), "create_room")
        self.assertIs(response.get("success"), True)
        rid = response.get("rid")
        self.assertIs(type(rid), int)
        self.assertGreaterEqual(rid, 0)
        self.assertEqual(state["rid"], rid)
        self.assertEqual(len(state["members"]), 1)
        self.assertEqual(state["owner"], state["members"][0]["pid"])
        self.assertEqual(state["players"], [])
        self.assertEqual(state["waiting_queue"], [])
        self.assertIsNone(state["current_game"])
        self.assertEqual(state, self.get_room_state(c))
        return rid

    def room_list(self, c):
        response = c.request({"type": "list_rooms"})
        self.assertEqual(response.get("type"), "list_rooms")
        self.assertIs(response.get("success"), True)
        self.assertIsInstance(response.get("rooms"), list)
        return {r["rid"]: r for r in response["rooms"]}

    def assert_room_event(self, c, kind, rid, pid, username):
        self.assertEqual(c.receive(), {"type": kind, "rid": rid,
                                      "pid": pid, "username": username})

    def join_room(self, c, rid, expected_pid, username, observers=(), **extra):
        c.send({"type": "join_room", "rid": rid, **extra})
        # Current protocol deliberately queues the event before the response.
        self.assert_room_event(c, "player_joined", rid, expected_pid, username)
        state = self.receive_room_state(c, rid)
        self.assertIn({"pid": expected_pid, "username": username, "online": True}, state["members"])
        self.assertEqual(c.receive(), {"type": "join_room", "success": True,
                                      "rid": rid})
        for observer in observers:
            self.assert_room_event(observer, "player_joined", rid, expected_pid, username)
            self.assertEqual(self.receive_room_state(observer, rid), state)
        return state

    def leave_room(self, c, rid, expected_pid, username, observers=(), **extra):
        self.assertEqual(c.request({"type": "leave_room", **extra}),
                         {"type": "leave_room", "success": True, "rid": rid})
        state = None
        for observer in observers:
            self.assert_room_event(observer, "player_left", rid, expected_pid, username)
            received = self.receive_room_state(observer, rid)
            self.assertNotIn(expected_pid, [m["pid"] for m in received["members"]])
            if state is not None:
                self.assertEqual(received, state)
            state = received
        return state

    def validate_room_state(self, state, rid=None):
        self.assertEqual(set(state), {"type", "rid", "owner", "name", "is_private",
                                     "mode", "settings", "members", "players",
                                     "waiting_queue", "current_game", "arena"})
        self.assertEqual(state["type"], "room_state")
        if rid is not None:
            self.assertEqual(state["rid"], rid)
        for key in ("members", "players", "waiting_queue"):
            self.assertIsInstance(state[key], list)
        self.assertIs(type(state["is_private"]), bool)
        self.assertEqual(set(state["settings"]), {"minutes", "rated"})
        self.assertIs(type(state["settings"]["minutes"]), int)
        self.assertIs(type(state["settings"]["rated"]), bool)
        for member in state["members"]:
            self.assertEqual(set(member), {"pid", "username", "online"})
            self.assertIs(type(member["pid"]), int)
            self.assertIsInstance(member["username"], str)
            self.assertIs(type(member["online"]), bool)
        pids = [m["pid"] for m in state["members"]]
        self.assertEqual(len(pids), len(set(pids)))
        self.assertIn(state["owner"], pids)
        for player in state["players"]:
            self.assertEqual(set(player), {"pid", "ready"})
            self.assertIn(player["pid"], pids)
            self.assertIs(type(player["ready"]), bool)
        if state["mode"] == "arena":
            self.assertIsInstance(state["arena"], dict)
        else:
            self.assertIsNone(state["arena"])
        # Normalize unordered membership/seat containers, not the FIFO queue.
        state["members"].sort(key=lambda m: m["pid"])
        state["players"].sort(key=lambda p: p["pid"])
        return state

    def receive_room_state(self, c, rid=None):
        return self.validate_room_state(c.receive(), rid)

    def get_room_state(self, c, **extra):
        response = c.request({"type": "get_room_state", **extra})
        self.assertEqual(response.get("type"), "get_room_state")
        self.assertIs(response.pop("success", None), True)
        response["type"] = "room_state"
        return self.validate_room_state(response)

    def test_17_create_list_delete_room(self):
        a, b = self.client(), self.client()
        pid = self.login(a, "Alice")
        self.login(b, "Bob")
        rid = self.create_room(a, name="Chess Club")
        expected = {"rid": rid, "owner": pid, "name": "Chess Club",
                    "is_private": False, "mode": "casual",
                    "member_count": 1, "player_count": 0}
        self.assertEqual(self.room_list(b)[rid], expected)
        self.assertEqual(self.room_list(a)[rid], expected)
        self.leave_room(a, rid, pid, "Alice")
        self.assertNotIn(rid, self.room_list(b))

    def test_18_room_modes_and_privacy(self):
        a, b = self.client(), self.client()
        pid = self.login(a, "Alice")
        self.login(b, "Bob")
        for mode in ("casual", "manual", "arena", "rotation"):
            with self.subTest(mode=mode):
                rid = self.create_room(a, mode=mode, is_private=True)
                info = self.room_list(b)[rid]
                self.assertEqual(info["mode"], mode)
                self.assertIs(info["is_private"], True)
                self.leave_room(a, rid, pid, "Alice")

    def test_19_invalid_create_room(self):
        a = self.client()
        pid = self.login(a, "Alice")
        for overrides, error in [({"mode": "invalid"}, "invalid_room_mode"),
                                 ({"name": ""}, "create_room_failed"),
                                 *[({"minutes": n}, "invalid_minutes")
                                   for n in (0, -1, 2, 3.9, 3.0, True, "3", 2**32+3, 2**64)],
                                 ({"is_private": "false"}, "invalid_request"),
                                 ({"rated": 1}, "invalid_request")]:
            with self.subTest(overrides=overrides):
                self.assert_error(a.request(self.room_request(**overrides)),
                                  "error" if error == "invalid_request" else "create_room", error)
        missing = self.room_request()
        del missing["name"]
        self.assert_error(a.request(missing), "error", "invalid_request")
        self.assertFalse(any(r["owner"] == pid for r in self.room_list(a).values()))
        rid = self.create_room(a)
        self.leave_room(a, rid, pid, "Alice")

    def test_20_join_leave_broadcast_and_owner_transfer(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = self.login(a, "Alice"), self.login(b, "Bob"), self.login(c, "Charlie")
        rid = self.create_room(a)
        self.join_room(b, rid, pb, "Bob", (a,))
        self.join_room(c, rid, pc, "Charlie", (a, b))
        self.assertEqual(self.room_list(c)[rid]["member_count"], 3)
        self.leave_room(c, rid, pc, "Charlie", (a, b))
        self.assertEqual(self.room_list(b)[rid]["member_count"], 2)
        self.leave_room(a, rid, pa, "Alice", (b,))
        info = self.room_list(b)[rid]
        self.assertEqual(info["owner"], pb)
        self.assertEqual(info["member_count"], 1)
        self.leave_room(b, rid, pb, "Bob")
        self.assertNotIn(rid, self.room_list(c))

    def test_21_lobby_restrictions_and_logout(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        ra, rb = self.create_room(a), self.create_room(b)
        self.assert_error(a.request(self.room_request()), "create_room", "player_busy")
        for rid in (ra, rb):
            self.assert_error(a.request({"type": "join_room", "rid": rid}),
                              "join_room", "player_busy")
        self.assert_error(a.request({"type": "logout"}), "logout", "player_busy")
        self.leave_room(a, ra, pa, "Alice")
        self.join_room(a, rb, pa, "Alice", (b,))
        self.leave_room(a, rb, pa, "Alice", (b,))
        self.assertIs(a.request({"type": "logout"}).get("success"), True)
        self.leave_room(b, rb, pb, "Bob")

    def test_22_private_room_and_invalid_rid(self):
        a, b = self.client(), self.client()
        pa = self.login(a, "Alice")
        self.login(b, "Bob")
        rid = self.create_room(a, is_private=True)
        self.assert_error(b.request({"type": "join_room", "rid": rid}),
                          "join_room", "join_room_failed")
        for bad in (-1, 1.0, 1.5, "0", True, None, 2**64):
            with self.subTest(rid=bad):
                self.assert_error(b.request({"type": "join_room", "rid": bad}),
                                  "join_room", "invalid_rid")
        self.assert_error(b.request({"type": "join_room"}), "error", "invalid_request")
        self.assertEqual(self.room_list(a)[rid]["member_count"], 1)
        self.leave_room(a, rid, pa, "Alice")
        self.assert_error(b.request({"type": "join_room", "rid": rid}),
                          "join_room", "join_room_failed")
        self.assert_error(b.request({"type": "leave_room"}), "leave_room", "leave_room_failed")

    def test_23_forged_pid_room_operations(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        rid = self.create_room(a, pid=pb)
        self.assertEqual(self.room_list(b)[rid]["owner"], pa)
        self.join_room(b, rid, pb, "Bob", (a,), pid=pa)
        self.leave_room(b, rid, pb, "Bob", (a,), pid=pa)
        info = self.room_list(a)[rid]
        self.assertEqual(info["owner"], pa)
        self.assertEqual(info["member_count"], 1)
        self.leave_room(a, rid, pa, "Alice")

    def test_24_room_event_isolation(self):
        a, b, outsider = self.client(), self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        po = self.login(outsider, "Outsider")
        rid = self.create_room(a)
        other_rid = self.create_room(outsider)
        self.join_room(b, rid, pb, "Bob", (a,))
        # No unrelated broadcast should precede the outsider's next reply.
        self.assertEqual(self.room_list(outsider)[other_rid]["member_count"], 1)
        self.leave_room(b, rid, pb, "Bob", (a,))
        self.assertEqual(self.room_list(outsider)[other_rid]["member_count"], 1)
        self.leave_room(a, rid, pa, "Alice")
        self.leave_room(outsider, other_rid, po, "Outsider")


    # Room State Synchronization
    def test_25_initial_room_state(self):
        a = self.client()
        pid = self.login(a, "棋手")
        for mode in ("casual", "manual", "arena", "rotation"):
            with self.subTest(mode=mode):
                rid = self.create_room(a, name="測試房間", mode=mode,
                                       minutes=5, rated=False, is_private=True)
                state = self.get_room_state(a)
                self.assertEqual(state, {
                    "type": "room_state", "rid": rid, "owner": pid,
                    "name": "測試房間", "mode": mode, "is_private": True,
                    "settings": {"minutes": 5, "rated": False},
                    "members": [{"pid": pid, "username": "棋手", "online": True}],
                    "players": [], "waiting_queue": [], "current_game": None,
                    "arena": {"champion": None, "win_streak": 0, "daily_streak": 0,
                              "daily_highest_streak": 0, "daily_champion": None,
                              "highest_win_streak": 0, "record_holder": None,
                              "total_defenses": 0} if mode == "arena" else None})
                self.leave_room(a, rid, pid, "棋手")

    def test_26_full_state_consistency(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = self.login(a, "Alice"), self.login(b, "Bob"), self.login(c, "Charlie")
        rid = self.create_room(a)
        self.join_room(b, rid, pb, "Bob", (a,))
        state = self.join_room(c, rid, pc, "Charlie", (a, b))
        self.assertEqual({m["pid"]: m["username"] for m in state["members"]},
                         {pa: "Alice", pb: "Bob", pc: "Charlie"})
        for client in (a, b, c):
            self.assertEqual(self.get_room_state(client), state)
        state = self.leave_room(c, rid, pc, "Charlie", (a, b))
        self.assertEqual(self.get_room_state(a), state)
        self.assertEqual(self.get_room_state(b), state)
        self.leave_room(b, rid, pb, "Bob", (a,))
        self.leave_room(a, rid, pa, "Alice")

    def test_27_room_state_access_control(self):
        a, b, anonymous = self.client(), self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        ra = self.create_room(a, is_private=True)
        self.assert_error(anonymous.request({"type": "get_room_state", "rid": ra}),
                          "get_room_state", "not_logged_in")
        self.assert_error(b.request({"type": "get_room_state", "rid": ra, "pid": pa}),
                          "get_room_state", "not_in_room")
        rb = self.create_room(b)
        self.assertEqual(self.get_room_state(b, rid=ra, pid=pa)["rid"], rb)
        self.assertEqual(self.get_room_state(a)["rid"], ra)
        self.leave_room(b, rb, pb, "Bob")
        self.assert_error(b.request({"type": "get_room_state"}),
                          "get_room_state", "not_in_room")
        self.leave_room(a, ra, pa, "Alice")

    def test_28_owner_transfer_state(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        rid = self.create_room(a)
        self.join_room(b, rid, pb, "Bob", (a,))
        state = self.leave_room(a, rid, pa, "Alice", (b,))
        self.assertEqual(state["owner"], pb)
        self.assertEqual(state["members"], [{"pid": pb, "username": "Bob", "online": True}])
        self.assertEqual(self.get_room_state(b), state)
        self.assert_error(a.request({"type": "get_room_state"}),
                          "get_room_state", "not_in_room")
        self.leave_room(b, rid, pb, "Bob")
        self.assertNotIn(rid, self.room_list(a))

    def test_29_disconnected_member_state(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        rid = self.create_room(a)
        self.join_room(b, rid, pb, "Bob", (a,))
        b.close()
        # Disconnect now actively broadcasts room_state, rather than requiring polling.
        state = self.receive_room_state(a, rid)
        members = {m["pid"]: m for m in state["members"]}
        self.assertEqual(members[pb], {"pid": pb, "username": "Bob", "online": False})
        self.assertEqual(members[pa], {"pid": pa, "username": "Alice", "online": True})
        self.assertEqual(self.get_room_state(a), state)
        self.leave_room(a, rid, pa, "Alice")

    # Private Room Integration
    def pending_requests(self, owner, rid):
        response = owner.request({"type": "get_pending_requests"})
        self.assertEqual(response.get("type"), "get_pending_requests", response)
        self.assertIs(response.get("success"), True, response)
        self.assertEqual(response.get("rid"), rid)
        self.assertIsInstance(response.get("requests"), list)
        result = {}
        for item in response["requests"]:
            self.assertEqual(set(item), {"pid", "username", "online"})
            self.assertIs(type(item["pid"]), int)
            self.assertIsInstance(item["username"], str)
            self.assertIs(type(item["online"]), bool)
            self.assertNotIn(item["pid"], result)
            result[item["pid"]] = item
        return result

    def submit_join_request(self, applicant, owner, rid, expected_pid, username, **extra):
        self.assertEqual(applicant.request({"type": "request_join_room", "rid": rid, **extra}),
                         {"type": "request_join_room", "success": True, "rid": rid})
        self.assertEqual(owner.receive(), {"type": "join_request", "rid": rid,
                                          "pid": expected_pid, "username": username})

    def approve_request(self, owner, applicant, rid, pid, username, observers=()):
        owner.send({"type": "approve_join_request", "pid": pid})
        self.assertEqual(applicant.receive(), {"type": "join_request_approved", "rid": rid})
        self.assert_room_event(applicant, "player_joined", rid, pid, username)
        state = self.receive_room_state(applicant, rid)
        self.assertIn({"pid": pid, "username": username, "online": True}, state["members"])
        self.assert_room_event(owner, "player_joined", rid, pid, username)
        self.assertEqual(self.receive_room_state(owner, rid), state)
        self.assertEqual(owner.receive(), {"type": "approve_join_request", "success": True,
                                           "rid": rid, "pid": pid})
        for observer in observers:
            self.assert_room_event(observer, "player_joined", rid, pid, username)
            self.assertEqual(self.receive_room_state(observer, rid), state)
        return state

    def test_30_private_request_and_approval(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Owner"), self.login(b, "棋手")
        rid = self.create_room(a, is_private=True)
        self.assertEqual(self.pending_requests(a, rid), {})
        self.submit_join_request(b, a, rid, pb, "棋手")
        self.assertEqual(self.pending_requests(a, rid), {
            pb: {"pid": pb, "username": "棋手", "online": True}})
        self.assertEqual(self.room_list(a)[rid]["member_count"], 1)
        self.assert_error(b.request({"type": "get_room_state"}),
                          "get_room_state", "not_in_room")
        self.assert_error(b.request({"type": "request_join_room", "rid": rid}),
                          "request_join_room", "request_join_room_failed")
        state = self.approve_request(a, b, rid, pb, "棋手")
        self.assertEqual(state, self.get_room_state(a))
        self.assertEqual(state, self.get_room_state(b))
        self.assertEqual(self.pending_requests(a, rid), {})
        self.assert_error(a.request({"type": "approve_join_request", "pid": pb}),
                          "approve_join_request", "applicant_busy")
        self.leave_room(b, rid, pb, "棋手", (a,))
        self.leave_room(a, rid, pa, "Owner")

    def test_31_reject_and_reapply(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Owner"), self.login(b, "Applicant")
        rid = self.create_room(a, is_private=True)
        for _ in range(2):
            self.submit_join_request(b, a, rid, pb, "Applicant")
            self.assertEqual(a.request({"type": "reject_join_request", "pid": pb}),
                             {"type": "reject_join_request", "success": True, "rid": rid, "pid": pb})
            self.assertEqual(b.receive(), {"type": "join_request_rejected", "rid": rid})
            self.assertEqual(self.pending_requests(a, rid), {})
            self.assert_error(a.request({"type": "reject_join_request", "pid": pb}),
                              "reject_join_request", "reject_join_request_failed")
            self.assert_error(a.request({"type": "approve_join_request", "pid": pb}),
                              "approve_join_request", "approve_join_request_failed")
        self.assertEqual(self.room_list(a)[rid]["member_count"], 1)
        self.leave_room(a, rid, pa, "Owner")

    def test_32_cancel_and_forged_pid(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = self.login(a, "Owner"), self.login(b, "Applicant"), self.login(c, "Other")
        rid = self.create_room(a, is_private=True)
        self.submit_join_request(b, a, rid, pb, "Applicant", pid=pc)
        self.assert_error(c.request({"type": "cancel_join_request", "rid": rid, "pid": pb}),
                          "cancel_join_request", "cancel_join_request_failed")
        self.assertEqual(set(self.pending_requests(a, rid)), {pb})
        self.assertEqual(b.request({"type": "cancel_join_request", "rid": rid, "pid": pc}),
                         {"type": "cancel_join_request", "success": True, "rid": rid})
        self.assertEqual(a.receive(), {"type": "join_request_cancelled", "rid": rid, "pid": pb})
        self.assertEqual(self.pending_requests(a, rid), {})
        self.assert_error(b.request({"type": "cancel_join_request", "rid": rid}),
                          "cancel_join_request", "cancel_join_request_failed")
        self.leave_room(a, rid, pa, "Owner")

    def test_33_owner_authorization_and_event_isolation(self):
        a, b, c, d, anonymous = [self.client() for _ in range(5)]
        pa, pb, pc, pd = [self.login(x, n) for x, n in zip((a,b,c,d), ("Owner","Member","Applicant","Outsider"))]
        rid = self.create_room(a, is_private=True)
        self.submit_join_request(b, a, rid, pb, "Member")
        self.approve_request(a, b, rid, pb, "Member")
        self.submit_join_request(c, a, rid, pc, "Applicant")
        # A regular member must not receive join_request, and cannot manage it.
        for kind in ("approve_join_request", "reject_join_request", "get_pending_requests"):
            req = {"type": kind, "pid": pc, "rid": rid, "owner": pa}
            self.assert_error(b.request(req), kind, "not_room_owner")
            self.assert_error(d.request(req), kind, "not_in_room")
            self.assert_error(anonymous.request(req), kind, "not_logged_in")
        self.assertEqual(set(self.pending_requests(a, rid)), {pc})
        self.assertEqual(self.room_list(d)[rid]["member_count"], 2)
        state = self.approve_request(a, c, rid, pc, "Applicant", (b,))
        self.assertEqual({m["pid"] for m in state["members"]}, {pa, pb, pc})
        self.leave_room(c, rid, pc, "Applicant", (a,b))
        self.leave_room(b, rid, pb, "Member", (a,))
        self.leave_room(a, rid, pa, "Owner")

    def test_34_multiple_private_requests(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = self.login(a, "Owner A"), self.login(b, "Owner B"), self.login(c, "Applicant")
        ra, rb = self.create_room(a, is_private=True), self.create_room(b, is_private=True)
        self.submit_join_request(c, a, ra, pc, "Applicant")
        self.submit_join_request(c, b, rb, pc, "Applicant")
        self.assertEqual(set(self.pending_requests(a, ra)), {pc})
        self.assertEqual(set(self.pending_requests(b, rb)), {pc})
        self.approve_request(a, c, ra, pc, "Applicant")
        self.assertEqual(self.pending_requests(a, ra), {})
        self.assertEqual(self.pending_requests(b, rb), {})
        self.assert_error(b.request({"type": "approve_join_request", "pid": pc}),
                          "approve_join_request", "applicant_busy")
        self.leave_room(c, ra, pc, "Applicant", (a,))
        self.assert_error(b.request({"type": "approve_join_request", "pid": pc}),
                          "approve_join_request", "approve_join_request_failed")
        self.leave_room(a, ra, pa, "Owner A")
        self.leave_room(b, rb, pb, "Owner B")

    def test_35_cleanup_create_join_logout(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = self.login(a, "Private Owner"), self.login(b, "Public Owner"), self.login(c, "Applicant")
        ra, rb = self.create_room(a, is_private=True), self.create_room(b)
        self.submit_join_request(c, a, ra, pc, "Applicant")
        rc = self.create_room(c)
        self.assertEqual(self.pending_requests(a, ra), {})
        self.leave_room(c, rc, pc, "Applicant")
        self.submit_join_request(c, a, ra, pc, "Applicant")
        self.join_room(c, rb, pc, "Applicant", (b,))
        self.assertEqual(self.pending_requests(a, ra), {})
        self.leave_room(c, rb, pc, "Applicant", (b,))
        self.submit_join_request(c, a, ra, pc, "Applicant")
        self.assertEqual(c.request({"type": "logout"}), {"type": "logout", "success": True})
        self.assertEqual(self.pending_requests(a, ra), {})
        self.assertNotEqual(self.login(c, "Applicant"), pc)
        self.leave_room(a, ra, pa, "Private Owner")
        self.leave_room(b, rb, pb, "Public Owner")

    def test_36_private_invalid_requests(self):
        a, b, anon = self.client(), self.client(), self.client()
        pa, pb = self.login(a, "Owner"), self.login(b, "Applicant")
        rid = self.create_room(a, is_private=True)
        for kind in ("request_join_room", "cancel_join_request", "approve_join_request",
                     "reject_join_request", "get_pending_requests"):
            self.assert_error(anon.request({"type": kind, "rid": rid, "pid": pb}), kind, "not_logged_in")
        for kind in ("request_join_room", "cancel_join_request"):
            for bad in (-1, 1.0, 1.5, "0", True, None, 2**64):
                with self.subTest(kind=kind, value=bad):
                    self.assert_error(b.request({"type": kind, "rid": bad}), kind, "invalid_rid")
            self.assert_error(b.request({"type": kind}), "error", "invalid_request")
        for kind in ("approve_join_request", "reject_join_request"):
            for bad in (-1, 1.0, 1.5, "0", True, None, 2**64):
                with self.subTest(kind=kind, value=bad):
                    self.assert_error(a.request({"type": kind, "pid": bad}), kind, "invalid_pid")
            self.assert_error(a.request({"type": kind}), "error", "invalid_request")
        self.assert_error(a.request({"type": "request_join_room", "rid": rid}),
                          "request_join_room", "player_busy")
        self.leave_room(a, rid, pa, "Owner")
        self.assert_error(b.request({"type": "request_join_room", "rid": rid}),
                          "request_join_room", "request_join_room_failed")
        rid = self.create_room(a)
        self.assert_error(b.request({"type": "request_join_room", "rid": rid}),
                          "request_join_room", "request_join_room_failed")
        self.assert_error(a.request({"type": "get_pending_requests"}),
                          "get_pending_requests", "get_pending_requests_failed")
        self.leave_room(a, rid, pa, "Owner")

    def test_37_offline_applicant_protection(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Owner"), self.login(b, "Applicant")
        rid = self.create_room(a, is_private=True)
        self.submit_join_request(b, a, rid, pb, "Applicant")
        b.close()
        deadline = time.monotonic() + TIMEOUT
        while True:
            pending = self.pending_requests(a, rid)
            self.assertIn(pb, pending)
            if not pending[pb]["online"]:
                break
            self.assertLess(time.monotonic(), deadline, "Applicant disconnect not observed")
            time.sleep(0.05)
        self.assert_error(a.request({"type": "approve_join_request", "pid": pb}),
                          "approve_join_request", "applicant_offline")
        self.assertEqual(set(self.pending_requests(a, rid)), {pb})
        self.assertEqual(a.request({"type": "reject_join_request", "pid": pb}),
                         {"type": "reject_join_request", "success": True, "rid": rid, "pid": pb})
        self.assertEqual(self.pending_requests(a, rid), {})
        self.leave_room(a, rid, pa, "Owner")

    def test_38_pending_requests_owner_transfer(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = self.login(a, "Old Owner"), self.login(b, "New Owner"), self.login(c, "Applicant")
        rid = self.create_room(a, is_private=True)
        self.submit_join_request(b, a, rid, pb, "New Owner")
        self.approve_request(a, b, rid, pb, "New Owner")
        self.submit_join_request(c, a, rid, pc, "Applicant")
        state = self.leave_room(a, rid, pa, "Old Owner", (b,))
        self.assertEqual(state["owner"], pb)
        self.assertEqual(set(self.pending_requests(b, rid)), {pc})
        self.assert_error(a.request({"type": "get_pending_requests"}),
                          "get_pending_requests", "not_in_room")
        self.approve_request(b, c, rid, pc, "Applicant")
        self.leave_room(c, rid, pc, "Applicant", (b,))
        self.leave_room(b, rid, pb, "New Owner")

    @unittest.skipUnless(os.environ.get("NETCHESS_SLOW_TESTS") == "1", "optional 60-second expiration test")
    def test_39_pending_request_expiration(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Owner"), self.login(b, "Applicant")
        rid = self.create_room(a, is_private=True)
        self.submit_join_request(b, a, rid, pb, "Applicant")
        b.close()
        deadline = time.monotonic() + TIMEOUT
        while True:
            pending = self.pending_requests(a, rid)
            self.assertIn(pb, pending)
            if not pending[pb]["online"]:
                break
            self.assertLess(time.monotonic(), deadline)
            time.sleep(0.05)
        deadline = time.monotonic() + 70
        while pb in self.pending_requests(a, rid):
            self.assertLess(time.monotonic(), deadline, "Expired pending request not removed")
            time.sleep(0.5)
        self.leave_room(a, rid, pa, "Owner")


    # Owner Operations Integration
    def transfer_owner(self, owner, rid, old_pid, new_pid, observers=(), **extra):
        owner.send({"type": "transfer_owner", "pid": new_pid, **extra})
        event = {"type": "owner_changed", "rid": rid,
                 "old_owner": old_pid, "new_owner": new_pid}
        self.assertEqual(owner.receive(), event)
        state = self.receive_room_state(owner, rid)
        self.assertEqual(state["owner"], new_pid)
        self.assertEqual(owner.receive(), {"type": "transfer_owner", "success": True,
                                           "rid": rid, "owner": new_pid})
        for c in observers:
            self.assertEqual(c.receive(), event)
            self.assertEqual(self.receive_room_state(c, rid), state)
        return state

    def owner_mutation(self, owner, expected_rid, kind, observers=(), **fields):
        owner.send({"type": kind, **fields})
        state = self.receive_room_state(owner, expected_rid)
        self.assertEqual(owner.receive(), {"type": kind, "success": True, "rid": expected_rid})
        for c in observers:
            self.assertEqual(self.receive_room_state(c, expected_rid), state)
        return state

    def test_40_explicit_owner_transfer(self):
        a, b, c, outsider = (self.client() for _ in range(4))
        pa, pb, pc, po = (self.login(x, name) for x, name in
                          zip((a, b, c, outsider), ("Alice", "Bob", "Charlie", "Outsider")))
        rid = self.create_room(a, mode="manual")
        other_rid = self.create_room(outsider)
        self.join_room(b, rid, pb, "Bob", (a,))
        self.join_room(c, rid, pc, "Charlie", (a, b))
        before = self.owner_mutation(a, rid, "assign_players", (b, c), p1=pa, p2=pc)
        after = self.transfer_owner(a, rid, pa, pb, (b, c))
        self.assertEqual(after, {**before, "owner": pb})
        self.assertEqual(self.get_room_state(outsider)["owner"], po)
        self.assert_error(a.request({"type": "transfer_owner", "pid": pc}),
                          "transfer_owner", "not_room_owner")
        self.transfer_owner(b, rid, pb, pa, (a, c))
        self.leave_room(c, rid, pc, "Charlie", (a, b))
        self.leave_room(b, rid, pb, "Bob", (a,))
        self.leave_room(a, rid, pa, "Alice")
        self.leave_room(outsider, other_rid, po, "Outsider")

    def test_41_transfer_pending_requests(self):
        a, b, c = self.client(), self.client(), self.client()
        pa, pb, pc = (self.login(x, n) for x, n in zip((a,b,c), ("Owner", "Successor", "Applicant")))
        rid = self.create_room(a, is_private=True)
        self.submit_join_request(b, a, rid, pb, "Successor")
        self.approve_request(a, b, rid, pb, "Successor")
        self.submit_join_request(c, a, rid, pc, "Applicant")
        self.transfer_owner(a, rid, pa, pb, (b,))
        self.assert_error(a.request({"type": "get_pending_requests"}),
                          "get_pending_requests", "not_room_owner")
        self.assertEqual(set(self.pending_requests(b, rid)), {pc})
        self.approve_request(b, c, rid, pc, "Applicant", (a,))
        self.leave_room(c, rid, pc, "Applicant", (a,b))
        self.leave_room(a, rid, pa, "Owner", (b,))
        self.leave_room(b, rid, pb, "Successor")

    def test_42_change_settings_and_broadcast(self):
        a, b, outsider = self.client(), self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        self.login(outsider, "Outsider")
        for mode in ("casual", "manual", "rotation"):
            with self.subTest(mode=mode):
                rid = self.create_room(a, mode=mode)
                before = self.join_room(b, rid, pb, "Bob", (a,))
                for minutes, rated in ((1,True),(3,False),(5,True),(10,False)):
                    state = self.owner_mutation(a, rid, "change_game_settings", (b,),
                                                minutes=minutes, rated=rated)
                    self.assertEqual(state, {**before, "settings": {"minutes": minutes, "rated": rated}})
                    self.assertEqual(self.get_room_state(b), state)
                self.assert_error(a.request({"type": "change_game_settings", "minutes": 10, "rated": False}),
                                  "change_game_settings", "change_game_settings_failed")
                self.assertEqual(self.get_room_state(a), state)
                self.assertEqual(self.room_list(outsider)[rid]["mode"], mode)
                self.leave_room(b, rid, pb, "Bob", (a,))
                self.leave_room(a, rid, pa, "Alice")

    def test_43_manual_assignment_and_reassignment(self):
        a,b,c = self.client(), self.client(), self.client()
        pa,pb,pc = (self.login(x,n) for x,n in zip((a,b,c),("Alice","Bob","Charlie")))
        rid = self.create_room(a, mode="manual")
        self.join_room(b, rid, pb, "Bob", (a,))
        before = self.join_room(c, rid, pc, "Charlie", (a,b))
        for p1,p2 in ((pb,pc),(pa,pb)):
            state = self.owner_mutation(a, rid, "assign_players", (b,c), p1=p1,p2=p2)
            expected = [{"pid": p, "ready": False} for p in sorted((p1,p2))]
            self.assertEqual(state, {**before, "players": expected})
            self.assertEqual(self.room_list(c)[rid]["player_count"], 2)
            self.assertEqual(self.get_room_state(b), state)
        self.leave_room(c, rid, pc, "Charlie", (a,b))
        self.leave_room(b, rid, pb, "Bob", (a,))
        self.leave_room(a, rid, pa, "Alice")

    def test_44_owner_authorization_and_cross_room_isolation(self):
        a,b,c,anon = (self.client() for _ in range(4))
        pa,pb,pc = (self.login(x,n) for x,n in zip((a,b,c),("Alice","Bob","Charlie")))
        rid = self.create_room(a, mode="manual")
        before = self.join_room(b, rid, pb, "Bob", (a,))
        requests = [{"type":"transfer_owner","pid":pb},
                    {"type":"change_game_settings","minutes":3,"rated":True},
                    {"type":"assign_players","p1":pa,"p2":pb}]
        for req in requests:
            kind = req["type"]
            self.assert_error(anon.request(req),kind,"not_logged_in")
            self.assert_error(c.request(req),kind,"not_in_room")
            self.assert_error(b.request({**req,"pid":pa,"rid":rid}),kind,"not_room_owner")
        other = self.create_room(c, mode="manual")
        other_before = self.get_room_state(c)
        self.assert_error(a.request({"type":"transfer_owner","pid":pc,"rid":other}),
                          "transfer_owner","transfer_owner_failed")
        self.assert_error(a.request({"type":"assign_players","p1":pb,"p2":pc,"rid":other}),
                          "assign_players","assign_players_failed")
        # A valid mutation with an extraneous rid still applies only to caller's room.
        state = self.owner_mutation(a,rid,"change_game_settings",(b,),minutes=5,rated=False, rid=other)
        self.assertEqual(state,{**before,"settings":{"minutes":5,"rated":False}})
        self.assertEqual(self.get_room_state(c),other_before)
        self.leave_room(b,rid,pb,"Bob",(a,))
        self.leave_room(a,rid,pa,"Alice")
        self.leave_room(c,other,pc,"Charlie")

    def test_45_invalid_owner_requests(self):
        a,b = self.client(),self.client()
        pa,pb = self.login(a,"Alice"),self.login(b,"Bob")
        rid = self.create_room(a, mode="manual")
        before = self.join_room(b,rid,pb,"Bob",(a,))
        for bad in (-1,1.0,"1",True,None,2**64):
            with self.subTest(pid=bad):
                self.assert_error(a.request({"type":"transfer_owner","pid":bad}),"transfer_owner","invalid_pid")
                for key in ("p1","p2"):
                    req={"type":"assign_players","p1":pa,"p2":pb,key:bad}
                    self.assert_error(a.request(req),"assign_players","invalid_pid")
        for bad in (0,2,60,-1,5.0,"5",True,None,2**64):
            self.assert_error(a.request({"type":"change_game_settings","minutes":bad,"rated":False}),
                              "change_game_settings","invalid_minutes")
        for req in ({"type":"transfer_owner"},{"type":"assign_players","p1":pa},
                    {"type":"change_game_settings","minutes":5},
                    {"type":"change_game_settings","minutes":5,"rated":"true"}):
            self.assert_error(a.request(req),"error","invalid_request")
        self.assert_error(a.request({"type":"transfer_owner","pid":pa}),"transfer_owner","transfer_owner_failed")
        self.assert_error(a.request({"type":"assign_players","p1":pb,"p2":pb}),"assign_players","assign_players_failed")
        self.assertEqual(self.get_room_state(a),before)
        self.assertEqual(self.get_room_state(b),before)
        self.leave_room(b,rid,pb,"Bob",(a,))
        self.leave_room(a,rid,pa,"Alice")

    def test_46_owner_mode_restrictions(self):
        a,b = self.client(),self.client()
        pa,pb = self.login(a,"Alice"),self.login(b,"Bob")
        for mode in ("casual","arena","rotation"):
            with self.subTest(mode=mode):
                rid=self.create_room(a,mode=mode)
                before=self.join_room(b,rid,pb,"Bob",(a,))
                self.assert_error(a.request({"type":"assign_players","p1":pa,"p2":pb}),
                                  "assign_players","assign_players_failed")
                if mode=="arena":
                    self.assert_error(a.request({"type":"change_game_settings","minutes":5,"rated":True}),
                                      "change_game_settings","change_game_settings_failed")
                self.assertEqual(self.get_room_state(a),before)
                self.assertEqual(self.get_room_state(b),before)
                self.leave_room(b,rid,pb,"Bob",(a,))
                self.leave_room(a,rid,pa,"Alice")


    # Seat & Queue Integration.
    def assert_seats(self, state, players, queue=()):
        self.assertEqual(state['players'], [
            {'pid': pid, 'ready': ready} for pid, ready in sorted(players.items())
        ])
        self.assertEqual(state['waiting_queue'], list(queue))
        self.assertIsNone(state['current_game'])
        self.assertLessEqual(len(state['players']), 2)
        self.assertEqual(len(queue), len(set(queue)))
        self.assertTrue(set(players).isdisjoint(queue))
        self.assertTrue((set(players) | set(queue)).issubset(
            {m['pid'] for m in state['members']}))

    def test_47_casual_seat_capacity_and_replacement(self):
        a,b,c = (self.client() for _ in range(3))
        pa,pb,pc = (self.login(x,n) for x,n in zip((a,b,c),('Alice','Bob','Charlie')))
        rid = self.create_room(a)
        self.join_room(b,rid,pb,'Bob',(a,))
        self.join_room(c,rid,pc,'Charlie',(a,b))
        state = self.owner_mutation(a,rid,'take_seat',(b,c))
        self.assert_seats(state,{pa:False})
        self.assert_error(a.request({'type':'take_seat'}),'take_seat','take_seat_failed')
        state = self.owner_mutation(b,rid,'take_seat',(a,c))
        self.assert_seats(state,{pa:False,pb:False})
        self.assert_error(c.request({'type':'take_seat'}),'take_seat','take_seat_failed')
        self.assert_error(c.request({'type':'leave_seat'}),'leave_seat','leave_seat_failed')
        state = self.owner_mutation(a,rid,'set_ready',(b,c),ready=True)
        self.assert_seats(state,{pa:True,pb:False})
        state = self.owner_mutation(b,rid,'leave_seat',(a,c))
        self.assert_seats(state,{pa:True})
        self.assertIn(pb,{m['pid'] for m in state['members']})
        self.assert_error(b.request({'type':'leave_seat'}),'leave_seat','leave_seat_failed')
        state = self.owner_mutation(c,rid,'take_seat',(a,b))
        self.assert_seats(state,{pa:True,pc:False})
        self.assertEqual(self.room_list(b)[rid]['player_count'],2)
        self.assertEqual(self.get_room_state(b),state)
        self.leave_room(c,rid,pc,'Charlie',(a,b))
        self.leave_room(b,rid,pb,'Bob',(a,))
        self.leave_room(a,rid,pa,'Alice')

    def test_48_ready_toggle_and_settings_reset(self):
        a,b,c = (self.client() for _ in range(3))
        pa,pb,pc = (self.login(x,n) for x,n in zip((a,b,c),('Alice','Bob','Charlie')))
        rid = self.create_room(a)
        self.join_room(b,rid,pb,'Bob',(a,))
        self.join_room(c,rid,pc,'Charlie',(a,b))
        self.assert_error(c.request({'type':'set_ready','ready':True}),'set_ready','set_ready_failed')
        self.owner_mutation(a,rid,'take_seat',(b,c))
        self.owner_mutation(b,rid,'take_seat',(a,c))
        for ready in (True,False,True):
            state = self.owner_mutation(a,rid,'set_ready',(b,c),ready=ready)
            self.assert_seats(state,{pa:ready,pb:False})
        # A rejected settings change must not reset readiness.
        self.assert_error(a.request({'type':'change_game_settings','minutes':10,'rated':False}),
                          'change_game_settings','change_game_settings_failed')
        self.assertEqual(self.get_room_state(b),state)
        state = self.owner_mutation(a,rid,'change_game_settings',(b,c),minutes=3,rated=True)
        self.assert_seats(state,{pa:False,pb:False})
        self.assertEqual(state['settings'],{'minutes':3,'rated':True})
        self.leave_room(c,rid,pc,'Charlie',(a,b))
        self.leave_room(b,rid,pb,'Bob',(a,))
        self.leave_room(a,rid,pa,'Alice')

    def test_49_manual_seat_rules_and_ready_reset(self):
        a,b,c = (self.client() for _ in range(3))
        pa,pb,pc = (self.login(x,n) for x,n in zip((a,b,c),('Alice','Bob','Charlie')))
        rid = self.create_room(a,mode='manual')
        self.join_room(b,rid,pb,'Bob',(a,))
        self.join_room(c,rid,pc,'Charlie',(a,b))
        for kind in ('take_seat','join_queue','leave_queue'):
            self.assert_error(b.request({'type':kind}),kind,kind+'_failed')
        self.owner_mutation(a,rid,'assign_players',(b,c),p1=pa,p2=pb)
        self.owner_mutation(a,rid,'set_ready',(b,c),ready=True)
        state = self.owner_mutation(a,rid,'assign_players',(b,c),p1=pa,p2=pc)
        self.assert_seats(state,{pa:False,pc:False})
        self.assert_error(b.request({'type':'set_ready','ready':True}),'set_ready','set_ready_failed')
        state = self.owner_mutation(c,rid,'leave_seat',(a,b))
        self.assert_seats(state,{pa:False})
        self.assert_error(c.request({'type':'take_seat'}),'take_seat','take_seat_failed')
        self.leave_room(c,rid,pc,'Charlie',(a,b))
        self.leave_room(b,rid,pb,'Bob',(a,))
        self.leave_room(a,rid,pa,'Alice')

    def test_50_arena_rotation_fifo_and_cancel(self):
        for mode in ('arena','rotation'):
            with self.subTest(mode=mode):
                clients = [self.client() for _ in range(5)]
                names = ['Alice','Bob','Charlie','David','Eric']
                pids = [self.login(c,n) for c,n in zip(clients,names)]
                a,b,c,d,e = clients
                pa,pb,pc,pd,pe = pids
                rid = self.create_room(a,mode=mode)
                for i in range(1,len(clients)):
                    self.join_room(clients[i],rid,pids[i],names[i],tuple(clients[:i]))
                def mutate(actor, kind, **fields):
                    return self.owner_mutation(actor,rid,kind,
                                               tuple(x for x in clients if x is not actor),**fields)
                self.assert_error(a.request({'type':'take_seat'}),'take_seat','take_seat_failed')
                state = mutate(a,'join_queue')
                self.assert_seats(state,{pa:False})
                state = mutate(b,'join_queue')
                self.assert_seats(state,{pa:False,pb:False})
                self.assert_error(a.request({'type':'join_queue'}),'join_queue','join_queue_failed')
                self.assert_error(a.request({'type':'leave_queue'}),'leave_queue','leave_queue_failed')
                state = mutate(c,'join_queue')
                self.assert_seats(state,{pa:False,pb:False},[pc])
                mutate(d,'join_queue')
                state = mutate(e,'join_queue')
                self.assert_seats(state,{pa:False,pb:False},[pc,pd,pe])
                self.assert_error(d.request({'type':'join_queue'}),'join_queue','join_queue_failed')
                self.assert_error(d.request({'type':'set_ready','ready':True}),'set_ready','set_ready_failed')
                state = mutate(d,'leave_queue')
                self.assert_seats(state,{pa:False,pb:False},[pc,pe])
                self.assert_error(d.request({'type':'leave_queue'}),'leave_queue','leave_queue_failed')
                state = mutate(d,'join_queue')
                self.assert_seats(state,{pa:False,pb:False},[pc,pe,pd])
                mutate(a,'set_ready',ready=True)
                state = mutate(b,'leave_seat')
                self.assert_seats(state,{pa:True,pc:False},[pe,pd])
                state = mutate(a,'leave_seat')
                self.assert_seats(state,{pc:False,pe:False},[pd])
                self.assertEqual(self.get_room_state(d),state)
                for i in range(4,-1,-1):
                    self.leave_room(clients[i],rid,pids[i],names[i],tuple(clients[:i]))

    def test_51_leave_room_removes_queue_and_fills_seats(self):
        a,b,c,d,e = clients = [self.client() for _ in range(5)]
        names = ['Alice','Bob','Charlie','David','Eric']
        pa,pb,pc,pd,pe = pids = [self.login(x,n) for x,n in zip(clients,names)]
        rid = self.create_room(a,mode='rotation')
        for i in range(1,5):
            self.join_room(clients[i],rid,pids[i],names[i],tuple(clients[:i]))
        for actor in clients:
            state = self.owner_mutation(actor,rid,'join_queue',tuple(x for x in clients if x is not actor))
        self.assert_seats(state,{pa:False,pb:False},[pc,pd,pe])
        state = self.leave_room(c,rid,pc,'Charlie',(a,b,d,e))
        self.assert_seats(state,{pa:False,pb:False},[pd,pe])
        state = self.leave_room(b,rid,pb,'Bob',(a,d,e))
        self.assert_seats(state,{pa:False,pd:False},[pe])
        state = self.leave_room(d,rid,pd,'David',(a,e))
        self.assert_seats(state,{pa:False,pe:False})
        self.assertEqual(self.room_list(a)[rid]['member_count'],2)
        self.leave_room(e,rid,pe,'Eric',(a,))
        self.leave_room(a,rid,pa,'Alice')
        self.assertNotIn(rid,self.room_list(c))

    def test_52_seat_authentication_and_forged_identity(self):
        a,b,c,anon = (self.client() for _ in range(4))
        pa,pb,pc = (self.login(x,n) for x,n in zip((a,b,c),('Alice','Bob','Charlie')))
        rid = self.create_room(a)
        self.join_room(b,rid,pb,'Bob',(a,))
        for kind in ('take_seat','leave_seat','join_queue','leave_queue','set_ready'):
            req = {'type':kind,'pid':pa,'rid':rid,'ready':True}
            self.assert_error(anon.request(req),kind,'not_logged_in')
            self.assert_error(c.request(req),kind,'not_in_room')
        other = self.create_room(c)
        other_before = self.get_room_state(c)
        state = self.owner_mutation(b,rid,'take_seat',(a,),pid=pa,rid=other)
        self.assert_seats(state,{pb:False})
        self.assert_error(a.request({'type':'set_ready','ready':True,'pid':pb}),
                          'set_ready','set_ready_failed')
        state = self.owner_mutation(b,rid,'set_ready',(a,),ready=True,pid=pa,rid=other)
        self.assert_seats(state,{pb:True})
        self.assert_error(a.request({'type':'leave_seat','pid':pb}),'leave_seat','leave_seat_failed')
        self.assertEqual(self.get_room_state(a),state)
        self.assertEqual(self.get_room_state(c),other_before)
        self.leave_room(b,rid,pb,'Bob',(a,))
        self.leave_room(a,rid,pa,'Alice')
        self.leave_room(c,other,pc,'Charlie')

    def test_53_invalid_ready_requests_and_casual_queue_restrictions(self):
        a,b = self.client(),self.client()
        pa,pb = self.login(a,'Alice'),self.login(b,'Bob')
        rid = self.create_room(a)
        self.join_room(b,rid,pb,'Bob',(a,))
        before = self.owner_mutation(a,rid,'take_seat',(b,))
        for kind in ('join_queue','leave_queue'):
            self.assert_error(b.request({'type':kind}),kind,kind+'_failed')
        for bad in (0,1,-1,1.0,'true',None,[],{}):
            with self.subTest(ready=bad):
                self.assert_error(a.request({'type':'set_ready','ready':bad}),'error','invalid_request')
        self.assert_error(a.request({'type':'set_ready'}),'error','invalid_request')
        self.assertEqual(self.get_room_state(a),before)
        self.assertEqual(self.get_room_state(b),before)
        self.leave_room(b,rid,pb,'Bob',(a,))
        self.leave_room(a,rid,pa,'Alice')

    # Game integration: exact event order, random colors, server-authoritative state.
    INITIAL_FEN = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'

    def game_room(self, n=2, mode='casual', minutes=10, rated=False):
        clients = [self.client() for _ in range(n)]
        names = ['GamePlayer' + str(i) for i in range(n)]
        pids = [self.login(c, name) for c, name in zip(clients, names)]
        rid = self.create_room(clients[0], mode=mode, minutes=minutes, rated=rated)
        for i in range(1, n):
            self.join_room(clients[i], rid, pids[i], names[i], clients[:i])
        if mode == 'manual':
            self.owner_mutation(clients[0], rid, 'assign_players', clients[1:],
                                p1=pids[0], p2=pids[1])
        else:
            for c in clients[:2] if mode == 'casual' else clients:
                self.owner_mutation(c, rid, 'take_seat' if mode == 'casual' else 'join_queue',
                                    [x for x in clients if x is not c])
        return clients, pids, names, rid

    def cleanup_game_room(self, clients, pids, names, rid):
        for i in reversed(range(len(clients))):
            self.leave_room(clients[i], rid, pids[i], names[i], clients[:i])

    def validate_game_state(self, state, gid, rid):
        self.assertEqual(set(state), {'type','gid','rid','settings','white','black','fen',
                         'white_turn','white_time','black_time','revision','training',
                         'draw_offer','result'})
        self.assertEqual(state['type'], 'game_state')
        self.assertEqual(state['gid'], gid)
        self.assertEqual(state['rid'], rid)
        self.assertIs(type(state['gid']), int)
        self.assertIs(type(state['revision']), int)
        self.assertGreaterEqual(state['revision'], 0)
        self.assertIs(type(state['white_turn']), bool)
        self.assertEqual(len(state['fen'].split()), 6)
        self.assertEqual(state['fen'].split()[1], 'w' if state['white_turn'] else 'b')
        for key in ('white_time','black_time'):
            self.assertIs(type(state[key]), int)
            self.assertGreaterEqual(state[key], 0)
            self.assertLessEqual(state[key], state['settings']['minutes'] * 60000)
        self.assertIsNone(state['training'])
        self.assertNotEqual(state['white'], state['black'])
        self.assertIs(type(state['white']), int)
        self.assertIs(type(state['black']), int)
        return state

    def start_game(self, clients, pids, rid, seats=None, minutes=10):
        first, second = seats if seats is not None else (clients[0], clients[1])
        self.owner_mutation(first, rid, 'set_ready', [c for c in clients if c is not first], ready=True)
        second.send({'type':'set_ready','ready':True})
        expected = None
        for c in clients:
            before = self.receive_room_state(c, rid)
            self.assertIsNone(before['current_game'])
            self.assertEqual({p['pid']:p['ready'] for p in before['players']},
                             {pids[clients.index(first)]:True,pids[clients.index(second)]:True})
            event = c.receive()
            self.assertEqual(event.get('type'), 'game_started')
            self.assertEqual(event.get('rid'), rid)
            gid = event['gid']
            after = self.receive_room_state(c, rid)
            self.assertEqual(after['current_game'], gid)
            state = self.validate_game_state(c.receive(), gid, rid)
            self.assertEqual(state['settings'], {'minutes':minutes,'rated':False})
            self.assertEqual({state['white'],state['black']},
                             {pids[clients.index(first)],pids[clients.index(second)]})
            self.assertEqual(state['fen'], self.INITIAL_FEN)
            self.assertEqual(state['revision'], 0)
            self.assertTrue(state['white_turn'])
            self.assertIsNone(state['result'])
            self.assertIsNone(state['draw_offer'])
            self.assertEqual(state['black_time'], minutes * 60000)
            if expected is not None:
                self.assertEqual(state, expected)
            expected = state
            if c is second:
                self.assertEqual(c.receive(), {'type':'set_ready','success':True,'rid':rid})
        return expected

    def game_query(self, c, state):
        r = c.request({'type':'get_game_state','gid':state['gid']})
        self.assertIs(r.pop('success', None), True, r)
        self.assertEqual(r.pop('type'), 'get_game_state')
        r['type'] = 'game_state'
        self.validate_game_state(r, state['gid'], state['rid'])
        for key in ('gid','rid','settings','white','black','fen','white_turn','revision','training','draw_offer','result'):
            self.assertEqual(r[key], state[key], key)
        for key in ('white_time','black_time'):
            self.assertLessEqual(r[key], state[key])
        return r

    def history_query(self, c, state, expected_moves):
        r = c.request({'type':'get_game_history','gid':state['gid']})
        self.assertEqual(r.get('type'), 'get_game_history')
        self.assertIs(r.get('success'), True, r)
        self.assertEqual(r['gid'], state['gid'])
        self.assertEqual(r['revision'], state['revision'])
        self.assertEqual(r['ply'], len(expected_moves))
        self.assertEqual([m['uci'] for m in r['history']], expected_moves)
        prior = [state['settings']['minutes'] * 60000] * 2
        for m in r['history']:
            self.assertEqual(set(m), {'uci','white_time','black_time'})
            for i,k in enumerate(('white_time','black_time')):
                self.assertIs(type(m[k]), int)
                self.assertGreaterEqual(m[k], 0)
                self.assertLessEqual(m[k], prior[i])
                prior[i] = m[k]
        return r['history']

    def actor_for_turn(self, clients, pids, state):
        return clients[pids.index(state['white'] if state['white_turn'] else state['black'])]

    def receive_final(self, clients, state, outcome, reason, moves, actor=None, reply_type=None, reply=None, expired_member=None):
        final_state = final_room = final_message = None
        for c in clients:
            gs = self.validate_game_state(c.receive(), state['gid'], state['rid'])
            self.assertEqual(gs['result'], {'outcome':outcome,'reason':reason})
            self.assertIsNone(gs['draw_offer'])
            event = c.receive()
            self.assertEqual(event['type'], 'game_finished')
            self.assertEqual({k:event[k] for k in gs if k != 'type'},
                             {k:v for k,v in gs.items() if k != 'type'})
            self.assertIsNone(event['rating'])
            self.assertEqual(event['ply'], len(moves))
            self.assertEqual([m['uci'] for m in event['history']], moves)
            for m in event['history']:
                self.assertEqual(set(m), {'uci','white_time','black_time'})
                self.assertGreaterEqual(m['white_time'], 0)
                self.assertGreaterEqual(m['black_time'], 0)
            room = None
            if state['rid'] is not None:
                room = self.receive_room_state(c, state['rid'])
                self.assertIsNone(room['current_game'])
                self.assertTrue(all(not p['ready'] for p in room['players']))
            if final_state is not None:
                self.assertEqual(gs, final_state)
                self.assertEqual(event, final_message)
                self.assertEqual(room, final_room)
            final_state, final_room, final_message = gs, room, event
            if c is actor:
                self.assertEqual(c.receive(), reply if reply is not None else
                                 {'type':reply_type,'success':True,'gid':state['gid']})
        if expired_member is not None:
            pid, username = expired_member
            expired_room = None
            for c in clients:
                self.assert_room_event(c, 'player_left', state['rid'], pid, username)
                updated = self.receive_room_state(c, state['rid'])
                self.assertNotIn(pid, {m['pid'] for m in updated['members']})
                self.assertNotIn(pid, {p['pid'] for p in updated['players']})
                self.assertNotIn(pid, updated['waiting_queue'])
                self.assertIsNone(updated['current_game'])
                if expired_room is not None:
                    self.assertEqual(updated, expired_room)
                expired_room = updated
            final_room = expired_room
        for c in clients:
            for kind in ('get_game_state','get_game_history'):
                self.assert_error(c.request({'type':kind,'gid':state['gid']}),kind,'game_not_accessible')
        return final_state, final_room, final_message

    def play_move(self, clients, pids, state, uci, terminal=None, moves=None):
        actor = self.actor_for_turn(clients, pids, state)
        pid = pids[clients.index(actor)]
        gid = state['gid']
        rev = state['revision'] + 1
        actor.send({'type':'make_move','gid':gid,'revision':state['revision'],'uci':uci})
        updated = None
        for c in clients:
            event = c.receive()
            self.assertEqual({k:event[k] for k in ('type','gid','pid','uci','revision')},
                             {'type':'move_made','gid':gid,'pid':pid,'uci':uci,'revision':rev})
            self.assertGreaterEqual(event['white_time'], 0)
            self.assertGreaterEqual(event['black_time'], 0)
            if terminal is None:
                gs = self.validate_game_state(c.receive(),gid,state['rid'])
                self.assertIsNone(gs['result'])
                self.assertEqual(gs['revision'],rev)
                self.assertNotEqual(gs['fen'],state['fen'])
                self.assertNotEqual(gs['white_turn'],state['white_turn'])
                if updated is not None:
                    self.assertEqual(gs,updated)
                updated = gs
                if c is actor:
                    self.assertEqual(c.receive(),{'type':'make_move','success':True,'gid':gid,'revision':rev})
        if terminal is not None:
            return self.receive_final(clients,state,*terminal,moves,actor=actor,
                                      reply={'type':'make_move','success':True,'gid':gid,'revision':rev})
        return updated

    def resign_game(self, clients, pids, state, actor=None, moves=()):
        actor = actor if actor is not None else clients[pids.index(state['white'])]
        pid = pids[clients.index(actor)]
        outcome = 'black_win' if pid == state['white'] else 'white_win'
        actor.send({'type':'resign','gid':state['gid']})
        return self.receive_final(clients,state,outcome,'resignation',list(moves),actor,'resign')

    def draw_update(self, clients, state, actor, kind, offer, **fields):
        actor.send({'type':kind,'gid':state['gid'],**fields})
        updated = None
        for c in clients:
            gs = self.validate_game_state(c.receive(),state['gid'],state['rid'])
            self.assertEqual(gs['draw_offer'],offer)
            self.assertIsNone(gs['result'])
            self.assertEqual(gs['revision'],state['revision'])
            self.assertEqual(gs['fen'],state['fen'])
            if updated is not None:
                self.assertEqual(gs,updated)
            updated = gs
            if c is actor:
                self.assertEqual(c.receive(),{'type':kind,'success':True,'gid':state['gid']})
        return updated

    def test_54_automatic_start_and_consecutive_games(self):
        clients,pids,names,rid = self.game_room()
        gids = set()
        for _ in range(2):
            state = self.start_game(clients,pids,rid)
            self.assertNotIn(state['gid'],gids)
            gids.add(state['gid'])
            self.game_query(clients[0],state)
            self.history_query(clients[1],state,[])
            _,room,_ = self.resign_game(clients,pids,state)
            self.assert_seats(room,dict.fromkeys(pids,False))
        self.cleanup_game_room(clients,pids,names,rid)

    def test_55_legal_moves_and_history(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        moves = []
        for uci in ('e2e4','e7e5','g1f3','b8c6','f1c4','g8f6','e1g1'):
            moves.append(uci)
            state = self.play_move(clients,pids,state,uci)
            self.assertEqual(state['revision'],len(moves))
            for c in clients:
                self.game_query(c,state)
                self.history_query(c,state,moves)
        self.assertEqual(state['fen'].split()[0], 'r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/RNBQ1RK1')
        self.resign_game(clients,pids,state,moves=moves)
        self.cleanup_game_room(clients,pids,names,rid)

    def test_56_illegal_move_wrong_turn_stale_revision(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        white = clients[pids.index(state['white'])]
        black = clients[pids.index(state['black'])]
        for c, rev, uci, error in ((black,0,'e7e5','not_your_turn'),
                                  (white,1,'e2e4','stale_position'),
                                  (white,0,'e2e5','illegal_move'),
                                  (white,0,'garbage','illegal_move')):
            self.assert_error(c.request({'type':'make_move','gid':state['gid'],'revision':rev,'uci':uci}),
                              'make_move',error)
        self.game_query(white,state)
        self.history_query(black,state,[])
        state = self.play_move(clients,pids,state,'e2e4')
        self.assert_error(black.request({'type':'make_move','gid':state['gid'],'revision':0,'uci':'e7e5'}),
                          'make_move','stale_position')
        self.resign_game(clients,pids,state,moves=['e2e4'])
        self.cleanup_game_room(clients,pids,names,rid)

    def test_57_spectator_late_join_and_access_control(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        state = self.play_move(clients,pids,state,'e2e4')
        spectator,outsider,anon = self.client(),self.client(),self.client()
        spid = self.login(spectator,'LateSpectator')
        opid = self.login(outsider,'Outsider')
        other = self.create_room(outsider)
        for kind in ('get_game_state','get_game_history','make_move','resign','offer_draw','respond_draw','claim_draw'):
            req = {'type':kind,'gid':state['gid'],'pid':state['black'],'revision':state['revision'],'uci':'e7e5','accept':True}
            self.assert_error(outsider.request(req),kind,'game_not_accessible')
            self.assert_error(anon.request(req),kind,'not_logged_in')
        self.join_room(spectator,rid,spid,'LateSpectator',clients)
        clients.append(spectator); pids.append(spid); names.append('LateSpectator')
        self.game_query(spectator,state)
        self.history_query(spectator,state,['e2e4'])
        for kind,error in (('make_move','not_your_turn'),('resign','resign_failed'),('offer_draw','offer_draw_failed'),
                           ('respond_draw','respond_draw_failed'),('claim_draw','claim_draw_failed')):
            self.assert_error(spectator.request({'type':kind,'gid':state['gid'],'pid':state['black'],
                              'revision':state['revision'],'uci':'e7e5','accept':True}),kind,error)
        state = self.play_move(clients,pids,state,'e7e5')
        self.resign_game(clients,pids,state,moves=['e2e4','e7e5'])
        self.assertEqual(self.get_room_state(outsider)['rid'],other)
        self.cleanup_game_room(clients,pids,names,rid)
        self.leave_room(outsider,other,opid,'Outsider')

    def test_58_checkmate_settlement(self):
        clients,pids,names,rid = self.game_room(n=3)
        state = self.start_game(clients,pids,rid)
        moves = ['f2f3','e7e5','g2g4','d8h4']
        for uci in moves[:-1]:
            state = self.play_move(clients,pids,state,uci)
        final,room,event = self.play_move(clients,pids,state,moves[-1],('black_win','checkmate'),moves)
        self.assertEqual(final['revision'],4)
        self.assertTrue(final['white_turn'])
        self.assert_seats(room,dict.fromkeys(pids[:2],False))
        self.cleanup_game_room(clients,pids,names,rid)

    def test_59_draw_offer_decline_move_cancel_accept(self):
        clients,pids,names,rid = self.game_room(n=3)
        state = self.start_game(clients,pids,rid)
        a,b,c = clients
        state = self.draw_update(clients,state,a,'offer_draw',pids[0])
        self.assert_error(a.request({'type':'respond_draw','gid':state['gid'],'accept':True}),
                          'respond_draw','respond_draw_failed')
        self.assert_error(b.request({'type':'offer_draw','gid':state['gid']}),'offer_draw','offer_draw_failed')
        self.assert_error(c.request({'type':'respond_draw','gid':state['gid'],'accept':True}),
                          'respond_draw','respond_draw_failed')
        state = self.draw_update(clients,state,b,'respond_draw',None,accept=False)
        white = clients[pids.index(state['white'])]; black = clients[pids.index(state['black'])]
        state = self.draw_update(clients,state,black,'offer_draw',state['black'])
        state = self.play_move(clients,pids,state,'e2e4')
        self.assertIsNone(state['draw_offer'])
        state = self.draw_update(clients,state,white,'offer_draw',state['white'])
        black.send({'type':'respond_draw','gid':state['gid'],'accept':True})
        self.receive_final(clients,state,'draw','draw_agreement',['e2e4'],black,'respond_draw')
        self.cleanup_game_room(clients,pids,names,rid)

    def test_60_threefold_claim_current_position(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        white = clients[pids.index(state['white'])]
        self.assert_error(white.request({'type':'claim_draw','gid':state['gid'],'revision':0}),
                          'claim_draw','claim_draw_failed')
        moves = ['g1f3','g8f6','f3g1','f6g8'] * 2
        for uci in moves:
            state = self.play_move(clients,pids,state,uci)
        white.send({'type':'claim_draw','gid':state['gid'],'revision':state['revision']})
        final,_,_ = self.receive_final(clients,state,'draw','threefold_repetition',moves,white,'claim_draw')
        self.assertEqual(final['fen'],state['fen'])
        self.assertEqual(final['revision'],state['revision'])
        self.cleanup_game_room(clients,pids,names,rid)

    def test_61_threefold_claim_intended_move(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        moves = (['g1f3','g8f6','f3g1','f6g8'] * 2)[:-1]
        for uci in moves:
            state = self.play_move(clients,pids,state,uci)
        black = self.actor_for_turn(clients,pids,state)
        for rev,uci in ((state['revision']-1,'f6g8'),(state['revision'],'f6f8')):
            self.assert_error(black.request({'type':'claim_draw','gid':state['gid'],'revision':rev,'uci':uci}),
                              'claim_draw','claim_draw_failed')
        black.send({'type':'claim_draw','gid':state['gid'],'revision':state['revision'],'uci':'f6g8'})
        final,_,_ = self.receive_final(clients,state,'draw','threefold_repetition',moves,black,'claim_draw')
        self.assertEqual(final['fen'],state['fen'])
        self.assertEqual(final['revision'],state['revision'])
        self.cleanup_game_room(clients,pids,names,rid)

    def test_62_guest_rated_game_does_not_start(self):
        clients,pids,names,rid = self.game_room(rated=True)
        a,b = clients
        self.owner_mutation(a,rid,'set_ready',(b,),ready=True)
        state = self.owner_mutation(b,rid,'set_ready',(a,),ready=True)
        self.assert_seats(state,dict.fromkeys(pids,True))
        self.assertEqual(self.get_room_state(a),state)
        self.owner_mutation(a,rid,'change_game_settings',(b,),minutes=10,rated=False)
        state = self.start_game(clients,pids,rid)
        self.resign_game(clients,pids,state)
        self.cleanup_game_room(clients,pids,names,rid)

    def test_63_arena_winner_stays_and_streak(self):
        clients,pids,names,rid = self.game_room(n=4,mode='arena')
        a,b,c,d = clients
        pa,pb,pc,pd = pids
        state = self.start_game(clients,pids,rid)
        _,room,_ = self.resign_game(clients,pids,state,actor=b)
        self.assert_seats(room,{pa:False,pc:False},[pd])
        self.assertEqual(room['arena']['champion'],pa)
        self.assertEqual(room['arena']['win_streak'],1)
        state = self.start_game(clients,pids,rid,seats=(a,c))
        _,room,_ = self.resign_game(clients,pids,state,actor=c)
        self.assert_seats(room,{pa:False,pd:False})
        self.assertEqual(room['arena']['champion'],pa)
        self.assertEqual(room['arena']['win_streak'],2)
        self.assertEqual(room['arena']['highest_win_streak'],2)
        self.assertEqual(room['arena']['total_defenses'],1)
        self.cleanup_game_room(clients,pids,names,rid)

    def test_64_rotation_queue_settlement(self):
        clients,pids,names,rid = self.game_room(n=4,mode='rotation')
        state = self.start_game(clients,pids,rid)
        _,room,_ = self.resign_game(clients,pids,state)
        self.assertEqual(set(room['waiting_queue']),set(pids[:2]))
        self.assert_seats(room,dict.fromkeys(pids[2:],False),room['waiting_queue'])
        old_queue = room['waiting_queue'][:]
        state = self.start_game(clients,pids,rid,seats=tuple(clients[2:]))
        _,room,_ = self.resign_game(clients,pids,state)
        self.assert_seats(room,dict.fromkeys(old_queue,False),room['waiting_queue'])
        self.assertEqual(set(room['waiting_queue']),set(pids[2:]))
        self.cleanup_game_room(clients,pids,names,rid)

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1','optional real 60-second clock test')
    def test_65_idle_clock_timeout(self):
        clients,pids,names,rid = self.game_room(minutes=1)
        state = self.start_game(clients,pids,rid,minutes=1)
        for c in clients:
            c.sock.settimeout(75)
        try:
            final,room,_ = self.receive_final(clients,state,'black_win','timeout',[])
            self.assertEqual(final['white_time'],0)
            self.assertEqual(final['black_time'],60000)
            self.assert_seats(room,dict.fromkeys(pids,False))
        finally:
            for c in clients:
                c.sock.settimeout(TIMEOUT)
        self.cleanup_game_room(clients,pids,names,rid)

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1','optional real 60-second disconnect test')
    def test_66_disconnect_forfeit_before_clock_timeout(self):
        clients,pids,names,rid = self.game_room(minutes=3)
        state = self.start_game(clients,pids,rid,minutes=3)
        wi = pids.index(state['white']); bi = pids.index(state['black'])
        white, black = clients[wi], clients[bi]
        white.close()
        offline = self.receive_room_state(black,rid)
        self.assertEqual(offline['current_game'],state['gid'])
        self.assertFalse(next(m['online'] for m in offline['members'] if m['pid']==pids[wi]))
        self.assertEqual({p['pid'] for p in offline['players']},set(pids))
        black.sock.settimeout(75)
        try:
            final,room,_ = self.receive_final([black],state,'black_win','disconnect',[],
                                             expired_member=(pids[wi],names[wi]))
            self.assertGreater(final['white_time'],0)
            self.assertEqual(final['black_time'],180000)
            self.assertEqual(room['owner'],pids[bi])
            self.assertEqual([m['pid'] for m in room['members']],[pids[bi]])
            self.assert_seats(room,{pids[bi]:False})
            self.assertEqual(self.get_room_state(black),room)
        finally:
            black.sock.settimeout(TIMEOUT)
        self.leave_room(black,rid,pids[bi],names[bi])
        self.assertNotIn(rid,self.room_list(black))

    def test_67_active_game_room_mutation_restrictions(self):
        clients,pids,names,rid = self.game_room(n=3,mode='manual')
        state = self.start_game(clients,pids,rid)
        a,b,c = clients
        for req,error in (({'type':'set_ready','ready':False},'set_ready_failed'),
                          ({'type':'change_room_mode','mode':'rotation'},'change_room_mode_failed'),
                          ({'type':'change_game_settings','minutes':5,'rated':False},'change_game_settings_failed'),
                          ({'type':'assign_players','p1':pids[0],'p2':pids[2]},'assign_players_failed'),
                          ({'type':'logout'},'player_busy')):
            self.assert_error(a.request(req),req['type'],error)
        self.game_query(a,state)
        self.resign_game(clients,pids,state)
        self.cleanup_game_room(clients,pids,names,rid)

    def test_68_game_request_validation(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        a = clients[0]
        kinds = ('get_game_state','get_game_history','make_move','resign','offer_draw','respond_draw','claim_draw')
        for kind in kinds:
            for bad in (-1,1.0,'1',True,None,2**64):
                with self.subTest(kind=kind,gid=bad):
                    self.assert_error(a.request({'type':kind,'gid':bad,'revision':0,'uci':'e2e4','accept':True}),kind,'invalid_gid')
            self.assert_error(a.request({'type':kind,'revision':0,'uci':'e2e4','accept':True}),'error','invalid_request')
        for kind in ('make_move','claim_draw'):
            for bad in (-1,0.0,'0',True,None,2**64):
                self.assert_error(a.request({'type':kind,'gid':state['gid'],'revision':bad,'uci':'e2e4'}),kind,'invalid_revision')
        for req in ({'type':'make_move','revision':0,'uci':42},
                    {'type':'make_move','revision':0},
                    {'type':'claim_draw','revision':0,'uci':[]},
                    {'type':'respond_draw','accept':'true'}):
            self.assert_error(a.request({**req,'gid':state['gid']}),'error','invalid_request')
        self.game_query(a,state)
        self.history_query(a,state,[])
        self.resign_game(clients,pids,state)
        self.cleanup_game_room(clients,pids,names,rid)

    def test_69_rotation_skips_offline_queue_member(self):
        clients,pids,names,rid = self.game_room(n=4,mode='rotation')
        state = self.start_game(clients,pids,rid)
        clients[2].close()
        live = [clients[i] for i in (0,1,3)]
        live_pids = [pids[i] for i in (0,1,3)]
        room = self.receive_room_state(live[0],rid)
        for c in live[1:]:
            self.assertEqual(self.receive_room_state(c,rid),room)
        self.assertFalse(next(m['online'] for m in room['members'] if m['pid']==pids[2]))
        self.assertEqual(room['waiting_queue'],[pids[3]])
        self.assertEqual(room['current_game'],state['gid'])
        _,room,_ = self.resign_game(live,live_pids,state)
        seated = {p['pid'] for p in room['players']}
        self.assertIn(pids[3],seated)
        self.assertNotIn(pids[2],seated | set(room['waiting_queue']))
        self.assertEqual(len(seated),2)
        self.assertEqual(seated | set(room['waiting_queue']),set(live_pids))
        self.cleanup_game_room(live,live_pids,[names[i] for i in (0,1,3)],rid)

    def test_70_fivefold_repetition_auto_draw(self):
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        moves = ['g1f3','g8f6','f3g1','f6g8'] * 4
        for uci in moves[:-1]:
            state = self.play_move(clients,pids,state,uci)
        final,room,_ = self.play_move(clients,pids,state,moves[-1],('draw','fivefold_repetition'),moves)
        self.assertEqual(final['revision'],16)
        self.assert_seats(room,dict.fromkeys(pids,False))
        self.cleanup_game_room(clients,pids,names,rid)


    # Session lifecycle: heartbeat is not implemented in this checkpoint.
    def test_71_disconnect_resets_ready_preserves_seat(self):
        clients,pids,names,rid = self.game_room(n=3)
        a,b,c = clients
        pa,pb,pc = pids
        self.owner_mutation(a,rid,'set_ready',(b,c),ready=True)
        a.close()
        room = self.receive_room_state(b,rid)
        self.assertEqual(self.receive_room_state(c,rid),room)
        self.assertEqual(room['owner'],pa)
        self.assertEqual({m['pid']:m['online'] for m in room['members']},
                         {pa:False,pb:True,pc:True})
        self.assert_seats(room,{pa:False,pb:False})
        room = self.owner_mutation(b,rid,'set_ready',(c,),ready=True)
        self.assert_seats(room,{pa:False,pb:True})
        self.assertEqual(self.get_room_state(b),room)
        self.assert_error(c.request({'type':'take_seat'}),'take_seat','take_seat_failed')
        self.leave_room(c,rid,pc,names[2],(b,))
        self.leave_room(b,rid,pb,names[1])

    def test_72_disconnect_queue_removal_and_online_fifo(self):
        for mode in ('arena','rotation'):
            with self.subTest(mode=mode):
                clients,pids,names,rid = self.game_room(n=5,mode=mode)
                a,b,c,d,e = clients
                pa,pb,pc,pd,pe = pids
                c.close()
                live = [a,b,d,e]
                room = self.receive_room_state(a,rid)
                for observer in live[1:]:
                    self.assertEqual(self.receive_room_state(observer,rid),room)
                self.assertFalse(next(m['online'] for m in room['members'] if m['pid']==pc))
                self.assert_seats(room,{pa:False,pb:False},[pd,pe])
                room = self.owner_mutation(b,rid,'leave_seat',(a,d,e))
                self.assert_seats(room,{pa:False,pd:False},[pe])
                self.assertEqual(self.get_room_state(e),room)
                self.cleanup_game_room(live,[pa,pb,pd,pe],
                                       [names[i] for i in (0,1,3,4)],rid)

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1',
                         'optional real 60-second room expiration test')
    def test_73_expired_owner_seat_fill_and_empty_room_deletion(self):
        clients,pids,names,rid = self.game_room(n=3,mode='rotation')
        a,b,c = clients
        pa,pb,pc = pids
        # A separate solo room should disappear upon expiration of its only member.
        solo = self.client()
        self.login(solo,'Solo')
        solo_rid = self.create_room(solo)
        self.assertIn(solo_rid,self.room_list(b))
        solo.close()
        started = time.monotonic()
        a.close()
        offline = self.receive_room_state(b,rid)
        self.assertEqual(self.receive_room_state(c,rid),offline)
        self.assertEqual(offline['owner'],pa)
        self.assert_seats(offline,{pa:False,pb:False},[pc])
        for observer in (b,c):
            observer.sock.settimeout(75)
        try:
            room = None
            for observer in (b,c):
                self.assert_room_event(observer,'player_left',rid,pa,names[0])
                updated = self.receive_room_state(observer,rid)
                self.assertNotIn(pa,{m['pid'] for m in updated['members']})
                self.assertIn(updated['owner'],{pb,pc})
                self.assert_seats(updated,{pb:False,pc:False})
                if room is not None:
                    self.assertEqual(updated,room)
                room = updated
            self.assertGreaterEqual(time.monotonic()-started,59)
        finally:
            for observer in (b,c):
                observer.sock.settimeout(TIMEOUT)
        self.assertEqual(self.get_room_state(b),room)
        deadline = time.monotonic()+TIMEOUT
        while solo_rid in self.room_list(b):
            self.assertLess(time.monotonic(),deadline,'Empty expired room not removed')
            time.sleep(.05)
        self.cleanup_game_room([b,c],[pb,pc],names[1:],rid)
        self.assertNotIn(rid,self.room_list(b))


    # Matchmaking integration (MVP; registered/rated success awaits DB login).
    def enqueue_matchmaking(self, c, minutes=5, mode='random', **extra):
        self.assertEqual(c.request({'type':'join_matchmaking','mode':mode,
                                    'minutes':minutes,**extra}),
                         {'type':'join_matchmaking','success':True,
                          'mode':mode,'minutes':minutes})

    def cancel_matchmaking(self, c, **extra):
        self.assertEqual(c.request({'type':'leave_matchmaking',**extra}),
                         {'type':'leave_matchmaking','success':True})

    def receive_direct_start(self, clients, pids, minutes=5):
        expected = None
        for c in clients:
            event = c.receive()
            self.assertEqual(set(event), {'type','rid','gid'})
            self.assertEqual(event['type'], 'game_started')
            self.assertIsNone(event['rid'])
            self.assertIs(type(event['gid']), int)
            state = self.validate_game_state(c.receive(),event['gid'],None)
            self.assertEqual(state['settings'],{'minutes':minutes,'rated':False})
            self.assertEqual({state['white'],state['black']},set(pids))
            self.assertEqual(state['fen'],self.INITIAL_FEN)
            self.assertEqual(state['revision'],0)
            self.assertTrue(state['white_turn'])
            self.assertIsNone(state['result'])
            self.assertIsNone(state['draw_offer'])
            self.assertEqual(state['black_time'],minutes*60000)
            if expected is not None:
                self.assertEqual(state,expected)
            expected = state
        return expected

    def start_direct_game(self, clients, pids, minutes=5):
        for c in clients:
            self.enqueue_matchmaking(c,minutes)
        return self.receive_direct_start(clients,pids,minutes)

    def test_74_matchmaking_join_cancel_and_lobby_restrictions(self):
        a,b = self.client(),self.client()
        pa,pb = self.login(a,'QueueA'),self.login(b,'QueueB')
        rid = self.create_room(b)
        self.enqueue_matchmaking(a,3)
        self.assert_error(a.request({'type':'join_matchmaking','mode':'random','minutes':3}),
                          'join_matchmaking','player_busy')
        self.assert_error(a.request(self.room_request()),'create_room','player_busy')
        self.assert_error(a.request({'type':'join_room','rid':rid}),'join_room','player_busy')
        self.assert_error(a.request({'type':'logout'}),'logout','player_busy')
        self.assert_error(b.request({'type':'join_matchmaking','mode':'random','minutes':3}),
                          'join_matchmaking','player_busy')
        self.assert_error(b.request({'type':'leave_matchmaking','pid':pa}),
                          'leave_matchmaking','leave_matchmaking_failed')
        self.cancel_matchmaking(a,pid=pb)
        self.assert_error(a.request({'type':'leave_matchmaking'}),
                          'leave_matchmaking','leave_matchmaking_failed')
        self.join_room(a,rid,pa,'QueueA',(b,))
        self.leave_room(a,rid,pa,'QueueA',(b,))
        self.leave_room(b,rid,pb,'QueueB')
        self.assertIs(a.request({'type':'logout'}).get('success'),True)

    def test_75_matchmaking_validation_and_rated_guest_rejection(self):
        anon,c = self.client(),self.client()
        valid = {'type':'join_matchmaking','mode':'random','minutes':5}
        self.assert_error(anon.request(valid),'join_matchmaking','not_logged_in')
        self.assert_error(anon.request({'type':'leave_matchmaking'}),
                          'leave_matchmaking','not_logged_in')
        self.login(c,'Validation')
        for mode in ('invalid','RANDOM',''):
            self.assert_error(c.request({**valid,'mode':mode}),
                              'join_matchmaking','invalid_matchmaking_type')
        for mode in (None,True,1,[],{}):
            self.assert_error(c.request({**valid,'mode':mode}),'error','invalid_request')
        for minutes in (0,2,4,15,-1,5.0,'5',True,None,2**64):
            self.assert_error(c.request({**valid,'minutes':minutes}),
                              'join_matchmaking','invalid_minutes')
        for missing in ('mode','minutes'):
            self.assert_error(c.request({k:v for k,v in valid.items() if k!=missing}),
                              'error','invalid_request')
        self.assert_error(c.request({**valid,'mode':'rated','uid':1,'rating':1200}),
                          'join_matchmaking','registered_account_required')
        self.assert_error(c.request({'type':'leave_matchmaking'}),
                          'leave_matchmaking','leave_matchmaking_failed')
        self.enqueue_matchmaking(c)
        self.cancel_matchmaking(c)

    def test_76_matchmaking_clears_private_join_requests(self):
        a,b = self.client(),self.client()
        pa,pb = self.login(a,'PrivateOwner'),self.login(b,'Applicant')
        rid = self.create_room(a,is_private=True)
        self.submit_join_request(b,a,rid,pb,'Applicant')
        self.enqueue_matchmaking(b)
        self.assertEqual(self.pending_requests(a,rid),{})
        self.assert_error(a.request({'type':'approve_join_request','pid':pb}),
                          'approve_join_request','applicant_busy')
        self.cancel_matchmaking(b)
        self.assertEqual(self.pending_requests(a,rid),{})
        self.submit_join_request(b,a,rid,pb,'Applicant')
        self.approve_request(a,b,rid,pb,'Applicant')
        self.leave_room(b,rid,pb,'Applicant',(a,))
        self.leave_room(a,rid,pa,'PrivateOwner')

    def test_77_direct_game_moves_history_resignation_and_rematch(self):
        clients = [self.client(),self.client()]
        pids = [self.login(c,'Direct'+str(i)) for i,c in enumerate(clients)]
        outsider = self.client(); self.login(outsider,'Outsider')
        gids = set()
        for _ in range(2):
            state = self.start_direct_game(clients,pids,5)
            gid = state['gid']
            self.assertNotIn(gid,gids); gids.add(gid)
            for c in clients:
                self.assert_error(c.request({'type':'get_room_state'}),
                                  'get_room_state','not_in_room')
                self.assert_error(c.request({'type':'leave_matchmaking'}),
                                  'leave_matchmaking','leave_matchmaking_failed')
                self.assert_error(c.request({'type':'join_matchmaking','mode':'random','minutes':5}),
                                  'join_matchmaking','player_busy')
                self.assert_error(c.request(self.room_request()),'create_room','player_busy')
                self.assert_error(c.request({'type':'logout'}),'logout','player_busy')
                self.game_query(c,state)
                self.history_query(c,state,[])
            for kind in ('get_game_state','get_game_history','make_move','resign','offer_draw'):
                self.assert_error(outsider.request({'type':kind,'gid':gid,'revision':0,'uci':'e2e4'}),
                                  kind,'game_not_accessible')
            moves = ['e2e4','e7e5','g1f3']
            for uci in moves:
                state = self.play_move(clients,pids,state,uci)
            self.history_query(clients[1],state,moves)
            final,room,event = self.resign_game(clients,pids,state,moves=moves)
            self.assertIsNone(room)
            self.assertIsNone(event['rid'])
            self.assertIsNone(event['rating'])
            self.assertEqual(final['revision'],len(moves))
            # Outsider must not receive any game broadcasts.
            self.room_list(outsider)
        for c in clients:
            self.assertIs(c.request({'type':'logout'}).get('success'),True)

    def test_78_matchmaking_time_control_isolation_and_cancel(self):
        a,b,c,d = clients = [self.client() for _ in range(4)]
        pa,pb,pc,pd = pids = [self.login(x,'Time'+str(i)) for i,x in enumerate(clients)]
        self.enqueue_matchmaking(a,1)
        self.enqueue_matchmaking(b,5)
        # If incorrectly paired across time controls, a pending game event
        # will violate the exact cancellation response below.
        self.cancel_matchmaking(a)
        self.enqueue_matchmaking(c,5)
        first = self.receive_direct_start([b,c],[pb,pc],5)
        self.enqueue_matchmaking(a,1)
        self.enqueue_matchmaking(d,1)
        second = self.receive_direct_start([a,d],[pa,pd],1)
        self.assertNotEqual(first['gid'],second['gid'])
        self.assert_error(a.request({'type':'get_game_state','gid':first['gid']}),
                          'get_game_state','game_not_accessible')
        self.assert_error(b.request({'type':'get_game_history','gid':second['gid']}),
                          'get_game_history','game_not_accessible')
        self.resign_game([b,c],[pb,pc],first)
        self.game_query(a,second)
        self.resign_game([a,d],[pa,pd],second)

    def test_79_matchmaking_disconnect_removes_queue_entry(self):
        old = self.client(); old_pid = self.login(old,'DisconnectedQueue')
        self.enqueue_matchmaking(old,3)
        old.sock.shutdown(socket.SHUT_RDWR)
        old.close()
        # Allow the server to process EOF and deferred cleanup; queue status
        # is not exposed by the public protocol at this checkpoint.
        time.sleep(.3)
        a,b = self.client(),self.client()
        pa,pb = self.login(a,'ReplacementA'),self.login(b,'ReplacementB')
        self.enqueue_matchmaking(a,3)
        self.enqueue_matchmaking(b,3)
        state = self.receive_direct_start([a,b],[pa,pb],3)
        self.assertNotIn(old_pid,{state['white'],state['black']})
        self.resign_game([a,b],[pa,pb],state)

    def test_80_direct_game_draw_agreement(self):
        clients = [self.client(),self.client()]
        pids = [self.login(c,'Draw'+str(i)) for i,c in enumerate(clients)]
        state = self.start_direct_game(clients,pids,10)
        white = clients[pids.index(state['white'])]
        black = clients[pids.index(state['black'])]
        state = self.draw_update(clients,state,white,'offer_draw',state['white'])
        state = self.draw_update(clients,state,black,'respond_draw',None,accept=False)
        state = self.draw_update(clients,state,black,'offer_draw',state['black'])
        white.send({'type':'respond_draw','gid':state['gid'],'accept':True})
        final,room,event = self.receive_final(clients,state,'draw','draw_agreement',[],white,'respond_draw')
        self.assertIsNone(room)
        self.assertEqual(final['revision'],0)
        self.assertIsNone(event['rating'])

    def test_81_direct_game_checkmate_and_room_reentry(self):
        clients = [self.client(),self.client()]
        pids = [self.login(c,'Mate'+str(i)) for i,c in enumerate(clients)]
        state = self.start_direct_game(clients,pids,5)
        moves = ['f2f3','e7e5','g2g4','d8h4']
        for uci in moves[:-1]:
            state = self.play_move(clients,pids,state,uci)
        final,room,event = self.play_move(clients,pids,state,moves[-1],('black_win','checkmate'),moves)
        self.assertIsNone(room)
        self.assertEqual(final['revision'],4)
        a,b = clients; pa,pb = pids
        rid = self.create_room(a)
        self.join_room(b,rid,pb,'Mate1',(a,))
        self.leave_room(b,rid,pb,'Mate1',(a,))
        self.leave_room(a,rid,pa,'Mate0')

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1',
                         'optional real 60-second direct game disconnect test')
    def test_82_direct_game_disconnect_forfeit(self):
        clients = [self.client(),self.client()]
        pids = [self.login(c,'DirectDisconnect'+str(i)) for i,c in enumerate(clients)]
        state = self.start_direct_game(clients,pids,3)
        white = clients[pids.index(state['white'])]
        black = clients[pids.index(state['black'])]
        white.close()
        black.sock.settimeout(75)
        try:
            final,room,event = self.receive_final([black],state,'black_win','disconnect',[])
            self.assertIsNone(room)
            self.assertGreater(final['white_time'],0)
            self.assertEqual(final['black_time'],180000)
            self.assertIsNone(event['rid'])
        finally:
            black.sock.settimeout(TIMEOUT)
        self.enqueue_matchmaking(black)
        self.cancel_matchmaking(black)


    # Final core MVP: room chat and matchmaking state query.
    def test_83_room_chat_broadcast_and_room_isolation(self):
        a,b,c,d = [self.client() for _ in range(4)]
        pa,pb,pc,pd = [self.login(x,n) for x,n in zip((a,b,c,d),('Alice','Bob','Spectator','Outsider'))]
        rid = self.create_room(a)
        self.join_room(b,rid,pb,'Bob',(a,))
        self.join_room(c,rid,pc,'Spectator',(a,b))
        other_rid = self.create_room(d)
        for sender,pid,name,message in ((a,pa,'Alice','Good luck!'),
                                        (c,pc,'Spectator','加油！\nNice move!')):
            sender.send({'type':'room_chat','message':message,
                         'pid':pd,'rid':other_rid,'username':'Forged'})
            expected = {'type':'chat_message','rid':rid,'pid':pid,
                        'username':name,'message':message}
            for member in (a,b,c):
                self.assertEqual(member.receive(),expected)
                if member is sender:
                    self.assertEqual(member.receive(),{'type':'room_chat','success':True})
            # A normal query must be the next message in the unrelated room.
            self.get_room_state(d)
        self.leave_room(c,rid,pc,'Spectator',(a,b))
        self.leave_room(b,rid,pb,'Bob',(a,))
        self.leave_room(a,rid,pa,'Alice')
        self.leave_room(d,other_rid,pd,'Outsider')

    def test_84_room_chat_validation_and_membership(self):
        a,b,anon = self.client(),self.client(),self.client()
        pa,pb = self.login(a,'Owner'),self.login(b,'Applicant')
        rid = self.create_room(a,is_private=True)
        self.assert_error(anon.request({'type':'room_chat','message':'hello'}),
                          'room_chat','not_logged_in')
        self.assert_error(b.request({'type':'room_chat','message':'hello','rid':rid}),
                          'room_chat','not_in_room')
        self.submit_join_request(b,a,rid,pb,'Applicant')
        self.assert_error(b.request({'type':'room_chat','message':'hello'}),
                          'room_chat','not_in_room')
        for message in ('','a'*1025,'棋'*342):
            self.assert_error(a.request({'type':'room_chat','message':message}),
                              'room_chat','invalid_message')
        for request in ({'type':'room_chat'}, {'type':'room_chat','message':None},
                        {'type':'room_chat','message':123}, {'type':'room_chat','message':[]}):
            self.assert_error(a.request(request),'error','invalid_request')
        # Exactly 1024 UTF-8 bytes is permitted; unapproved applicants cannot see it.
        message = '棋'*341+'a'
        self.assertEqual(len(message.encode('utf-8')),1024)
        a.send({'type':'room_chat','message':message})
        self.assertEqual(a.receive(),{'type':'chat_message','rid':rid,'pid':pa,
                                      'username':'Owner','message':message})
        self.assertEqual(a.receive(),{'type':'room_chat','success':True})
        self.room_list(b)
        # Rejection notifies the applicant, so drain that event before cleanup.
        a.send({'type':'reject_join_request','pid':pb})
        self.assertEqual(b.receive(),{'type':'join_request_rejected','rid':rid})
        self.assertEqual(a.receive(),{'type':'reject_join_request','success':True,'rid':rid,'pid':pb})
        self.leave_room(a,rid,pa,'Owner')

    def test_85_matchmaking_state_query_lifecycle(self):
        a,b,anon = self.client(),self.client(),self.client()
        pa,pb = self.login(a,'QueryA'),self.login(b,'QueryB')
        request = {'type':'get_matchmaking_state'}
        idle = {'type':'get_matchmaking_state','success':True,'queued':False}
        self.assert_error(anon.request(request),'get_matchmaking_state','not_logged_in')
        self.assertEqual(a.request(request),idle)
        self.enqueue_matchmaking(a,5)
        queued = {'type':'get_matchmaking_state','success':True,'queued':True,
                  'mode':'random','minutes':5}
        self.assertEqual(a.request(request),queued)
        self.assertEqual(b.request({**request,'pid':pa}),idle)
        self.cancel_matchmaking(a)
        self.assertEqual(a.request(request),idle)
        self.enqueue_matchmaking(a,3)
        self.assertEqual(a.request(request),{**queued,'minutes':3})
        self.enqueue_matchmaking(b,3)
        state = self.receive_direct_start([a,b],[pa,pb],3)
        for c in (a,b):
            self.assertEqual(c.request(request),idle)
        self.resign_game([a,b],[pa,pb],state)
        for c in (a,b):
            self.assertEqual(c.request(request),idle)

    # Arena daily statistics and direct-game rematch integration.
    def test_86_arena_daily_statistics_accumulation(self):
        clients,pids,names,rid = self.game_room(n=4,mode='arena')
        a,b,c,d = clients
        pa,pb,pc,pd = pids
        state = self.start_game(clients,pids,rid)
        _,room,_ = self.resign_game(clients,pids,state,actor=b)
        self.assertEqual(room['arena'], {'champion':pa,'win_streak':1,
            'daily_streak':1,'daily_highest_streak':1,'daily_champion':pa,
            'highest_win_streak':1,'record_holder':pa,'total_defenses':0})
        state = self.start_game(clients,pids,rid,seats=(a,c))
        _,room,_ = self.resign_game(clients,pids,state,actor=c)
        self.assertEqual(room['arena'], {'champion':pa,'win_streak':2,
            'daily_streak':2,'daily_highest_streak':2,'daily_champion':pa,
            'highest_win_streak':2,'record_holder':pa,'total_defenses':1})
        state = self.start_game(clients,pids,rid,seats=(a,d))
        state = self.draw_update(clients,state,a,'offer_draw',pa)
        d.send({'type':'respond_draw','gid':state['gid'],'accept':True})
        _,after,_ = self.receive_final(clients,state,'draw','draw_agreement',[],d,'respond_draw')
        self.assertEqual(after['arena'],room['arena'])
        self.assert_seats(after,{pa:False,pd:False})
        state = self.start_game(clients,pids,rid,seats=(a,d))
        _,room,_ = self.resign_game(clients,pids,state,actor=a)
        self.assertEqual(room['arena'], {'champion':pd,'win_streak':1,
            'daily_streak':1,'daily_highest_streak':2,'daily_champion':pa,
            'highest_win_streak':2,'record_holder':pa,'total_defenses':1})
        self.cleanup_game_room(clients,pids,names,rid)

    def rematch_pair(self, minutes=5):
        a,b = clients = [self.client(),self.client()]
        pids = [self.login(a,'RematchA'),self.login(b,'RematchB')]
        state = self.start_direct_game(clients,pids,minutes)
        self.resign_game(clients,pids,state)
        return clients,pids,state

    def request_rematch(self, requester, opponent, gid, pid, username):
        requester.send({'type':'request_rematch','gid':gid})
        self.assertEqual(opponent.receive(), {'type':'rematch_request','gid':gid,
                                              'pid':pid,'username':username})
        self.assertEqual(requester.receive(), {'type':'request_rematch','success':True,'gid':gid})

    def test_87_direct_rematch_accept_and_consecutive_games(self):
        clients,pids,state = self.rematch_pair(3)
        a,b = clients
        old_gids = {state['gid']}
        for _ in range(2):
            gid = state['gid']
            self.request_rematch(a,b,gid,pids[0],'RematchA')
            b.send({'type':'respond_rematch','gid':gid,'accept':True})
            state = self.receive_direct_start(clients,pids,3)
            self.assertNotIn(state['gid'],old_gids)
            old_gids.add(state['gid'])
            self.assertEqual(b.receive(), {'type':'respond_rematch','success':True,
                                           'gid':gid,'new_gid':state['gid']})
            self.assert_error(a.request({'type':'request_rematch','gid':gid}),
                              'request_rematch','rematch_not_available')
            self.history_query(a,state,[])
            state = self.play_move(clients,pids,state,'e2e4')
            self.resign_game(clients,pids,state,moves=['e2e4'])
        for c in clients:
            self.assertEqual(c.request({'type':'logout'}),{'type':'logout','success':True})

    def test_88_rematch_decline_and_replay_rejection(self):
        clients,pids,state = self.rematch_pair()
        a,b = clients; gid = state['gid']
        self.request_rematch(a,b,gid,pids[0],'RematchA')
        b.send({'type':'respond_rematch','gid':gid,'accept':False})
        self.assertEqual(a.receive(),{'type':'rematch_rejected','gid':gid})
        self.assertEqual(b.receive(),{'type':'respond_rematch','success':True,'gid':gid})
        for c in clients:
            self.assert_error(c.request({'type':'request_rematch','gid':gid}),
                              'request_rematch','rematch_not_available')
            self.assert_error(c.request({'type':'respond_rematch','gid':gid,'accept':True}),
                              'respond_rematch','rematch_not_available')
        self.enqueue_matchmaking(a)
        self.cancel_matchmaking(a)

    def test_89_rematch_authorization_validation_and_duplicate_offer(self):
        clients,pids,state = self.rematch_pair()
        a,b = clients; gid = state['gid']
        outsider,anon = self.client(),self.client()
        po = self.login(outsider,'Outsider')
        for kind in ('request_rematch','respond_rematch'):
            req = {'type':kind,'gid':gid,'accept':True}
            self.assert_error(anon.request(req),kind,'not_logged_in')
            self.assert_error(outsider.request({**req,'pid':pids[0]}),kind,'rematch_not_available')
            for invalid in (-1,1.5,'bad',None,True):
                self.assert_error(a.request({**req,'gid':invalid}),kind,'invalid_gid')
            self.assert_error(a.request({'type':kind}),'error','invalid_request')
        self.assert_error(b.request({'type':'respond_rematch','gid':gid,'accept':True}),
                          'respond_rematch','rematch_not_available')
        self.request_rematch(a,b,gid,pids[0],'RematchA')
        for c in clients:
            self.assert_error(c.request({'type':'request_rematch','gid':gid}),
                              'request_rematch','rematch_already_requested')
        self.assert_error(a.request({'type':'respond_rematch','gid':gid,'accept':True}),
                          'respond_rematch','rematch_not_available')
        self.assert_error(outsider.request({'type':'respond_rematch','gid':gid,'accept':True}),
                          'respond_rematch','rematch_not_available')
        for invalid in (None,1,'true',[]):
            self.assert_error(b.request({'type':'respond_rematch','gid':gid,'accept':invalid}),
                              'error','invalid_request')
        b.send({'type':'respond_rematch','gid':gid,'accept':False})
        self.assertEqual(a.receive(),{'type':'rematch_rejected','gid':gid})
        self.assertEqual(b.receive(),{'type':'respond_rematch','success':True,'gid':gid})
        self.room_list(outsider)

    def test_90_rematch_cancel_on_entering_other_activity(self):
        for activity in ('queue','create','join','approve'):
            with self.subTest(activity=activity):
                clients,pids,state = self.rematch_pair()
                a,b = clients; gid = state['gid']
                self.request_rematch(a,b,gid,pids[0],'RematchA')
                if activity == 'queue':
                    self.enqueue_matchmaking(b)
                elif activity == 'create':
                    rid = self.create_room(b)
                else:
                    owner = self.client(); po = self.login(owner,'Owner')
                    rid = self.create_room(owner,is_private=(activity=='approve'))
                    if activity == 'join':
                        self.join_room(b,rid,pids[1],'RematchB',(owner,))
                    else:
                        self.submit_join_request(b,owner,rid,pids[1],'RematchB')
                        self.approve_request(owner,b,rid,pids[1],'RematchB')
                self.assertEqual(a.receive(),{'type':'rematch_cancelled','gid':gid})
                self.assert_error(a.request({'type':'request_rematch','gid':gid}),
                                  'request_rematch','rematch_not_available')
                if activity == 'queue':
                    self.cancel_matchmaking(b)
                elif activity == 'create':
                    self.leave_room(b,rid,pids[1],'RematchB')
                else:
                    self.leave_room(b,rid,pids[1],'RematchB',(owner,))
                    self.leave_room(owner,rid,po,'Owner')
                self.assert_error(b.request({'type':'respond_rematch','gid':gid,'accept':True}),
                                  'respond_rematch','rematch_not_available')
                for c in clients:
                    self.assertEqual(c.request({'type':'logout'}),{'type':'logout','success':True})

    def test_91_rematch_cancel_on_disconnect_and_logout(self):
        for action in ('disconnect','logout'):
            with self.subTest(action=action):
                clients,pids,state = self.rematch_pair()
                a,b = clients; gid = state['gid']
                self.request_rematch(a,b,gid,pids[0],'RematchA')
                if action == 'disconnect':
                    a.close()
                else:
                    self.assertEqual(a.request({'type':'logout'}),{'type':'logout','success':True})
                self.assertEqual(b.receive(),{'type':'rematch_cancelled','gid':gid})
                self.assert_error(b.request({'type':'respond_rematch','gid':gid,'accept':True}),
                                  'respond_rematch','rematch_not_available')
                self.enqueue_matchmaking(b)
                self.cancel_matchmaking(b)

    @unittest.skipUnless(os.environ.get('NETCHESS_MIDNIGHT_TEST') == '1',
                         'optional real UTC+8 midnight boundary test')
    def test_92_arena_daily_midnight_settlement(self):
        # Run only this test on a fresh server 15-90 seconds before Taiwan midnight.
        # Both machines must have synchronized wall clocks. No clock mutation.
        from datetime import datetime, timedelta, timezone
        tz = timezone(timedelta(hours=8))
        now = datetime.now(tz)
        midnight = (now + timedelta(days=1)).replace(hour=0,minute=0,second=0,microsecond=0)
        remaining = (midnight-now).total_seconds()
        if not 15 <= remaining <= 90:
            self.skipTest('start this test 15-90 seconds before UTC+8 midnight')
        clients,pids,names,rid = self.game_room(n=3,mode='arena')
        a,b,c = clients; pa,pb,pc = pids
        outsider = self.client(); self.login(outsider,'MidnightOutsider')
        other_rid = self.create_room(outsider)
        state = self.start_game(clients,pids,rid)
        _,room,_ = self.resign_game(clients,pids,state,actor=b)
        self.assertEqual(room['arena']['daily_champion'],pa)
        self.assertEqual(room['arena']['daily_highest_streak'],1)
        remaining = (midnight-datetime.now(tz)).total_seconds()
        self.assertGreater(remaining,0,'setup crossed midnight; rerun at next boundary')
        expected = {'type':'daily_arena_result','rid':rid,'date':now.date().isoformat(),
                    'champion':pa,'highest_streak':1}
        reset = {**room['arena'],'daily_champion':None,'daily_streak':0,'daily_highest_streak':0}
        for member in clients:
            member.sock.settimeout(remaining+10)
            try:
                self.assertEqual(member.receive(),expected)
                updated = self.receive_room_state(member,rid)
                self.assertEqual(updated['arena'],reset)
            finally:
                member.sock.settimeout(TIMEOUT)
        # Confirm no duplicate settlement on later ticks and no cross-room event.
        time.sleep(1.2)
        self.assertEqual(self.get_room_state(a)['arena'],reset)
        self.get_room_state(outsider)
        state = self.start_game(clients,pids,rid,seats=(a,c))
        _,room,_ = self.resign_game(clients,pids,state,actor=c)
        self.assertEqual(room['arena']['win_streak'],2)
        self.assertEqual(room['arena']['daily_streak'],1)
        self.assertEqual(room['arena']['daily_highest_streak'],1)
        self.cleanup_game_room(clients,pids,names,rid)
        # Outsider is sole member of another room; no arena event should have arrived.
        self.assertEqual(self.get_room_state(outsider)['rid'],other_rid)

    # Phase 1 additions: mode changes, active departure, spectating and material.
    def test_93_change_room_mode(self):
        clients, pids, names, rid = self.game_room(n=3, mode='rotation')
        a, b, c = clients
        before = self.owner_mutation(a, rid, 'set_ready', (b, c), ready=True)
        self.assert_seats(before, {pids[0]: True, pids[1]: False}, [pids[2]])
        self.assert_error(b.request({'type':'change_room_mode','mode':'manual'}),
                          'change_room_mode','not_room_owner')
        self.assert_error(a.request({'type':'change_room_mode','mode':'invalid'}),
                          'change_room_mode','invalid_room_mode')
        self.assert_error(a.request({'type':'change_room_mode','mode':'rotation'}),
                          'change_room_mode','change_room_mode_failed')
        outsider = self.client()
        self.login(outsider, 'ModeOutsider')
        self.assert_error(outsider.request({'type':'change_room_mode','mode':'manual'}),
                          'change_room_mode','not_in_room')
        self.assertEqual(self.get_room_state(a), before)
        for mode in ('manual', 'casual', 'rotation', 'casual', 'manual', 'rotation', 'arena'):
            state = self.owner_mutation(a, rid, 'change_room_mode', (b, c), mode=mode)
            self.assertEqual(state['mode'], mode)
            self.assert_seats(state, {}, [])
            self.assertEqual(state['members'], before['members'])
            self.assertEqual(state['owner'], pids[0])
            self.assertEqual(state['settings'], before['settings'])
            self.assertEqual(state['name'], before['name'])
            self.assertEqual(state['is_private'], before['is_private'])
        self.assertIsNone(state['arena']['champion'])
        self.assertEqual(state['arena']['win_streak'], 0)
        for mode in ('casual', 'manual', 'rotation', 'arena'):
            self.assert_error(a.request({'type':'change_room_mode','mode':mode}),
                              'change_room_mode','change_room_mode_failed')
        self.assertEqual(self.get_room_state(a), state)
        self.cleanup_game_room(clients, pids, names, rid)

    def check_active_leave(self, kind, mode):
        clients, pids, names, rid = self.game_room(n=3, mode=mode)
        a, b, c = clients
        pa, pb, pc = pids
        state = self.start_game(clients, pids, rid)
        outcome = 'black_win' if state['white'] == pa else 'white_win'
        expected = {'outcome':outcome,'reason':'resignation'}
        a.send({'type':kind})
        final = finished = None
        for member in clients:
            gs = self.validate_game_state(member.receive(), state['gid'], rid)
            self.assertEqual(gs['result'], expected)
            event = member.receive()
            self.assertEqual(event['type'], 'game_finished')
            self.assertEqual(event['gid'], state['gid'])
            self.assertEqual(event['result'], expected)
            self.assertEqual(event['history'], [])
            self.assertEqual(event['ply'], 0)
            if final is not None:
                self.assertEqual(gs, final)
                self.assertEqual(event, finished)
            final, finished = gs, event
        observers = clients[1:] if kind == 'leave_room' else clients
        expected_members = pids[1:] if kind == 'leave_room' else pids
        expected_seats = {pb:False, pc:False} if mode in ('arena','rotation') else {pb:False}
        room = None
        for member in observers:
            if kind == 'leave_room':
                self.assert_room_event(member, 'player_left', rid, pa, names[0])
            updated = self.receive_room_state(member, rid)
            self.assert_seats(updated, expected_seats, [])
            self.assertEqual({m['pid'] for m in updated['members']}, set(expected_members))
            self.assertNotIn(pa, updated['waiting_queue'])
            if kind == 'leave_room':
                self.assertIn(updated['owner'], (pb, pc))
            else:
                self.assertEqual(updated['owner'], pa)
            if mode == 'arena':
                self.assertEqual(updated['arena']['champion'], pb)
                self.assertEqual(updated['arena']['win_streak'], 1)
            if room is not None:
                self.assertEqual(updated, room)
            room = updated
        self.assertEqual(a.receive(), {'type':kind,'success':True,'rid':rid})
        for member in clients:
            for cmd in ('get_game_state','get_game_history'):
                self.assert_error(member.request({'type':cmd,'gid':state['gid']}),
                                  cmd,'game_not_accessible')
        if kind == 'leave_room':
            self.assert_error(a.request({'type':'get_room_state'}),
                              'get_room_state','not_in_room')
            self.cleanup_game_room(clients[1:], pids[1:], names[1:], rid)
        else:
            self.assertEqual(self.get_room_state(a), room)
            self.cleanup_game_room(clients, pids, names, rid)

    def test_94_active_leave_room(self):
        for mode in ('casual','manual','arena','rotation'):
            with self.subTest(mode=mode):
                self.check_active_leave('leave_room', mode)

    def test_95_active_leave_seat(self):
        for mode in ('casual','manual','arena','rotation'):
            with self.subTest(mode=mode):
                self.check_active_leave('leave_seat', mode)

    def test_96_spectate_player_public(self):
        clients, pids, names, rid = self.game_room()
        a, b = clients
        sp = self.client(); spid = self.login(sp, 'PlayerSpectator')
        anon = self.client()
        self.assert_error(anon.request({'type':'spectate_player','pid':pids[0]}),
                          'spectate_player','not_logged_in')
        for bad in (-1, 1.0, '1', True, None, 2**64):
            self.assert_error(sp.request({'type':'spectate_player','pid':bad}),
                              'spectate_player','invalid_pid')
        self.assert_error(sp.request({'type':'spectate_player'}), 'error','invalid_request')
        self.assert_error(sp.request({'type':'spectate_player','pid':2**64-1}),
                          'spectate_player','player_not_online')
        self.assert_error(sp.request({'type':'spectate_player','pid':pids[0]}),
                          'spectate_player','player_not_in_game')
        state = self.start_game(clients, pids, rid)
        state = self.play_move(clients, pids, state, 'e2e4')
        self.assert_error(a.request({'type':'spectate_player','pid':pids[1]}),
                          'spectate_player','player_busy')
        sp.send({'type':'spectate_player','pid':pids[0]})
        self.assert_room_event(sp,'player_joined',rid,spid,'PlayerSpectator')
        room = self.receive_room_state(sp,rid)
        self.assertEqual(room['current_game'],state['gid'])
        self.assertEqual(sp.receive(), {'type':'spectate_player','success':True,
                                        'rid':rid,'pending':False})
        for c in clients:
            self.assert_room_event(c,'player_joined',rid,spid,'PlayerSpectator')
            self.assertEqual(self.receive_room_state(c,rid),room)
        clients.append(sp); pids.append(spid); names.append('PlayerSpectator')
        self.game_query(sp,state)
        self.history_query(sp,state,['e2e4'])
        state = self.play_move(clients,pids,state,'e7e5')
        self.resign_game(clients,pids,state,moves=['e2e4','e7e5'])
        self.cleanup_game_room(clients,pids,names,rid)

    def test_97_spectate_player_private(self):
        a,b,sp = self.client(),self.client(),self.client()
        names = ['PrivateOwner','PrivatePlayer','PrivateSpectator']
        pids = [self.login(c,n) for c,n in zip((a,b,sp),names)]
        pa,pb,ps = pids
        rid = self.create_room(a,is_private=True)
        self.submit_join_request(b,a,rid,pb,names[1])
        self.approve_request(a,b,rid,pb,names[1])
        self.owner_mutation(a,rid,'take_seat',(b,))
        self.owner_mutation(b,rid,'take_seat',(a,))
        state = self.start_game([a,b],pids[:2],rid)
        self.assertEqual(sp.request({'type':'spectate_player','pid':pb}),
                         {'type':'spectate_player','success':True,'rid':rid,'pending':True})
        self.assertEqual(a.receive(), {'type':'join_request','rid':rid,'pid':ps,'username':names[2]})
        self.assertNotIn(ps, {m['pid'] for m in self.get_room_state(b)['members']})
        for cmd in ('get_game_state','get_game_history'):
            self.assert_error(sp.request({'type':cmd,'gid':state['gid']}),cmd,'game_not_accessible')
        self.approve_request(a,sp,rid,ps,names[2],(b,))
        self.game_query(sp,state)
        self.history_query(sp,state,[])
        clients = [a,b,sp]
        state = self.play_move(clients,pids,state,'e2e4')
        self.resign_game(clients,pids,state,moves=['e2e4'])
        self.cleanup_game_room(clients,pids,names,rid)

    def test_98_spectate_direct_game_rejected(self):
        a,b,sp = self.client(),self.client(),self.client()
        pids = [self.login(a,'DirectA'),self.login(b,'DirectB')]
        self.login(sp,'DirectSpectator')
        state = self.start_direct_game([a,b],pids)
        self.assert_error(sp.request({'type':'spectate_player','pid':pids[0]}),
                          'spectate_player','game_not_spectatable')
        self.assert_error(sp.request({'type':'get_game_state','gid':state['gid']}),
                          'get_game_state','game_not_accessible')
        self.resign_game([a,b],pids,state)

    # Cooperative legal UCI sequence: White has only a king after 40 plies,
    # while Black still has mating material. No arbitrary-FEN wire API needed.
    BARE_WHITE_LINE = ('g2g4 g7g5 h2h4 g5h4 b1a3 h7h5 c2c3 h5g4 f1h3 g4h3 '
                       'h1h2 b8c6 e2e4 b7b6 g1f3 g8h6 d2d4 c6d4 b2b3 d4b3 '
                       'd1d6 b3c1 e1d1 c7d6 f3d2 c1a2 h2g2 h3g2 d2f1 a2c3 '
                       'd1e1 c3e4 a1c1 e4f2 c1c7 d8c7 a3c4 c7c4 f1g3 h4g3').split()

    def play_bare_white_line(self, clients, pids, state):
        for uci in self.BARE_WHITE_LINE:
            state = self.play_move(clients,pids,state,uci)
        placement = state['fen'].split()[0]
        self.assertEqual([p for p in placement if p.isupper()], ['K'])
        self.assertIn('q', placement)
        self.assertTrue(state['white_turn'])
        return state

    def test_99_resignation_against_bare_king(self):
        # Black resigning is a draw; White resigning is still a Black win.
        for resign_color, expected in (('black','draw'),('white','black_win')):
            with self.subTest(resign_color=resign_color):
                clients,pids,names,rid = self.game_room()
                state = self.start_game(clients,pids,rid)
                state = self.play_bare_white_line(clients,pids,state)
                actor = clients[pids.index(state[resign_color])]
                actor.send({'type':'resign','gid':state['gid']})
                self.receive_final(clients,state,expected,'resignation',
                                   self.BARE_WHITE_LINE,actor,'resign')
                self.cleanup_game_room(clients,pids,names,rid)

    def test_100_insufficient_material_auto_draw(self):
        # Cooperative line ending K vs K. All previous positions are live.
        moves = ('h2h3 g7g5 h1h2 g5g4 h3g4 h7h5 h2h5 h8h5 g4h5 f8h6 '
                 'a2a4 h6d2 b1d2 b7b5 a4b5 d7d6 a1a7 a8a7 h5h6 g8h6 '
                 'g2g4 c8g4 f1h3 g4e2 g1e2 b8d7 h3d7 e8d7 b5b6 c7b6 '
                 'e2f4 d6d5 f4d5 d8c7 d5e7 c7c2 d1c2 d7e7 c2a4 a7a4 '
                 'e1d1 e7f6 b2b4 a4b4 d2b1 b4b1 d1c2 b1c1 c2c1 h6g4 '
                 'c1d2 g4f2 d2e3 f2e4 e3e4 b6b5 e4d4 f6e7 d4d5 f7f6 '
                 'd5c6 e7f7 c6b5 f6f5 b5c4 f7f6 c4b5 f5f4 b5c6 f6f7 '
                 'c6d5 f7f6 d5d6 f6f5 d6c7 f5e5 c7d7 e5f5 d7c8 f5e5 '
                 'c8b8 e5f6 b8a8 f6e5 a8a7 e5f6 a7b6 f6f7 b6c6 f7f8 '
                 'c6c5 f8g7 c5d5 g7h8 d5c5 h8g8 c5d5 g8f7 d5e4 f7e8 e4f4').split()
        clients,pids,names,rid = self.game_room()
        state = self.start_game(clients,pids,rid)
        for uci in moves[:-1]:
            state = self.play_move(clients,pids,state,uci)
        final,room,_ = self.play_move(clients,pids,state,moves[-1],
                                      ('draw','insufficient_material'),moves)
        self.assertEqual(sorted(p for p in final['fen'].split()[0] if p.isalpha()), ['K','k'])
        self.assert_seats(room,dict.fromkeys(pids,False))
        self.cleanup_game_room(clients,pids,names,rid)

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1',
                         'optional real clock timeout with bare king')
    def test_101_timeout_against_bare_king(self):
        clients,pids,names,rid = self.game_room(minutes=1)
        state = self.start_game(clients,pids,rid,minutes=1)
        state = self.play_bare_white_line(clients,pids,state)
        state = self.play_move(clients,pids,state,'e1d2')
        self.assertFalse(state['white_turn'])
        for c in clients:
            c.sock.settimeout(75)
        try:
            final,room,_ = self.receive_final(clients,state,'draw','timeout',
                                              self.BARE_WHITE_LINE + ['e1d2'])
            self.assertEqual(final['black_time'],0)
            self.assertGreater(final['white_time'],0)
            self.assert_seats(room,dict.fromkeys(pids,False))
        finally:
            for c in clients:
                c.sock.settimeout(TIMEOUT)
        self.cleanup_game_room(clients,pids,names,rid)
        
    # Session token integration: actual TCP connections and NDJSON requests.
    def resume_request(self, client, token):
        return client.request({"type": "resume", "resume_token": token})

    def assert_resume_success(self, response, pid, old_token):
        self.assertEqual(response.get("type"), "resume")
        self.assertIs(response.get("success"), True)
        self.assertEqual(response.get("pid"), pid)
        new_token = response.get("resume_token")
        self.assertIsInstance(new_token, str)
        self.assertRegex(new_token, r"^[0-9a-f]{64}$")
        self.assertNotEqual(new_token, old_token)
        return new_token

    def test_102_lobby_resume(self):
        a = self.client()
        pid = self.login(a)
        token = a.resume_token
        a.close()
        b = self.client()
        deadline = time.monotonic() + TIMEOUT
        while True:
            response = self.resume_request(b, token)
            if response.get("success") is True:
                break
            self.assert_error(response, "resume", "resume_failed")
            self.assertLess(time.monotonic(), deadline,
                            "Server did not accept resume after disconnect")
            time.sleep(0.05)
        b.resume_token = self.assert_resume_success(response, pid, token)
        self.assertIs(b.request({"type": "list_rooms"})["success"], True)
        self.assertIs(b.request({"type": "logout"})["success"], True)

    def test_103_invalid_resume_token(self):
        c = self.client()
        for token in ("", "abc", "0" * 63, "g" * 64, "0" * 65, "0" * 64):
            with self.subTest(token=token):
                self.assert_error(self.resume_request(c, token),
                                  "resume", "resume_failed")
        for request in ({"type": "resume"},
                        {"type": "resume", "resume_token": None},
                        {"type": "resume", "resume_token": 123}):
            self.assert_error(c.request(request), "error", "invalid_request")
        self.assert_error(c.request({"type": "list_rooms"}),
                          "list_rooms", "not_logged_in")

    def test_104_online_resume_rejected(self):
        a, b = self.client(), self.client()
        self.login(a)
        self.assert_error(self.resume_request(b, a.resume_token),
                          "resume", "resume_failed")
        self.assertIs(a.request({"type": "list_rooms"})["success"], True)
        self.assertIs(a.request({"type": "logout"})["success"], True)

    def test_105_logout_invalidates_token(self):
        a = self.client()
        self.login(a)
        token = a.resume_token
        self.assertIs(a.request({"type": "logout"})["success"], True)
        b = self.client()
        self.assert_error(self.resume_request(b, token),
                          "resume", "resume_failed")

    def test_106_active_game_resume(self):
        clients, pids, names, rid = self.game_room()
        state = self.start_game(clients, pids, rid)
        wi = pids.index(state["white"])
        bi = pids.index(state["black"])
        white, black = clients[wi], clients[bi]
        old_token = black.resume_token
        old_pid = pids[bi]
        gid = state["gid"]
        black.close()
        offline = self.receive_room_state(white, rid)
        self.assertEqual(offline["current_game"], gid)
        self.assertFalse(next(m["online"] for m in offline["members"]
                              if m["pid"] == old_pid))
        self.assertEqual({p["pid"] for p in offline["players"]}, set(pids))

        # White's legal move must survive Black's disconnection.
        state = self.play_move([white], [pids[wi]], state, "e2e4")
        self.assertEqual(state["revision"], 1)
        recovered = self.client()
        recovered.send({"type": "resume", "resume_token": old_token})
        # Existing application queues room_state before ACK.
        online = self.receive_room_state(recovered, rid)
        self.assertEqual(self.receive_room_state(white, rid), online)
        new_token = self.assert_resume_success(recovered.receive(), old_pid, old_token)
        self.assertTrue(next(m["online"] for m in online["members"]
                             if m["pid"] == old_pid))
        self.assertEqual(online["current_game"], gid)
        self.assertEqual({p["pid"] for p in online["players"]}, set(pids))
        self.assertEqual(self.get_room_state(recovered), online)
        self.game_query(recovered, state)
        self.history_query(recovered, state, ["e2e4"])

        clients[bi] = recovered
        state = self.play_move(clients, pids, state, "e7e5")
        self.assertEqual(state["revision"], 2)

        # Rotation must invalidate the original token even while offline.
        recovered.close()
        self.receive_room_state(white, rid)
        retry = self.client()
        self.assert_error(self.resume_request(retry, old_token),
                          "resume", "resume_failed")
        retry.send({"type": "resume", "resume_token": new_token})
        online = self.receive_room_state(retry, rid)
        self.assertEqual(self.receive_room_state(white, rid), online)
        retry.resume_token = self.assert_resume_success(retry.receive(), old_pid, new_token)
        clients[bi] = retry
        self.game_query(retry, state)
        self.history_query(retry, state, ["e2e4", "e7e5"])
        self.resign_game(clients, pids, state, moves=["e2e4", "e7e5"])
        self.cleanup_game_room(clients, pids, names, rid)
        for c in clients:
            self.assertIs(c.request({"type": "logout"})["success"], True)


    # Heartbeat integration: use actual elapsed steady time, no auto-ping here.
    def ping(self, client):
        self.assertEqual(client.request({'type': 'ping'}),
                         {'type': 'pong', 'success': True})

    def test_107_heartbeat_ping_pong(self):
        c = self.client()
        self.ping(c)  # Allowed even before login.
        self.assert_error(c.request({'type': 'list_rooms'}),
                          'list_rooms', 'not_logged_in')
        self.login(c)
        self.ping(c)
        self.assertIs(c.request({'type': 'list_rooms'})['success'], True)
        self.assertIs(c.request({'type': 'logout'})['success'], True)
        self.ping(c)  # Ping never creates a session.
        self.assert_error(c.request({'type': 'list_rooms'}),
                          'list_rooms', 'not_logged_in')

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1',
                         'optional real 30-second heartbeat timeout test')
    def test_108_heartbeat_idle_and_activity(self):
        silent, bad, pinging, active, anon = [self.client() for _ in range(5)]
        for c in (silent, bad, pinging, active):
            self.login(c)
        start = time.monotonic()
        # Pings and successful application requests renew the deadline.
        # Malformed requests and unsuccessful requests do not.
        for offset in (10, 20):
            time.sleep(max(0, start + offset - time.monotonic()))
            self.ping(pinging)
            self.assertIs(active.request({'type': 'list_rooms'})['success'], True)
            bad.sock.sendall(b'not valid JSON\n')
            self.assert_error(bad.receive(), 'error', 'invalid_request')
            self.assert_error(bad.request({'type': 'not_a_command'}),
                              'error', 'unknown_request')
        time.sleep(max(0, start + 25 - time.monotonic()))
        # An incomplete frame must not count as valid activity either.
        bad.sock.sendall(b'{"type":"ping"')
        # Prove no premature timeout on the silent socket at ~25 seconds.
        self.assertFalse(select.select([silent.sock], [], [], 0)[0],
                         'Silent peer closed before the 30-second deadline')
        time.sleep(max(0, start + 33 - time.monotonic()))
        for c in (silent, bad, anon):
            self.assertTrue(select.select([c.sock], [], [], 3)[0],
                            'Idle peer was not closed near the 30-second deadline')
            try:
                self.assertEqual(c.sock.recv(1), b'', 'Expected EOF')
            except ConnectionResetError:
                pass
        self.ping(pinging)
        self.assertIs(active.request({'type': 'list_rooms'})['success'], True)
        for c in (pinging, active):
            self.assertIs(c.request({'type': 'logout'})['success'], True)

    @unittest.skipUnless(os.environ.get('NETCHESS_SLOW_TESTS') == '1',
                         'optional heartbeat timeout and token resume test')
    def test_109_heartbeat_timeout_resume(self):
        a, b = self.client(), self.client()
        pa, pb = self.login(a, 'HeartbeatOwner'), self.login(b, 'HeartbeatGuest')
        rid = self.create_room(a)
        self.join_room(b, rid, pb, 'HeartbeatGuest', (a,))
        token = b.resume_token
        # Keep a alive, but leave b's TCP socket open and send no more messages.
        a.keepalive.start()
        started = time.monotonic()
        a.sock.settimeout(40)
        try:
            offline = self.receive_room_state(a, rid)
            self.assertGreaterEqual(time.monotonic() - started, 27)
            self.assertFalse(next(m['online'] for m in offline['members'] if m['pid'] == pb))
            self.assertTrue(next(m['online'] for m in offline['members'] if m['pid'] == pa))
        finally:
            a.sock.settimeout(TIMEOUT)
        self.assertTrue(select.select([b.sock], [], [], TIMEOUT)[0])
        try:
            self.assertEqual(b.sock.recv(1), b'')
        except ConnectionResetError:
            pass
        b.close()
        recovered = self.client()
        recovered.send({'type': 'resume', 'resume_token': token})
        online = self.receive_room_state(recovered, rid)
        self.assertEqual(self.receive_room_state(a, rid), online)
        recovered.resume_token = self.assert_resume_success(recovered.receive(), pb, token)
        self.assertTrue(next(m['online'] for m in online['members'] if m['pid'] == pb))
        self.assertEqual(self.get_room_state(recovered), online)
        self.leave_room(recovered, rid, pb, 'HeartbeatGuest', (a,))
        self.leave_room(a, rid, pa, 'HeartbeatOwner')
        for c in (a, recovered):
            self.assertIs(c.request({'type': 'logout'})['success'], True)


    # Global player directory: public metadata, derived activity and visibility.
    def player_directory(self, c):
        response = c.request({'type': 'list_players'})
        self.assertEqual(response.get('type'), 'list_players')
        self.assertIs(response.get('success'), True)
        players = response['players']
        self.assertIsInstance(players, list)
        pids = []
        for p in players:
            # Never expose UID, CID, resume_token or private game details.
            self.assertEqual(set(p), {'pid', 'username', 'status',
                                     'spectatable', 'requires_approval'})
            self.assertIs(type(p['pid']), int)
            self.assertIsInstance(p['username'], str)
            self.assertIn(p['status'], ('lobby', 'matchmaking', 'in_room',
                                        'playing', 'spectating', 'training'))
            self.assertIs(type(p['spectatable']), bool)
            self.assertIs(type(p['requires_approval']), bool)
            if p['requires_approval']:
                self.assertTrue(p['spectatable'])
            pids.append(p['pid'])
        self.assertEqual(pids, sorted(set(pids)))
        return {p['pid']: p for p in players}

    def assert_directory_player(self, directory, pid, name, status,
                                spectatable=False, requires_approval=False):
        self.assertEqual(directory[pid], {
            'pid': pid, 'username': name, 'status': status,
            'spectatable': spectatable, 'requires_approval': requires_approval})

    def test_110_player_directory_session_lifecycle(self):
        a, b, anon = self.client(), self.client(), self.client()
        self.assert_error(anon.request({'type': 'list_players'}),
                          'list_players', 'not_logged_in')
        pa, pb = self.login(a, 'SameName'), self.login(b, 'SameName')
        directory = self.player_directory(a)
        self.assert_directory_player(directory, pa, 'SameName', 'lobby')
        self.assert_directory_player(directory, pb, 'SameName', 'lobby')
        token = b.resume_token
        b.close()
        deadline = time.monotonic() + TIMEOUT
        while pb in self.player_directory(a):
            self.assertLess(time.monotonic(), deadline, 'Offline PID still listed')
            time.sleep(.05)
        recovered = self.client()
        recovered.resume_token = self.assert_resume_success(
            self.resume_request(recovered, token), pb, token)
        self.assert_directory_player(self.player_directory(a), pb, 'SameName', 'lobby')
        self.assertIs(recovered.request({'type': 'logout'})['success'], True)
        self.assertNotIn(pb, self.player_directory(a))
        self.assertIs(a.request({'type': 'logout'})['success'], True)

    def test_111_player_directory_room_and_spectating(self):
        observer = self.client()
        self.login(observer, 'DirectoryObserver')
        for private in (False, True):
            with self.subTest(private=private):
                clients = [self.client() for _ in range(3)]
                names = ['DirectoryA', 'DirectoryB', 'DirectorySpectator']
                pids = [self.login(c, n) for c, n in zip(clients, names)]
                a, b, sp = clients
                rid = self.create_room(a, is_private=private)
                for i in (1, 2):
                    if private:
                        self.submit_join_request(clients[i], a, rid, pids[i], names[i])
                        self.approve_request(a, clients[i], rid, pids[i], names[i], clients[1:i])
                    else:
                        self.join_room(clients[i], rid, pids[i], names[i], clients[:i])
                directory = self.player_directory(observer)
                for pid, name in zip(pids, names):
                    self.assert_directory_player(directory, pid, name, 'in_room')
                self.owner_mutation(a, rid, 'take_seat', (b, sp))
                self.owner_mutation(b, rid, 'take_seat', (a, sp))
                state = self.start_game(clients, pids, rid)
                directory = self.player_directory(observer)
                for i in (0, 1):
                    self.assert_directory_player(directory, pids[i], names[i],
                                                 'playing', True, private)
                self.assert_directory_player(directory, pids[2], names[2], 'spectating')
                self.resign_game(clients, pids, state)
                directory = self.player_directory(observer)
                for pid, name in zip(pids, names):
                    self.assert_directory_player(directory, pid, name, 'in_room')
                self.cleanup_game_room(clients, pids, names, rid)
                directory = self.player_directory(observer)
                for c, pid, name in zip(clients, pids, names):
                    self.assert_directory_player(directory, pid, name, 'lobby')
                    self.assertIs(c.request({'type': 'logout'})['success'], True)
        self.assertIs(observer.request({'type': 'logout'})['success'], True)

    def test_112_player_directory_matchmaking_and_direct_game(self):
        a, b, observer = self.client(), self.client(), self.client()
        names = ['DirectoryMatchA', 'DirectoryMatchB']
        pids = [self.login(c, n) for c, n in zip((a, b), names)]
        self.login(observer, 'DirectoryObserver')
        self.enqueue_matchmaking(a)
        self.assert_directory_player(self.player_directory(observer), pids[0],
                                     names[0], 'matchmaking')
        self.cancel_matchmaking(a)
        self.assert_directory_player(self.player_directory(observer), pids[0],
                                     names[0], 'lobby')
        state = self.start_direct_game([a, b], pids)
        directory = self.player_directory(observer)
        for pid, name in zip(pids, names):
            self.assert_directory_player(directory, pid, name, 'playing')
        self.resign_game([a, b], pids, state)
        directory = self.player_directory(observer)
        for pid, name in zip(pids, names):
            self.assert_directory_player(directory, pid, name, 'lobby')
        for c in (a, b, observer):
            self.assertIs(c.request({'type': 'logout'})['success'], True)

    def test_113_player_directory_training(self):
        observer = self.client()
        self.login(observer, 'DirectoryObserver')
        c = AsyncClient('directory-training')
        self.addCleanup(c.close)
        name = 'DirectoryTraining'
        login = c.request('guest_login', username=name)
        self.assertIs(login.get('success'), True)
        pid = login['pid']
        response = c.request('create_training_game', mode='assisted',
                             color='white', difficulty=5, minutes=0)
        self.assertIs(response.get('success'), True)
        gid = response['gid']
        c.event('game_started', gid=gid)
        c.event('game_state', gid=gid, revision=0)
        self.assert_directory_player(self.player_directory(observer), pid, name, 'training')
        self.assertIs(c.request('resign', gid=gid)['success'], True)
        c.event('game_finished', gid=gid)
        self.assert_directory_player(self.player_directory(observer), pid, name, 'lobby')
        self.assertIs(c.request('logout')['success'], True)
        self.assertIs(observer.request({'type': 'logout'})['success'], True)


class AsyncClient:
    """NDJSON stream client; unsolicited events are retained independently of ACKs."""
    def __init__(self, label):
        self.label = label
        self.sock = socket.create_connection((HOST, PORT), timeout=ASYNC_TIMEOUT)
        self.buffer = bytearray()
        self.inbox = deque()
        self.trace = deque(maxlen=16)
        self.pid = None
        self.send_lock = threading.Lock()
        self.keepalive = Keepalive(self.sock, self.send_lock)

    def note(self, direction, msg):
        safe_msg = {k: ('<redacted>' if k in ('resume_token', 'password') else v)
                    for k, v in msg.items()}
        line = f'{self.label} {direction} {safe_msg!r}'
        self.trace.append(line[:1000])
        if TRACE:
            print(line[:1000], flush=True)

    def close(self):
        self.keepalive.close()
        self.sock.close()

    def send(self, *messages):
        for msg in messages:
            self.note('>>', msg)
        with self.send_lock:
            self.sock.sendall(b''.join(map(frame, messages)))

    def recv(self, deadline):
        while True:
            end = self.buffer.find(b'\n')
            if end >= 0:
                raw = bytes(self.buffer[:end])
                del self.buffer[:end + 1]
                try:
                    msg = json.loads(raw.decode('utf-8'))
                except (ValueError, UnicodeError) as exc:
                    raise AssertionError(f'{self.label}: malformed server JSON {raw[:200]!r}') from exc
                if not isinstance(msg, dict) or not isinstance(msg.get('type'), str):
                    raise AssertionError(f'{self.label}: invalid server message: {msg!r}')
                if self.keepalive.is_pong(msg):
                    continue
                self.note('<<', msg)
                return msg
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.sock], [], [], max(0, left))[0]:
                raise TimeoutError(f'{self.label}: receive timeout')
            chunk = self.sock.recv(65536)
            if not chunk:
                raise AssertionError(f'{self.label}: server closed connection')
            self.buffer.extend(chunk)
            if len(self.buffer) > 8 * 1024 * 1024:
                raise AssertionError('Unreasonably large server frame')

    def wait(self, predicate, description, timeout=None, abort_gid=None):
        deadline = time.monotonic() + (ASYNC_TIMEOUT if timeout is None else timeout)
        def check_abort(msg):
            if (abort_gid is not None and msg.get('type') == 'game_finished'
                    and msg.get('gid') == abort_gid):
                raise AssertionError(f'Game {abort_gid} ended while waiting for {description}: {msg.get("result")}')
        for i, msg in enumerate(self.inbox):
            if predicate(msg):
                del self.inbox[i]
                return msg
            check_abort(msg)
        try:
            while True:
                msg = self.recv(deadline)
                if predicate(msg):
                    return msg
                check_abort(msg)
                self.inbox.append(msg)
                if len(self.inbox) > 10000:
                    raise AssertionError('Too many unmatched messages')
        except TimeoutError as exc:
            raise AssertionError(f'{self.label}: waiting for {description}\nRecent messages:\n' + '\n'.join(self.trace)) from exc

    def ack(self, kind, timeout=None):
        # Generic errors have type=error, not the original request type.
        return self.wait(lambda m: (m['type'] == kind or m['type'] == 'error')
                         and isinstance(m.get('success'), bool), f'ACK {kind}', timeout)

    def request(self, kind, **fields):
        self.send(dict(type=kind, **fields))
        return self.ack(kind)

    def event(self, kind, timeout=None, abort_gid=None, **fields):
        return self.wait(lambda m: m['type'] == kind and all(m.get(k) == v for k, v in fields.items()),
                         f'{kind} {fields}', timeout, abort_gid)

    def login(self):
        r = self.request('guest_login', username=f'{self.label}-{uuid.uuid4().hex[:8]}')
        if r.get('success') is not True or type(r.get('pid')) is not int:
            raise AssertionError(f'Login failed: {r}')
        self.pid = r['pid']
        return self.pid


class FinalServerTests(unittest.TestCase):
    def client(self, name='guest', login=True):
        c = AsyncClient(name)
        self.addCleanup(c.close)
        # Long Stockfish/expiration tests may wait longer than the heartbeat deadline.
        # Leave framing, raw buffer pressure and FD capacity tests unmodified.
        if self._testMethodName.split('_')[1] in {'10', '11', '12', '13', '14', '15', '16', '17', '18', '19', '20'}:
            c.keepalive.start()
        if login:
            c.login()
        return c

    def ok(self, r, kind=None):
        self.assertIs(r.get('success'), True, r)
        if kind:
            self.assertEqual(r.get('type'), kind, r)
        return r

    def error(self, r, error=None, kind=None):
        self.assertIs(r.get('success'), False, r)
        self.assertIsInstance(r.get('error'), str, r)
        if error:
            self.assertEqual(r['error'], error, r)
        if kind:
            self.assertEqual(r['type'], kind, r)
        return r

    def state(self, c, gid):
        r = self.ok(c.request('get_game_state', gid=gid))
        self.assertEqual(r['gid'], gid)
        for k in ('revision', 'white_time', 'black_time'):
            self.assertIs(type(r[k]), int)
            self.assertGreaterEqual(r[k], 0)
        self.assertIs(type(r['white_turn']), bool)
        self.assertIsInstance(r['fen'], str)
        return r

    def history(self, c, gid, ply=None):
        r = self.ok(c.request('get_game_history', gid=gid))
        self.assertEqual(r['ply'], len(r['history']))
        if ply is not None:
            self.assertEqual(r['ply'], ply, r)
        for m in r['history']:
            self.assertRegex(m['uci'], UCI)
            self.assertGreaterEqual(m['white_time'], 0)
            self.assertGreaterEqual(m['black_time'], 0)
        return r

    def training(self, c, color='white', mode='assisted', difficulty=5, minutes=0):
        r = self.ok(c.request('create_training_game', mode=mode, color=color,
                              difficulty=difficulty, minutes=minutes), 'create_training_game')
        gid = r['gid']
        c.event('game_started', gid=gid, rid=None)
        s = c.event('game_state', gid=gid, revision=0)
        self.assertEqual(s['training'], {'mode': mode, 'difficulty': difficulty})
        self.assertEqual(s['settings'], {'minutes': minutes, 'rated': False})
        self.assertEqual(s['fen'], START_FEN)
        if color == 'white':
            self.assertEqual((s['white'], s['black']), (c.pid, None))
        elif color == 'black':
            self.assertEqual((s['white'], s['black']), (None, c.pid))
        else:
            self.assertIn((s['white'], s['black']), [(c.pid, None), (None, c.pid)])
        return gid

    def move(self, c, gid, rev, uci):
        r = self.ok(c.request('make_move', gid=gid, revision=rev, uci=uci))
        self.assertEqual(r['revision'], rev + 1)
        return r

    def ai_move(self, c, gid, rev):
        m = c.event('move_made', gid=gid, pid=None, revision=rev, abort_gid=gid)
        self.assertRegex(m['uci'], UCI)
        return m

    def finish(self, c, gid):
        self.ok(c.request('resign', gid=gid))
        r = c.event('game_finished', gid=gid)
        self.assertEqual(r['result']['reason'], 'resignation', r)
        self.assertEqual(r['ply'], len(r['history']))
        return r

    def analysis(self, c, gid, kind, revision=None, ply=None):
        fields = {'gid': gid, 'ply': ply} if ply is not None else {'gid': gid, 'revision': revision}
        ack = self.ok(c.request(kind, **fields))
        expected = {'request_hint': 'hint_result', 'request_evaluation': 'evaluation_result',
                    'request_post_game_analysis': 'post_game_analysis_result'}[kind]
        r = c.event(expected, job_id=ack['job_id'], **fields)
        self.ok(r)
        self.assertEqual(r['status'], 'success')
        self.assertIn('bestmove', r)
        if r['bestmove'] is not None:
            self.assertRegex(r['bestmove'], UCI)
        if kind == 'request_hint':
            self.assertIsNotNone(r['bestmove'])
        else:
            self.assertIsInstance(r['info'], dict)
            self.assertIsInstance(r['info']['score'], dict)
        if r['info'] is not None:
            info = r['info']
            for key in ('depth', 'seldepth', 'nodes', 'nps', 'time_ms'):
                self.assertIs(type(info[key]), int)
                self.assertGreaterEqual(info[key], 0)
            if info['score'] is not None:
                score = info['score']
                self.assertEqual(score['perspective'], 'white')
                self.assertIn(score['type'], ('cp', 'mate'))
                self.assertIn(score['bound'], ('exact', 'lowerbound', 'upperbound'))
                self.assertIs(type(score['value']), int)
            for move in info['pv']:
                self.assertRegex(move, UCI)
        return r

    def create_room(self, c, private=False):
        return self.ok(c.request('create_room', name=f'test-{uuid.uuid4().hex[:8]}',
                                 is_private=private, mode='casual', minutes=5, rated=False))['rid']

    # ---------------- Existing TCP / application behavior ----------------
    def test_01_framing_and_authentication(self):
        c = self.client('framing', login=False)
        self.error(c.request('list_rooms'), 'not_logged_in', 'list_rooms')
        c.sock.sendall(b'not json\n')
        self.error(c.ack('error'), 'invalid_request')
        wire = frame({'type': 'guest_login', 'username': '測試玩家'})
        c.sock.sendall(wire[:-1])
        self.assertFalse(select.select([c.sock], [], [], 0.15)[0], 'Response before LF delimiter')
        c.sock.sendall(wire[-1:])
        c.pid = self.ok(c.ack('guest_login'))['pid']
        self.error(c.request('guest_login', username='other'), 'guest_login_failed')
        c.send({'type': 'logout'}, {'type': 'list_rooms'}, {'type': 'guest_login', 'username': 'again'})
        self.ok(c.ack('logout'))
        self.error(c.ack('list_rooms'), 'not_logged_in')
        self.assertNotEqual(self.ok(c.ack('guest_login'))['pid'], c.pid)
        self.error(c.request('not_a_command'), 'unknown_request', 'error')
        self.ok(c.request('logout'))

    def test_02_private_room_approval_and_chat(self):
        a, b, stranger = self.client('owner'), self.client('applicant'), self.client('stranger')
        rid = self.create_room(a, private=True)
        self.error(b.request('join_room', rid=rid), 'join_room_failed')
        self.ok(b.request('request_join_room', rid=rid))
        a.event('join_request', rid=rid, pid=b.pid)
        pending = self.ok(a.request('get_pending_requests'))['requests']
        self.assertIn(b.pid, [x['pid'] for x in pending])
        self.error(stranger.request('approve_join_request', pid=b.pid))
        self.ok(a.request('approve_join_request', pid=b.pid))
        b.event('join_request_approved', rid=rid)
        room = self.ok(b.request('get_room_state'))
        self.assertEqual({x['pid'] for x in room['members']}, {a.pid, b.pid})
        self.ok(b.request('room_chat', message='你好 ♟'))
        a.event('chat_message', rid=rid, pid=b.pid, message='你好 ♟')
        self.ok(a.request('transfer_owner', pid=b.pid))
        b.event('owner_changed', rid=rid, old_owner=a.pid, new_owner=b.pid)
        self.ok(a.request('leave_room'))
        self.ok(b.request('leave_room'))

    def test_03_room_game_spectator_and_draw(self):
        a, b, spec, outside = [self.client(n) for n in ('A', 'B', 'spectator', 'outside')]
        rid = self.create_room(a)
        self.ok(b.request('join_room', rid=rid))
        for c in (a, b):
            self.ok(c.request('take_seat'))
            self.ok(c.request('set_ready', ready=True))
        gid = a.event('game_started', rid=rid)['gid']
        b.event('game_started', gid=gid)
        s = self.state(a, gid)
        white, black = (a, b) if s['white'] == a.pid else (b, a)
        self.assertEqual(s['training'], None)
        self.error(outside.request('get_game_state', gid=gid), 'game_not_accessible')
        self.error(black.request('make_move', gid=gid, revision=0, uci='e7e5'), 'not_your_turn')
        self.error(white.request('make_move', gid=gid, revision=0, uci='e2e5'), 'illegal_move')
        self.move(white, gid, 0, 'e2e4')
        self.ok(spec.request('join_room', rid=rid))
        self.assertEqual(self.ok(spec.request('get_room_state'))['current_game'], gid)
        self.history(spec, gid, 1)
        self.error(spec.request('make_move', gid=gid, revision=1, uci='e7e5'), 'not_your_turn')
        self.error(black.request('make_move', gid=gid, revision=0, uci='e7e5'), 'stale_position')
        self.move(black, gid, 1, 'e7e5')
        spec.event('move_made', gid=gid, revision=2, uci='e7e5', pid=black.pid)
        self.error(white.request('request_hint', gid=gid, revision=2), 'assistance_not_allowed')
        self.ok(white.request('offer_draw', gid=gid))
        self.ok(black.request('respond_draw', gid=gid, accept=True))
        for c in (a, b, spec):
            result = c.event('game_finished', gid=gid)
            self.assertEqual(result['result'], {'outcome': 'draw', 'reason': 'draw_agreement'})
            self.assertEqual(result['ply'], 2)
        self.error(spec.request('request_post_game_analysis', gid=gid, ply=0), 'game_not_accessible')
        for c in (spec, a, b):
            self.ok(c.request('leave_room'))

    def test_04_random_matchmaking_and_rematch(self):
        a, b = self.client('match-A'), self.client('match-B')
        self.ok(a.request('join_matchmaking', mode='random', minutes=3))
        self.assertTrue(self.ok(a.request('get_matchmaking_state'))['queued'])
        self.ok(b.request('join_matchmaking', mode='random', minutes=3))
        gid = a.event('game_started', rid=None)['gid']
        b.event('game_started', gid=gid)
        self.assertFalse(self.ok(a.request('get_matchmaking_state'))['queued'])
        self.finish(a, gid)
        b.event('game_finished', gid=gid)
        self.ok(a.request('request_rematch', gid=gid))
        b.event('rematch_request', gid=gid, pid=a.pid)
        r = self.ok(b.request('respond_rematch', gid=gid, accept=True))
        new = r['new_gid']
        self.assertNotEqual(gid, new)
        a.event('game_started', gid=new)
        self.finish(b, new)
        a.event('game_finished', gid=new)
        self.error(a.request('join_matchmaking', mode='rated', minutes=3), 'registered_account_required')

    def test_05_abrupt_disconnect_server_survives(self):
        a = self.client('abrupt')
        a.close()  # close without logout
        b = self.client('survivor')
        self.ok(b.request('list_rooms'))
        self.ok(b.request('logout'))

    # ---------------- Stockfish and new application features ----------------
    def test_10_ai_white_first(self):
        c = self.client('human-black')
        gid = self.training(c, color='black')
        m = self.ai_move(c, gid, 1)
        s = self.state(c, gid)
        self.assertFalse(s['white_turn'])
        self.assertEqual(s['revision'], 1)
        self.assertEqual(self.history(c, gid, 1)['history'][0]['uci'], m['uci'])
        # On black's turn the evaluation still uses white perspective.
        self.analysis(c, gid, 'request_evaluation', revision=1)
        self.finish(c, gid)

    def test_11_human_white_ai_response_and_undo(self):
        c = self.client('human-white')
        gid = self.training(c)
        self.error(c.request('undo_move', gid=gid, revision=0), 'undo_move_failed')
        self.move(c, gid, 0, 'e2e4')
        self.ai_move(c, gid, 2)
        self.history(c, gid, 2)
        r = self.ok(c.request('undo_move', gid=gid, revision=2))
        self.assertEqual(r['revision'], 3)
        s = self.state(c, gid)
        self.assertEqual(s['fen'], START_FEN)
        self.assertTrue(s['white_turn'])
        self.history(c, gid, 0)
        self.error(c.request('make_move', gid=gid, revision=0, uci='d2d4'), 'stale_position')
        self.move(c, gid, 3, 'd2d4')
        self.ai_move(c, gid, 5)
        self.finish(c, gid)

    def test_12_hint_evaluation_and_no_board_mutation(self):
        c = self.client('assisted')
        gid = self.training(c)
        before = self.state(c, gid)
        self.analysis(c, gid, 'request_hint', revision=0)
        self.analysis(c, gid, 'request_evaluation', revision=0)
        after = self.state(c, gid)
        self.assertEqual((after['fen'], after['revision']), (before['fen'], before['revision']))
        self.history(c, gid, 0)
        self.finish(c, gid)

    def test_13_duplicate_jobs_and_explicit_cancel(self):
        c, other = self.client('cancel'), self.client('intruder')
        gid = self.training(c)
        # Two requests in one TCP write; if accepted first, second must be denied
        # while the first is still tracked. A very fast result is handled below.
        c.send({'type': 'request_hint', 'gid': gid, 'revision': 0},
               {'type': 'request_evaluation', 'gid': gid, 'revision': 0})
        a = self.ok(c.ack('request_hint'))
        b = c.ack('request_evaluation')
        if b.get('success') is True:
            # Legal only if first terminal result preceded the second ACK.
            self.assertTrue(any(m['type'] == 'hint_result' and m.get('job_id') == a['job_id']
                                for m in c.inbox), 'Two simultaneous assistance jobs accepted')
            c.event('hint_result', job_id=a['job_id'])
            job, kind = b['job_id'], 'evaluation_result'
        else:
            self.error(b, 'assistance_already_pending')
            self.assertEqual(b['job_id'], a['job_id'])
            job, kind = a['job_id'], 'hint_result'
        self.error(other.request('cancel_assistance', job_id=job), 'assistance_not_accessible')
        cancel = c.request('cancel_assistance', job_id=job)
        result = c.event(kind, job_id=job)
        if cancel.get('success') is True:
            self.assertEqual(result['status'], 'cancelled', result)
            self.error(result, 'assistance_cancelled')
        else:
            # A terminal result may already have been sent before cancel arrived.
            self.error(cancel, 'assistance_not_accessible')
        self.analysis(c, gid, 'request_hint', revision=0)
        self.finish(c, gid)

    def test_14_undo_while_ai_pending(self):
        c = self.client('undo-pending')
        gid = self.training(c)
        c.send({'type': 'make_move', 'gid': gid, 'revision': 0, 'uci': 'e2e4'},
               {'type': 'undo_move', 'gid': gid, 'revision': 1})
        self.ok(c.ack('make_move'))
        r = c.ack('undo_move')
        if r.get('success') is not True:
            # The AI could have completed between requests; resync instead of
            # treating a genuine stale revision as an undo implementation bug.
            self.error(r, 'undo_move_failed')
            self.ai_move(c, gid, 2)
            r = self.ok(c.request('undo_move', gid=gid, revision=2))
        s = self.state(c, gid)
        self.assertEqual(s['revision'], r['revision'])
        self.assertEqual(s['fen'], START_FEN)
        self.history(c, gid, 0)
        # New search must work and any obsolete AI result must not mutate board.
        self.analysis(c, gid, 'request_hint', revision=s['revision'])
        self.history(c, gid, 0)
        self.finish(c, gid)

    def test_15_challenge_and_access_control(self):
        c, other = self.client('challenge'), self.client('outside-ai')
        gid = self.training(c, mode='challenge')
        for kind in ('request_hint', 'request_evaluation', 'undo_move'):
            self.error(c.request(kind, gid=gid, revision=0))
            self.error(other.request(kind, gid=gid, revision=0))
        self.error(other.request('get_game_state', gid=gid), 'game_not_accessible')
        self.error(c.request('create_training_game', mode='assisted', color='white',
                             minutes=0, difficulty=5), 'player_busy')
        self.finish(c, gid)

    def test_16_training_validation(self):
        c = self.client('invalid')
        good = dict(mode='assisted', color='white', minutes=0, difficulty=5)
        for field, values, error in [('mode', ('bad',), 'invalid_training_mode'),
                                     ('color', ('bad',), 'invalid_color'),
                                     ('minutes', (-1, 2, 1.5), 'invalid_minutes'),
                                     ('difficulty', (-1, 21, 2**32, 1.5), 'invalid_difficulty')]:
            for value in values:
                with self.subTest(field=field, value=value):
                    self.error(c.request('create_training_game', **dict(good, **{field: value})), error)
        self.finish(c, self.training(c, color='random'))

    def test_17_post_game_analysis_and_cancel(self):
        c, other = self.client('archive'), self.client('archive-outsider')
        gid = self.training(c)
        self.move(c, gid, 0, 'e2e4')
        self.ai_move(c, gid, 2)
        final = self.finish(c, gid)
        self.assertEqual(final['ply'], 2)
        self.error(c.request('get_game_history', gid=gid), 'game_not_accessible')
        self.error(other.request('request_post_game_analysis', gid=gid, ply=0), 'game_not_accessible')
        self.error(c.request('request_post_game_analysis', gid=gid, ply=3), 'invalid_ply')
        for ply in (0, 1, 2):
            self.analysis(c, gid, 'request_post_game_analysis', ply=ply)
        ack = self.ok(c.request('request_post_game_analysis', gid=gid, ply=0))
        jid = ack['job_id']
        self.error(other.request('cancel_post_game_analysis', job_id=jid), 'analysis_not_accessible')
        cancel = c.request('cancel_post_game_analysis', job_id=jid)
        r = c.event('post_game_analysis_result', job_id=jid)
        if cancel.get('success') is True:
            self.assertEqual(r['status'], 'cancelled')
            self.error(r, 'analysis_cancelled')
        else:
            self.error(cancel, 'analysis_not_accessible')
        self.analysis(c, gid, 'request_post_game_analysis', ply=0)

    def test_18_concurrent_engine_jobs(self):
        # Three games exercise concurrent use and queueing with the default 2 engines.
        clients = [self.client(f'pool-{i}') for i in range(3)]
        games = [self.training(c) for c in clients]
        for c, gid in zip(clients, games):
            c.send({'type': 'request_evaluation', 'gid': gid, 'revision': 0})
        jobs = [self.ok(c.ack('request_evaluation'))['job_id'] for c in clients]
        self.assertEqual(len(set(jobs)), 3)
        # Server must continue servicing an unrelated TCP client during searches.
        lobby = self.client('pool-lobby')
        self.ok(lobby.request('list_rooms'))
        for c, gid, jid in zip(clients, games, jobs):
            result = self.ok(c.event('evaluation_result', job_id=jid, gid=gid, revision=0))
            self.assertEqual(result['status'], 'success')
        for c, gid in zip(clients, games):
            self.move(c, gid, 0, 'e2e4')
        for c, gid in zip(clients, games):
            self.ai_move(c, gid, 2)
            self.finish(c, gid)

    def test_19_disconnect_forfeit(self):
        if not (SLOW or os.environ.get('NETCHESS_SLOW_TESTS') == '1'):
            self.skipTest('use --slow to wait for the 60-second reconnect deadline')
        a, b = self.client('disconnect-A'), self.client('disconnect-B')
        self.ok(a.request('join_matchmaking', mode='random', minutes=3))
        self.ok(b.request('join_matchmaking', mode='random', minutes=3))
        gid = b.event('game_started', rid=None)['gid']
        a.close()
        r = b.event('game_finished', gid=gid, timeout=max(75, ASYNC_TIMEOUT))
        self.assertEqual(r['result']['reason'], 'disconnect')
        self.ok(b.request('list_rooms'))

    # ---------------- Local robustness / resource safety ----------------
    def test_20_engine_crash_and_recovery(self):
        if SERVER_PID is None:
            self.skipTest('specify --server-pid for local Stockfish fault injection')
        c = self.client('crash')
        gid = self.training(c)
        # Confirm working engines before injecting a fault.
        self.analysis(c, gid, 'request_hint', revision=0)
        old = wait_until(lambda: engine_children(SERVER_PID), 15,
                         'Stockfish children not found', predicate=lambda x: len(x) == 2)
        stopped = []
        try:
            # Pause only verified direct Stockfish children of the test server.
            # This makes the active job deterministic rather than racing bestmove.
            for pid, identity in old.items():
                signal_engine(SERVER_PID, pid, identity, signal.SIGSTOP)
                stopped.append((pid, identity))
            wait_until(lambda: all(process_is_stopped(pid) for pid, _ in stopped),
                       3, 'Stockfish children did not enter stopped state')
            ack = self.ok(c.request('request_hint', gid=gid, revision=0))
            lobby = self.client('crash-lobby')
            # The event loop schedules the job while the engines are paused.
            time.sleep(1.5)
            self.ok(lobby.request('list_rooms'))
            for pid, identity in stopped:
                signal_engine(SERVER_PID, pid, identity, signal.SIGKILL)
            result = c.event('hint_result', job_id=ack['job_id'], gid=gid, revision=0)
            self.assertIs(result['success'], False, result)
            self.assertIn(result['status'], ('failed', 'timeout'), result)
            self.assertIsInstance(result['error'], str)
            self.history(c, gid, 0)
            self.ok(lobby.request('list_rooms'))
            recovered = wait_until(lambda: engine_children(SERVER_PID), 25,
                                   'Engine pool was not restored',
                                   predicate=lambda x: len(x) == 2 and not set(x) & set(old))
            self.assertEqual(len(recovered), 2)
            self.assertTrue(all(not Path(f'/proc/{pid}').exists() or
                                process_identity(pid) != identity
                                for pid, identity in old.items()), 'Old child not reaped')
            self.analysis(c, gid, 'request_evaluation', revision=0)
            self.move(c, gid, 0, 'e2e4')
            self.ai_move(c, gid, 2)
            self.finish(c, gid)
        finally:
            # Do not leave a paused engine behind if an assertion fails.
            for pid, identity in stopped:
                # Resume the same original child even if the server itself died.
                # Never signal a PID whose process identity has changed.
                if process_identity(pid) == identity:
                    try:
                        os.kill(pid, signal.SIGCONT)
                    except ProcessLookupError:
                        pass

    def test_21_rx_buffer_limit(self):
        # A legal frame just below the 1 MiB bound still works.
        c = self.client('rx-valid', login=False)
        base = frame({'type': 'guest_login', 'username': 'rx-boundary'})
        padded = base[:-1] + b' ' * (1024 * 1024 - 1 - len(base)) + b'\n'
        c.sock.sendall(padded)
        self.ok(c.ack('guest_login'))
        self.ok(c.request('logout'))
        # No newline: crossing the limit must close only the offending socket.
        with socket.create_connection((HOST, PORT), timeout=ASYNC_TIMEOUT) as bad:
            try:
                bad.sendall(b'x' * (1024 * 1024 + 4096))
            except (BrokenPipeError, ConnectionResetError):
                pass
            assert_peer_closed(self, bad, max_bytes=0)
        survivor = self.client('rx-survivor')
        self.ok(survivor.request('list_rooms'))
        self.ok(survivor.request('logout'))

    def test_22_tx_buffer_limit(self):
        # Current protocol has no username length limit below RX capacity.
        # Each get_room_state response is ~700 KiB; 16 compact pipelined
        # requests fit in a single server read and exceed the 4 MiB TX cap.
        c = self.client('tx-pressure', login=False)
        login = self.ok(c.request('guest_login', username='x' * (700 * 1024)))
        c.pid = login['pid']
        rid = self.create_room(c)
        c.event('room_state', rid=rid)
        c.send(*[{'type': 'get_room_state'} for _ in range(16)])
        # Keep this connection unread until an unrelated request is serviced.
        survivor = self.client('tx-survivor')
        self.ok(survivor.request('list_rooms'))
        # Some data may already have reached the kernel before disconnect.
        assert_peer_closed(self, c.sock, max_bytes=16 * 1024 * 1024)
        self.ok(survivor.request('list_rooms'))
        self.ok(survivor.request('logout'))

    def test_23_fd_set_capacity(self):
        if SERVER_PID is None:
            self.skipTest('specify --server-pid for local FD capacity testing')
        import resource
        verify_server_pid(SERVER_PID)
        runner_limit = resource.getrlimit(resource.RLIMIT_NOFILE)[0]
        if runner_limit != resource.RLIM_INFINITY and runner_limit < 1100:
            self.skipTest('test runner needs RLIMIT_NOFILE >= 1100')
        limits = Path(f'/proc/{SERVER_PID}/limits').read_text()
        row = next(line for line in limits.splitlines() if line.startswith('Max open files'))
        soft = row.split()[3]
        if soft != 'unlimited' and int(soft) < 1100:
            self.skipTest('server needs RLIMIT_NOFILE >= 1100 to isolate FD_SETSIZE guard')
        survivor = self.client('fd-survivor')
        baseline = len(list(Path(f'/proc/{SERVER_PID}/fd').iterdir()))
        sockets = []
        rejected = False
        try:
            for _ in range(1024):
                sock = socket.create_connection((HOST, PORT), timeout=5)
                sockets.append(sock)
                # ACK ensures accept has already happened; no large listen backlog.
                try:
                    sock.sendall(frame({'type': 'list_rooms'}))
                    reply = bytearray()
                    while b'\n' not in reply:
                        data = sock.recv(4096)
                        if not data:
                            break
                        reply.extend(data)
                    if not reply:
                        rejected = True
                        break
                    self.assertEqual(json.loads(reply.split(b'\n', 1)[0]),
                                     {'type':'list_rooms','success':False,'error':'not_logged_in'})
                except (ConnectionResetError, BrokenPipeError):
                    rejected = True
                    break
            self.assertTrue(rejected, 'No connection rejected at FD_SETSIZE')
            fds = [int(p.name) for p in Path(f'/proc/{SERVER_PID}/fd').iterdir()]
            self.assertGreaterEqual(max(fds), 1023,
                                    'Connection rejected before reaching the FD boundary')
            self.assertLess(max(fds), 1024, 'Server retained an out-of-range FD')
            self.ok(survivor.request('list_rooms'))
        finally:
            for sock in sockets:
                sock.close()
        wait_until(lambda: len(list(Path(f'/proc/{SERVER_PID}/fd').iterdir())),
                   15, 'Server did not release test sockets', predicate=lambda n: n <= baseline)
        fresh = self.client('fd-recovered')
        self.ok(fresh.request('list_rooms'))
        self.ok(fresh.request('logout'))
        self.ok(survivor.request('logout'))

    def test_24_spectate_training_rejected(self):
        a = self.client('TrainingTarget')
        spectator = self.client('TrainingSpectator')
        gid = self.training(a, color='white', mode='assisted', minutes=0)
        self.error(spectator.request('spectate_player', pid=a.pid),
                   'game_not_spectatable', 'spectate_player')
        self.error(spectator.request('get_game_state', gid=gid),
                   'game_not_accessible', 'get_game_state')
        self.finish(a, gid)



def assert_peer_closed(test, sock, max_bytes):
    deadline = time.monotonic() + ASYNC_TIMEOUT
    received = 0
    while time.monotonic() < deadline:
        if not select.select([sock], [], [], max(0, deadline-time.monotonic()))[0]:
            break
        try:
            data = sock.recv(65536)
        except ConnectionResetError:
            return
        if not data:
            return
        received += len(data)
        test.assertLessEqual(received, max_bytes, 'Unexpected data before disconnect')
    test.fail('Expected server to close the offending connection')


def wait_until(fn, seconds, message, predicate=bool):
    deadline = time.monotonic() + seconds
    while True:
        value = fn()
        if predicate(value):
            return value
        if time.monotonic() >= deadline:
            raise AssertionError(f'{message}: last value={value!r}')
        time.sleep(0.1)


def process_identity(pid):
    try:
        # Linux proc stat: starttime (field 22), avoiding spaces in comm.
        return Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[19]
    except (OSError, IndexError):
        return None


def process_is_stopped(pid):
    try:
        state = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[0]
        return state in ('T', 't')
    except (OSError, IndexError):
        return False


def verify_server_pid(pid):
    if HOST not in ('127.0.0.1', 'localhost') or not sys.platform.startswith('linux'):
        raise ValueError('--server-pid is only supported for local Linux/WSL tests')
    proc = Path(f'/proc/{pid}')
    if pid <= 1 or proc.stat().st_uid != os.getuid():
        raise ValueError('Server PID must be owned by the test runner user')
    if Path(os.readlink(proc / 'exe')).name != 'server':
        raise ValueError('Specified PID is not the NetChess server executable')
    sockets = set()
    for fd in (proc / 'fd').iterdir():
        try:
            link = os.readlink(fd)
        except FileNotFoundError:
            continue
        if link.startswith('socket:['):
            sockets.add(link[8:-1])
    for line in (proc / 'net/tcp').read_text().splitlines()[1:]:
        cols = line.split()
        if (cols[3] == '0A' and int(cols[1].split(':')[1], 16) == PORT
                and cols[9] in sockets):
            return
    raise ValueError('Specified PID does not own the requested TCP listener')


def engine_children(server_pid):
    verify_server_pid(server_pid)
    children = Path(f'/proc/{server_pid}/task/{server_pid}/children').read_text().split()
    engines = {}
    for item in children:
        pid = int(item)
        try:
            exe = Path(os.readlink(f'/proc/{pid}/exe')).name
            identity = process_identity(pid)
            if exe == 'stockfish' and identity is not None:
                engines[pid] = identity
        except (FileNotFoundError, ProcessLookupError):
            continue
    return engines


def signal_engine(server_pid, pid, identity, sig):
    # A pidfd prevents PID reuse between verification and signalling when available.
    if hasattr(os, 'pidfd_open') and hasattr(signal, 'pidfd_send_signal'):
        fd = os.pidfd_open(pid)
        try:
            if engine_children(server_pid).get(pid) != identity:
                raise AssertionError('Stockfish process identity changed')
            signal.pidfd_send_signal(fd, sig)
        finally:
            os.close(fd)
    else:
        if engine_children(server_pid).get(pid) != identity:
            raise AssertionError('Stockfish process identity changed')
        os.kill(pid, sig)


def main():
    global HOST, PORT, ASYNC_TIMEOUT, SLOW, TRACE, SERVER_PID
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--host', default=HOST)
    parser.add_argument('--port', type=int, default=PORT)
    parser.add_argument('--timeout', type=float, default=ASYNC_TIMEOUT,
                        help='asynchronous test timeout (legacy exact-order tests keep 5 seconds)')
    parser.add_argument('--slow', action='store_true', help='enable optional expiration/clock tests')
    parser.add_argument('--trace', action='store_true', help='trace asynchronous tests')
    parser.add_argument('--server-pid', type=int,
                        help='explicit PID of disposable local server; enables crash and FD tests')
    args, rest = parser.parse_known_args()
    HOST, PORT, ASYNC_TIMEOUT, SLOW, TRACE, SERVER_PID = (
        args.host, args.port, args.timeout, args.slow, args.trace, args.server_pid)
    if ASYNC_TIMEOUT <= 0:
        parser.error('--timeout must be positive')
    if SLOW:
        os.environ['NETCHESS_SLOW_TESTS'] = '1'
    if '-h' in rest or '--help' in rest:
        parser.print_help()
        print('\nStandard unittest options:')
    else:
        try:
            if SERVER_PID is not None:
                verify_server_pid(SERVER_PID)
            with socket.create_connection((HOST, PORT), timeout=5):
                pass
        except (OSError, ValueError) as exc:
            parser.error(str(exc))
        print(f'NetChess Arena | {HOST}:{PORT} | async timeout={ASYNC_TIMEOUT}s', flush=True)
    # skipUnless decorators were evaluated at import time. Enable the opt-in
    # application slow methods when --slow is provided (midnight remains opt-in).
    if SLOW:
        for name in ('test_39_pending_request_expiration', 'test_65_idle_clock_timeout',
                     'test_66_disconnect_forfeit_before_clock_timeout',
                     'test_73_expired_owner_seat_fill_and_empty_room_deletion',
                     'test_82_direct_game_disconnect_forfeit', 'test_101_timeout_against_bare_king',
                     'test_108_heartbeat_idle_and_activity', 'test_109_heartbeat_timeout_resume'):
            method = getattr(ApplicationTests, name)
            if hasattr(method, '__wrapped__'):
                setattr(ApplicationTests, name, method.__wrapped__)
            getattr(ApplicationTests, name).__unittest_skip__ = False
    unittest.main(argv=[sys.argv[0], *rest], verbosity=2)


if __name__ == '__main__':
    main()
