#!/usr/bin/env python3
"""Local browser UI; the existing C++ CLI remains the sole chess network client."""
import argparse
import hmac
import json
import pathlib
import queue
import secrets
import threading
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from app import Bridge

ASSETS = pathlib.Path(__file__).resolve().parent / "web"
STATIC = {"/": ("index.html", "text/html; charset=utf-8"),
          "/app.js": ("app.js", "text/javascript; charset=utf-8"),
          "/board.js": ("board.js", "text/javascript; charset=utf-8"),
          "/style.css": ("style.css", "text/css; charset=utf-8")}
COMMANDS = set("""list_rooms create_room join_room request_join_room cancel_join_request
leave_room get_room_state approve_join_request reject_join_request get_pending_requests
transfer_owner change_game_settings change_room_mode assign_players take_seat leave_seat
join_queue leave_queue set_ready room_chat spectate_player get_game_state get_game_history
undo_move resign offer_draw respond_draw claim_draw join_matchmaking leave_matchmaking
request_rematch respond_rematch create_training_game request_hint request_evaluation
cancel_assistance request_post_game_analysis cancel_post_game_analysis logout
local_move local_cancel_premove local_analysis_open local_analysis_close
local_analysis_move local_analysis_undo local_analysis_redo""".split())

class Session:
    def __init__(self):
        self.bridge = Bridge()
        self.lock = threading.Lock()
        self.state = {"connected": False, "status": "Ready to connect"}
        self.generation = 0
        self.login = None
        self.name = ""
        self.seq = 0
        self.events = []
    def drain(self):
        for _ in range(32):
            try:
                generation, item = self.bridge.inbox.get_nowait()
            except queue.Empty:
                break
            if generation != self.bridge.generation:
                continue
            self.state = item
            self.seq += 1
            self.events.append({"seq": self.seq, "state": item})
            self.events = self.events[-32:]
            if self.login and item.get("connected") and not item.get("busy"):
                if self.bridge.send({"type": "guest_login", "username": self.login}):
                    self.login = None
            elif not item.get("connected") and self.bridge.proc and self.bridge.proc.poll() is not None:
                self.login = None
    def view(self, since=-1):
        with self.lock:
            self.drain()
            return {"seq": self.seq, "generation": self.generation, "name": self.name,
                    "state": self.state, "events": [e for e in self.events if e["seq"]>since]}
    def command(self, msg):
        with self.lock:
            self.drain()
            kind = msg.get("type")
            if kind == "local_connect":
                host, port, name = msg.get("host"), msg.get("port"), msg.get("name")
                if not isinstance(host, str) or not host.strip() or len(host)>100 or type(port) is not int or not 1<=port<=65535 or not isinstance(name,str) or not name.strip() or len(name.encode())>80:
                    return False, "Invalid server address, port or display name"
                try:
                    self.bridge.start(host.strip(), port)
                except OSError:
                    return False, "Build client first: make -C client"
                self.generation += 1
                self.seq += 1
                self.events = []
                self.name = name.strip()
                self.login = self.name
                self.state = {"connected": False, "status": "Connecting", "connecting": True}
                return True, ""
            if kind == "local_disconnect":
                self.bridge.stop()
                self.generation += 1
                self.seq += 1
                self.events = []
                self.login = None
                self.state = {"connected": False, "status": "Disconnected"}
                return True, ""
            if not isinstance(kind,str) or kind not in COMMANDS or any(k in msg for k in ("password","token","resume_token")):
                return False, "Unsupported command"
            if not self.state.get("connected") or self.state.get("pid") is None:
                return False, "Sign in first"
            if self.state.get("busy") and kind not in ("local_cancel_premove","local_analysis_close"):
                return False, "Wait for current action"
            return (True, "") if self.bridge.send(msg) else (False, "Client unavailable")

def serve(port=0, open_browser=True):
    session, token = Session(), secrets.token_urlsafe(32)
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass
        def send_data(self, code, content, mime):
            self.send_response(code)
            self.send_header("Content-Type", mime)
            self.send_header("Content-Length", str(len(content)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self' data:; form-action 'none'; frame-ancestors 'none'; base-uri 'none'")
            self.end_headers()
            try:
                self.wfile.write(content)
            except (BrokenPipeError, ConnectionResetError):
                pass
        def reply(self, code, obj):
            self.send_data(code, json.dumps(obj, ensure_ascii=True).encode(), "application/json")
        def host_ok(self):
            return self.headers.get("Host") == "127.0.0.1:"+str(self.server.server_port)
        def authorized(self):
            return self.host_ok() and hmac.compare_digest(self.headers.get("X-NetChess-Token","").encode("utf8"),token.encode("ascii"))
        def do_GET(self):
            if not self.host_ok():
                self.reply(403, {"error":"Local access only"})
                return
            if self.path.startswith("/api/state?"):
                if not self.authorized():
                    self.reply(403, {"error":"Open the launch URL"})
                    return
                try:
                    since=int(self.path.split("?",1)[1].removeprefix("since="))
                except ValueError:
                    self.reply(400, {"error":"Invalid sequence"})
                    return
                self.reply(200, session.view(since))
                return
            asset=STATIC.get(self.path)
            if not asset:
                self.reply(404, {"error":"Not found"})
                return
            self.send_data(200,(ASSETS/asset[0]).read_bytes(),asset[1])
        def do_POST(self):
            origin="http://127.0.0.1:"+str(self.server.server_port)
            if self.path!="/api/command" or not self.authorized() or self.headers.get("Origin")!=origin:
                self.reply(403, {"error":"Local UI authorization required"})
                return
            try:
                length=int(self.headers.get("Content-Length","0"))
                if not 0<length<=16384:
                    raise ValueError()
                msg=json.loads(self.rfile.read(length))
                if not isinstance(msg,dict):
                    raise ValueError()
                ok,err=session.command(msg)
                self.reply(200 if ok else 409,{"ok":ok,"error":err})
            except (ValueError,UnicodeError):
                self.reply(400,{"error":"Invalid command"})
    httpd=ThreadingHTTPServer(("127.0.0.1",port),Handler)
    url=f"http://127.0.0.1:{httpd.server_port}/#{token}"
    print("NetChess Arena 3D — open this URL in your local browser:\n"+url,flush=True)
    if open_browser:
        threading.Thread(target=lambda:webbrowser.open(url),daemon=True).start()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        session.bridge.stop()
        httpd.server_close()

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--port",type=int,default=0)
    parser.add_argument("--no-open",action="store_true")
    args=parser.parse_args()
    serve(args.port,not args.no_open)
