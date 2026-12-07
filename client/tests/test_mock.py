import json
import pathlib
import queue
import socket
import subprocess
import threading
import time
import unittest

CLI = pathlib.Path(__file__).resolve().parents[1] / "build/client_cli"

class MockTest(unittest.TestCase):
    def test_events_before_ack(self):
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            s.listen(1)
            s.settimeout(5)
            p = subprocess.Popen([str(CLI), "127.0.0.1", str(s.getsockname()[1])],
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            q = queue.Queue()
            def reader():
                for line in p.stdout:
                    q.put(json.loads(line))
            thread = threading.Thread(target=reader, daemon=True)
            thread.start()
            def wait(pred):
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    msg = q.get(timeout=max(0.01, deadline-time.monotonic()))
                    if pred(msg):
                        return msg
                self.fail("state not received")
            try:
                peer, _ = s.accept()
                with peer:
                    peer.settimeout(5)
                    r = peer.makefile("rb")
                    wait(lambda v: v.get("connected"))
                    p.stdin.write('{"type":"guest_login","username":"Test"}\n')
                    p.stdin.flush()
                    self.assertEqual(json.loads(r.readline())["type"], "guest_login")
                    peer.sendall(b'{"type":"guest_')
                    time.sleep(.02)
                    peer.sendall(b'login","success":true,"pid":0}\n')
                    wait(lambda v: v.get("pid") == 0)
                    p.stdin.write('{"type":"create_room","name":"R","mode":"casual","minutes":3,"rated":false,"is_private":false}\n')
                    p.stdin.flush()
                    self.assertEqual(json.loads(r.readline())["type"], "create_room")
                    peer.sendall(b'{"type":"room_state","rid":0,"current_game":null,"owner":0}\n{"type":"create_room","success":true,"rid":0}\n')
                    v = wait(lambda v: (v.get("ack") or {}).get("type") == "create_room")
                    self.assertEqual(v["room"]["rid"], 0)
                    self.assertFalse(v["busy"])
                    r.close()
                wait(lambda v: not v.get("connected"))
            finally:
                p.terminate()
                p.wait(timeout=5)
                p.stdin.close()
                p.stdout.close()

if __name__ == "__main__":
    unittest.main()
