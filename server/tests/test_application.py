"""NetChess Arena application integration tests (server must be running)."""

import json
import select
import socket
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
                          "error", "unknown_request")
        self.login(c)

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


if __name__ == "__main__":
    unittest.main(verbosity=2)
