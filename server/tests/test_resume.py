"""Opt-in heartbeat/resume tests on a disposable full-app server."""
import json
import os
import socket
import time
import unittest

class Peer:
    def __init__(self):
        self.sock=socket.create_connection(("127.0.0.1",8080),timeout=5)
        self.file=self.sock.makefile("rb")
    def request(self,kind,**args):
        self.sock.sendall((json.dumps({"type":kind,**args})+"\n").encode())
        while True:
            line=self.file.readline()
            if not line: raise EOFError("server disconnected")
            msg=json.loads(line)
            if msg.get("type") in (kind,"error") and "success" in msg: return msg
    def close(self):
        self.file.close()
        self.sock.close()

class ResumeTests(unittest.TestCase):
    def peer(self):
        p=Peer(); self.addCleanup(p.close); return p
    def login(self,p,name):
        ack=p.request("guest_login",username=name,resume=True)
        self.assertTrue(ack["success"])
        self.assertEqual(len(ack["resume_token"]),64)
        self.assertEqual(ack["heartbeat_seconds"],10)
        return ack
    def reconnect(self,token):
        deadline=time.monotonic()+5
        while True:
            p=self.peer(); ack=p.request("resume",token=token)
            if ack.get("error")!="session_online": return p,ack
            p.close()
            if time.monotonic()>=deadline: self.fail("old binding did not clear")
            time.sleep(.05)
    def test_rotation(self):
        p=self.peer()
        legacy=p.request("guest_login",username="Legacy")
        self.assertEqual(set(legacy),{"type","success","pid"})
        self.assertTrue(p.request("logout")["success"])
        login=self.login(p,"ResumeTest")
        token=login["resume_token"]
        q=self.peer()
        self.assertEqual(q.request("resume",token=token)["error"],"session_online")
        self.assertEqual(q.request("resume",token="0"*64)["error"],"invalid_resume_token")
        p.close()
        r,ack=self.reconnect(token)
        self.assertTrue(ack["success"])
        self.assertEqual(ack["pid"],login["pid"])
        self.assertNotEqual(ack["resume_token"],token)
        self.assertEqual(q.request("resume",token=token)["error"],"invalid_resume_token")
        new=ack["resume_token"]
        self.assertTrue(r.request("logout")["success"])
        self.assertEqual(q.request("resume",token=new)["error"],"invalid_resume_token")
    def test_active_room_snapshot(self):
        a,b=self.peer(),self.peer()
        aa=self.login(a,"ResumeA");self.login(b,"ResumeB")
        room=a.request("create_room",name="Resume room",mode="casual",minutes=3,rated=False,is_private=False)
        self.assertTrue(room["success"]);rid=room["rid"]
        self.assertTrue(b.request("join_room",rid=rid)["success"])
        for p in (a,b):self.assertTrue(p.request("take_seat")["success"])
        for p in (a,b):self.assertTrue(p.request("set_ready",ready=True)["success"])
        gid=a.request("get_room_state")["current_game"]
        self.assertIsNotNone(gid)
        gs=a.request("get_game_state",gid=gid)
        mover=a if gs["white"]==aa["pid"] else b
        self.assertTrue(mover.request("make_move",gid=gid,revision=gs["revision"],uci="e2e4")["success"])
        a.close()
        r,ack=self.reconnect(aa["resume_token"])
        self.assertTrue(ack["success"])
        self.assertEqual(ack["pid"],aa["pid"])
        self.assertEqual(ack["room"]["rid"],rid)
        self.assertEqual(ack["game"]["gid"],gid)
        self.assertEqual(ack["history"][0]["uci"],"e2e4")
        self.assertEqual(ack["game"]["revision"],ack["history_revision"])
        self.assertTrue(r.request("resign",gid=gid)["success"])
        self.assertTrue(r.request("leave_room")["success"])
        self.assertTrue(b.request("leave_room")["success"])
    @unittest.skipUnless(os.environ.get("NETCHESS_RESUME_SLOW")=="1","30-second heartbeat")
    def test_idle_timeout(self):
        a,b=self.peer(),self.peer()
        old=self.login(a,"IdleResume");self.login(b,"AlivePing")
        deadline=time.monotonic()+33
        while time.monotonic()<deadline:
            self.assertTrue(b.request("ping")["success"]);time.sleep(5)
        with self.assertRaises((EOFError,OSError)):a.request("ping")
        r,ack=self.reconnect(old["resume_token"])
        self.assertTrue(ack["success"])
        self.assertEqual(ack["pid"],old["pid"])
        self.assertTrue(r.request("logout")["success"])
        self.assertTrue(b.request("logout")["success"])
    @unittest.skipUnless(os.environ.get("NETCHESS_RESUME_SLOW")=="1","60-second expiry")
    def test_expired_token(self):
        a=self.peer();old=self.login(a,"ExpiredResume");a.close()
        time.sleep(62)
        self.assertEqual(self.peer().request("resume",token=old["resume_token"])["error"],"invalid_resume_token")

if __name__=="__main__":unittest.main()
