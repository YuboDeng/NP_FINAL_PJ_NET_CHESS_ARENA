"""Run against a built server on localhost:8080 with Stockfish installed.
Tests consume unsolicited events independently of request acknowledgements.
"""
import json
import socket
import unittest

class Client:
    def __init__(self):
        self.sock = socket.create_connection(("127.0.0.1", 8080), timeout=60)
        self.reader = self.sock.makefile("rb")
        self.events = []

    def close(self):
        self.reader.close()
        self.sock.close()

    def receive(self):
        line = self.reader.readline()
        if not line:
            raise AssertionError("Server closed connection")
        return json.loads(line)

    def request(self, kind, **fields):
        self.sock.sendall((json.dumps(dict(type=kind, **fields)) + "\n").encode())
        while True:
            msg = self.receive()
            if msg.get("type") == kind and "success" in msg:
                return msg
            if msg.get("type") == "error":
                raise AssertionError(msg)
            self.events.append(msg)

    def event(self, kind, **fields):
        def matches(msg):
            return msg.get("type") == kind and all(msg.get(k) == v for k, v in fields.items())
        for i, msg in enumerate(self.events):
            if matches(msg):
                return self.events.pop(i)
        while True:
            msg = self.receive()
            if matches(msg):
                return msg
            self.events.append(msg)

class StockfishIntegration(unittest.TestCase):
    def client(self):
        c = Client()
        self.addCleanup(c.close)
        self.assertTrue(c.request("guest_login", username="Engine test")["success"])
        return c

    def training(self, c, color="white", mode="assisted"):
        r = c.request("create_training_game", color=color, mode=mode, minutes=0, difficulty=5)
        self.assertTrue(r["success"], r)
        return r["gid"]

    def test_ai_white_first(self):
        c = self.client()
        gid = self.training(c, color="black")
        m = c.event("move_made", gid=gid, pid=None)
        self.assertEqual(m["revision"], 1)
        self.assertTrue(c.request("resign", gid=gid)["success"])

    def test_hint_evaluation_undo_and_post_game(self):
        c = self.client()
        gid = self.training(c)
        ack = c.request("request_hint", gid=gid, revision=0)
        self.assertTrue(ack["success"], ack)
        hint = c.event("hint_result", job_id=ack["job_id"])
        self.assertTrue(hint["success"], hint)
        ack = c.request("request_evaluation", gid=gid, revision=0)
        self.assertTrue(ack["success"], ack)
        ev = c.event("evaluation_result", job_id=ack["job_id"])
        self.assertTrue(ev["success"], ev)
        self.assertEqual(ev["info"]["score"]["perspective"], "white")
        self.assertTrue(c.request("make_move", gid=gid, revision=0, uci="e2e4")["success"])
        m = c.event("move_made", gid=gid, pid=None)
        self.assertEqual(m["revision"], 2)
        r = c.request("undo_move", gid=gid, revision=2)
        self.assertTrue(r["success"], r)
        self.assertEqual(r["revision"], 3)
        history = c.request("get_game_history", gid=gid)
        self.assertEqual(history["ply"], 0)
        self.assertTrue(c.request("resign", gid=gid)["success"])
        c.event("game_finished", gid=gid)
        ack = c.request("request_post_game_analysis", gid=gid, ply=0)
        self.assertTrue(ack["success"], ack)
        result = c.event("post_game_analysis_result", job_id=ack["job_id"])
        self.assertTrue(result["success"], result)

    def test_challenge_denies_assistance(self):
        c = self.client()
        gid = self.training(c, mode="challenge")
        for kind in ("request_hint", "request_evaluation", "undo_move"):
            self.assertFalse(c.request(kind, gid=gid, revision=0)["success"])
        self.assertTrue(c.request("resign", gid=gid)["success"])

    def test_cancel_assistance(self):
        c = self.client()
        gid = self.training(c)
        ack = c.request("request_hint", gid=gid, revision=0)
        self.assertTrue(ack["success"], ack)
        cancel = c.request("cancel_assistance", job_id=ack["job_id"])
        result = c.event("hint_result", job_id=ack["job_id"])
        if cancel["success"]:
            self.assertEqual(result["status"], "cancelled")
        else:
            # The search may finish before the cancel reaches the server.
            self.assertEqual(cancel["error"], "assistance_not_accessible")
        self.assertTrue(c.request("resign", gid=gid)["success"])

    def test_invalid_difficulty(self):
        c = self.client()
        for difficulty in (-1, 21, 2**32):
            r = c.request("create_training_game", color="white", mode="assisted",
                          minutes=0, difficulty=difficulty)
            self.assertFalse(r["success"], r)

if __name__ == "__main__":
    unittest.main()
