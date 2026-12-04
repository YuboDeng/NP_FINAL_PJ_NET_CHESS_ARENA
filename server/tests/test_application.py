"""NetChess Arena application integration tests (server must be running)."""

import json
import os
import select
import socket
import time
import unittest

HOST = "127.0.0.1"
PORT = 8080
TIMEOUT = 5


def frame(request):
    return (json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8")


class Client:
    def __init__(self):
        self.sock = socket.create_connection((HOST, PORT), timeout=TIMEOUT)
        self.reader = self.sock.makefile("rb")

    def close(self):
        self.reader.close()
        self.sock.close()

    def send(self, request):
        self.sock.sendall(frame(request))

    def receive(self):
        line = self.reader.readline()
        if not line:
            raise AssertionError("Server closed the connection before replying")
        if not line.endswith(b"\n"):
            raise AssertionError("Response is missing its newline delimiter")
        return json.loads(line)

    def request(self, request):
        self.send(request)
        return self.receive()


class ApplicationTests(unittest.TestCase):
    def client(self):
        client = Client()
        self.addCleanup(client.close)
        return client

    def login(self, client, username="Alice"):
        response = client.request({"type": "guest_login", "username": username})
        self.assertEqual(response.get("type"), "guest_login")
        self.assertIs(response.get("success"), True)
        pid = response.get("pid")
        self.assertIs(type(pid), int)
        self.assertGreaterEqual(pid, 0)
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
        # The current lifecycle retains disconnected room members.
        a, b = self.client(), self.client()
        pa, pb = self.login(a, "Alice"), self.login(b, "Bob")
        rid = self.create_room(a)
        self.join_room(b, rid, pb, "Bob", (a,))
        b.close()
        deadline = time.monotonic() + TIMEOUT
        while True:
            state = self.get_room_state(a)
            members = {m["pid"]: m for m in state["members"]}
            self.assertIn(pb, members)
            if not members[pb]["online"]:
                break
            self.assertLess(time.monotonic(), deadline, "Disconnect not reflected in snapshot")
            time.sleep(0.05)
        self.assertEqual(members[pb], {"pid": pb, "username": "Bob", "online": False})
        self.assertEqual(members[pa], {"pid": pa, "username": "Alice", "online": True})
        # The offline member cannot leave through the current public protocol.
        # Restart the test server after this case; lifecycle cleanup is not implemented yet.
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


if __name__ == "__main__":
    unittest.main(verbosity=2)
