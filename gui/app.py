#!/usr/bin/env python3
"""Desktop reference UI. The C++ client owns the TCP connection."""
import json
import pathlib
import queue
import subprocess
import threading
import time
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog

ROOT = pathlib.Path(__file__).resolve().parents[1]
START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
PIECES = dict(zip("KQRBNPkqrbnp", "♔♕♖♗♘♙♚♛♜♝♞♟"))

def squares(fen):
    out = {}
    ranks = fen.split()[0].split("/")
    if len(ranks) != 8:
        return out
    for row, rank in enumerate(ranks):
        col = 0
        for p in rank:
            if p in "12345678":
                col += int(p)
            elif col < 8:
                out[chr(97+col)+str(8-row)] = p
                col += 1
    return out

class Bridge:
    def __init__(self):
        self.proc = None
        self.inbox = queue.Queue(maxsize=32)
        self.generation = 0

    def stop(self):
        self.generation += 1
        p, self.proc = self.proc, None
        if p:
            if p.poll() is None:
                p.terminate()
            def reap():
                try:
                    p.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
                p.stdin.close()
            threading.Thread(target=reap, daemon=True).start()

    def start(self, host, port):
        self.stop()
        self.proc = subprocess.Popen(
            [str(ROOT/"client/build/client_cli"), host, str(port)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        p, generation = self.proc, self.generation
        def publish(msg):
            item = (generation, msg)
            try:
                self.inbox.put_nowait(item)
            except queue.Full:
                try:
                    self.inbox.get_nowait()
                except queue.Empty:
                    pass
                try:
                    self.inbox.put_nowait(item)
                except queue.Full:
                    pass
        def read():
            try:
                for line in p.stdout:
                    publish(json.loads(line))
            except (ValueError, OSError):
                pass
            finally:
                p.stdout.close()
                publish({"connected":False, "status":"Client stopped"})
        threading.Thread(target=read, daemon=True).start()

    def send(self, msg):
        if not self.proc or self.proc.poll() is not None:
            return False
        try:
            data = json.dumps(msg, separators=(",", ":"), ensure_ascii=True)
            if len(data) > 65536:
                return False
            self.proc.stdin.write(data+"\n")
            self.proc.stdin.flush()
            return True
        except (OSError, ValueError):
            return False

class App:
    def __init__(self, root):
        self.root, self.bridge = root, Bridge()
        self.state = {}
        self.buttons = []
        self.selected = None
        self.flipped = False
        self.clock_at = time.monotonic()
        self.wait_until = 0
        root.title("NetChess Arena — reference client")
        root.geometry("1240x820")
        root.minsize(1000, 680)
        self.status = tk.StringVar(value="Disconnected")
        top = ttk.Frame(root, padding=10)
        top.pack(fill="x")
        self.host = tk.StringVar(value="127.0.0.1")
        self.port = tk.StringVar(value="8080")
        self.name = tk.StringVar(value="Guest")
        for label, var, width in [("Host",self.host,15),("Port",self.port,6),("Guest",self.name,15)]:
            ttk.Label(top,text=label).pack(side="left",padx=3)
            ttk.Entry(top,textvariable=var,width=width).pack(side="left")
        ttk.Button(top,text="Connect",command=self.connect).pack(side="left",padx=4)
        ttk.Button(top,text="Disconnect",command=self.disconnect).pack(side="left")
        self.btn(top,"Login",lambda:self.send("guest_login",username=self.name.get()),"login")
        self.btn(top,"Logout",lambda:self.send("logout"),"lobby")
        ttk.Label(root,textvariable=self.status,padding=(12,4)).pack(fill="x")
        pane = ttk.Panedwindow(root,orient="horizontal")
        pane.pack(fill="both",expand=True,padx=10,pady=5)
        left,right = ttk.Frame(pane),ttk.Frame(pane)
        pane.add(left,weight=1);pane.add(right,weight=1)
        self.title = tk.StringVar(value="No game")
        self.clock = tk.StringVar(value="")
        ttk.Label(left,textvariable=self.title,font=("TkDefaultFont",14,"bold")).pack(anchor="w")
        ttk.Label(left,textvariable=self.clock,font=("TkDefaultFont",16,"bold")).pack(anchor="w")
        self.board = tk.Canvas(left,width=490,height=490,highlightthickness=0,bg="#dde3df")
        self.board.pack(fill="both",expand=True)
        self.board.bind("<Configure>",lambda _:self.draw())
        self.board.bind("<ButtonPress-1>",self.press)
        self.board.bind("<ButtonRelease-1>",self.release)
        row=self.row(left)
        ttk.Button(row,text="Flip",command=self.flip).pack(side="left")
        self.btn(row,"Cancel premove",lambda:self.local("local_cancel_premove"),"playing")
        self.btn(row,"Resign",lambda:self.confirm_game("resign"),"playing")
        self.btn(row,"Offer draw",lambda:self.game_send("offer_draw"),"playing")
        self.btn(row,"Accept",lambda:self.game_send("respond_draw",accept=True),"draw")
        self.btn(row,"Decline",lambda:self.game_send("respond_draw",accept=False),"draw")
        row=self.row(left)
        self.uci=tk.StringVar()
        ttk.Entry(row,textvariable=self.uci,width=12).pack(side="left")
        self.btn(row,"Move",lambda:self.move(self.uci.get()),"board")
        self.btn(row,"Claim draw",self.claim,"playing")
        self.btn(row,"Undo practice",lambda:self.game_send("undo_move",revision=self.game().get("revision")),"assisted")
        self.btn(row,"Hint",lambda:self.game_send("request_hint",revision=self.game().get("revision")),"assist")
        self.btn(row,"Evaluate",lambda:self.game_send("request_evaluation",revision=self.game().get("revision")),"assist")
        tabs=ttk.Notebook(right);tabs.pack(fill="both",expand=True)
        lobby,room,train,replay,events=[ttk.Frame(tabs,padding=8) for _ in range(5)]
        for f,title in zip((lobby,room,train,replay,events),("Lobby","Room","Training","Replay / Analysis","Events")):
            tabs.add(f,text=title)
        self.filter=tk.StringVar()
        ttk.Entry(lobby,textvariable=self.filter).pack(fill="x")
        self.filter.trace_add("write",lambda *_:self.refresh_rooms())
        self.rooms=self.tree(lobby,("rid","name","mode","private","members"),(50,140,90,65,65))
        row=self.row(lobby)
        self.btn(row,"Refresh",lambda:self.send("list_rooms"),"auth")
        self.btn(row,"Join / apply",self.join,"lobby")
        self.btn(row,"Cancel application",lambda:self.ask_id("cancel_join_request","rid"),"auth")
        self.btn(row,"Spectate pid",lambda:self.ask_id("spectate_player","pid"),"lobby")
        self.room_name=tk.StringVar(value="Chess room")
        self.mode=tk.StringVar(value="casual")
        self.minutes=tk.StringVar(value="3")
        self.private=tk.BooleanVar(value=False)
        ttk.Label(lobby,text="New room name").pack(anchor="w")
        ttk.Entry(lobby,textvariable=self.room_name).pack(fill="x")
        row=self.row(lobby)
        self.combo(row,self.mode,("casual","manual","arena","rotation"),10)
        self.combo(row,self.minutes,("1","3","5","10"),5)
        ttk.Checkbutton(row,text="Private",variable=self.private).pack(side="left")
        self.btn(row,"Create",self.create,"lobby")
        row=self.row(lobby)
        self.btn(row,"Random match",lambda:self.send("join_matchmaking",mode="random",minutes=int(self.minutes.get())),"lobby")
        self.btn(row,"Cancel match",lambda:self.send("leave_matchmaking"),"queued")
        self.btn(row,"Match status",lambda:self.send("get_matchmaking_state"),"auth")
        self.room_info=tk.StringVar()
        ttk.Label(room,textvariable=self.room_info,wraplength=500).pack(fill="x")
        self.members=self.tree(room,("pid","name","online","seat","ready"),(45,120,60,60,60))
        row=self.row(room)
        for title,kind,gate in [("Take seat","take_seat","room"),("Leave seat","leave_seat","room"),("Queue","join_queue","room"),("Leave queue","leave_queue","room")]:
            self.btn(row,title,lambda k=kind:self.leave(k) if k=="leave_seat" else self.send(k),gate)
        self.btn(row,"Ready",lambda:self.send("set_ready",ready=True),"room")
        self.btn(row,"Unready",lambda:self.send("set_ready",ready=False),"room")
        row=self.row(room)
        self.btn(row,"Leave room",lambda:self.leave("leave_room"),"room")
        self.btn(row,"Refresh",lambda:self.send("get_room_state"),"room")
        self.btn(row,"Transfer",lambda:self.ask_id("transfer_owner","pid"),"owner")
        self.btn(row,"Assign",self.assign,"owner_idle")
        self.btn(row,"Mode",self.change_mode,"owner_idle")
        self.btn(row,"Settings",self.settings,"owner_idle")
        row=self.row(room)
        self.btn(row,"Pending requests",lambda:self.send("get_pending_requests"),"owner")
        self.btn(row,"Approve",lambda:self.ask_id("approve_join_request","pid"),"owner")
        self.btn(row,"Reject",lambda:self.ask_id("reject_join_request","pid"),"owner")
        self.pending=tk.StringVar()
        ttk.Label(room,textvariable=self.pending,wraplength=500).pack(fill="x")
        self.chat=tk.Text(room,height=7,wrap="word",state="disabled")
        self.chat.pack(fill="both",expand=True)
        row=self.row(room);self.chat_msg=tk.StringVar()
        ttk.Entry(row,textvariable=self.chat_msg).pack(side="left",fill="x",expand=True)
        self.btn(row,"Send",self.chat_send,"room")
        self.training=tk.StringVar(value="assisted")
        self.color=tk.StringVar(value="random")
        self.train_minutes=tk.StringVar(value="0")
        self.skill=tk.IntVar(value=5)
        for label,var,opts in [("Mode",self.training,("challenge","assisted")),("Color",self.color,("white","black","random")),("Time (0 = unlimited)",self.train_minutes,("0","1","3","5","10"))]:
            ttk.Label(train,text=label).pack(anchor="w",pady=4)
            ttk.Combobox(train,textvariable=var,values=opts,state="readonly").pack(fill="x")
        ttk.Label(train,text="Stockfish skill 0–20").pack(anchor="w")
        ttk.Spinbox(train,from_=0,to=20,textvariable=self.skill).pack(fill="x")
        row=self.row(train)
        self.btn(row,"Start training",self.train,"lobby")
        self.btn(row,"Cancel assistance",lambda:self.cancel(False),"auth")
        self.job_text=tk.Text(train,height=15,state="disabled",wrap="word")
        self.job_text.pack(fill="both",expand=True)
        self.replay_source=tk.StringVar(value="Live history")
        self.replay_combo=ttk.Combobox(replay,textvariable=self.replay_source,state="readonly")
        self.replay_combo.pack(fill="x")
        self.replay_combo.bind("<<ComboboxSelected>>",lambda _:self.update_ply())
        self.ply=tk.DoubleVar(value=0)
        self.slider=ttk.Scale(replay,from_=0,to=0,variable=self.ply)
        self.slider.pack(fill="x",pady=8)
        self.ply_label=tk.StringVar(value="Ply 0")
        ttk.Label(replay,textvariable=self.ply_label).pack(anchor="w")
        self.ply.trace_add("write",lambda *_:self.ply_label.set("Ply "+str(int(self.ply.get()))))
        row=self.row(replay)
        self.btn(row,"Open at ply",self.analysis_open,"analysis_ready")
        self.btn(row,"Undo",lambda:self.local("local_analysis_undo"),"analysis")
        self.btn(row,"Redo",lambda:self.local("local_analysis_redo"),"analysis")
        ttk.Button(row,text="Return to live",command=lambda:self.local("local_analysis_close")).pack(side="left")
        row=self.row(replay)
        self.btn(row,"Analyze finished ply",self.post,"finished")
        self.btn(row,"Cancel analysis",lambda:self.cancel(True),"auth")
        self.btn(row,"Rematch",self.rematch,"lobby")
        self.btn(row,"Accept",lambda:self.rematch_reply(True),"lobby")
        self.btn(row,"Decline",lambda:self.rematch_reply(False),"lobby")
        self.history=tk.Text(replay,height=15,state="disabled",wrap="word")
        self.history.pack(fill="both",expand=True)
        self.events=tk.Text(events,state="disabled",wrap="word")
        self.events.pack(fill="both",expand=True)
        root.protocol("WM_DELETE_WINDOW",self.close)
        self.refresh()
        self.tick()

    def row(self,parent):
        f=ttk.Frame(parent);f.pack(fill="x",pady=3);return f
    def btn(self,parent,title,fn,gate):
        b=ttk.Button(parent,text=title,command=fn);b.pack(side="left",padx=1);self.buttons.append((b,gate));return b
    def combo(self,parent,var,opts,width):
        ttk.Combobox(parent,textvariable=var,values=opts,state="readonly",width=width).pack(side="left")
    def tree(self,parent,columns,widths):
        t=ttk.Treeview(parent,columns=columns,show="headings",height=7)
        for c,w in zip(columns,widths):t.heading(c,text=c.title());t.column(c,width=w)
        t.pack(fill="x",pady=4);return t
    def connect(self):
        try:
            port=int(self.port.get())
            if not 1<=port<=65535:raise ValueError()
            self.bridge.start(self.host.get().strip(),port)
            self.state={};self.selected=None;self.wait_until=0;self.refresh()
        except (OSError,ValueError):
            messagebox.showerror("Connection","Check port and build client first.")
    def disconnect(self):
        if self.state.get("playing") and not messagebox.askyesno("Disconnect","Active game may be forfeited. Continue?"):return
        self.bridge.stop();self.state={};self.refresh()
    def close(self):
        self.bridge.stop();self.root.destroy()
    def game(self):return self.state.get("game") or {}
    def room(self):return self.state.get("room") or {}
    def send(self,t,**kw):
        if not self.state.get("connected") or self.state.get("busy") or time.monotonic()<self.wait_until:
            self.status.set("Wait for connection / ACK");return False
        if self.bridge.send({"type":t,**kw}):
            self.wait_until=time.monotonic()+0.12;return True
        self.status.set("Request not sent");return False
    def local(self,t,**kw):return self.bridge.send({"type":t,**kw})
    def game_send(self,t,**kw):
        if self.game().get("gid") is not None:self.send(t,gid=self.game()["gid"],**kw)
    def confirm_game(self,t):
        if messagebox.askyesno("Confirm","Resign this game?"):self.game_send(t)
    def leave(self,t):
        if not self.state.get("playing") or messagebox.askyesno("Leave","This may end the active game. Continue?"):self.send(t)
    def ask_id(self,t,key):
        p=simpledialog.askinteger(t,key+" (runtime ID)",minvalue=0,parent=self.root)
        if p is not None:self.send(t,**{key:p})
    def create(self):
        self.send("create_room",name=self.room_name.get(),mode=self.mode.get(),minutes=int(self.minutes.get()),rated=False,is_private=self.private.get())
    def join(self):
        sel=self.rooms.selection()
        if sel:
            rid=int(sel[0]);r=next((x for x in self.state.get("rooms",[]) if x.get("rid")==rid),{})
            self.send("request_join_room" if r.get("is_private") else "join_room",rid=rid)
    def assign(self):
        a=simpledialog.askinteger("Assign","First pid",minvalue=0,parent=self.root)
        if a is None:return
        b=simpledialog.askinteger("Assign","Second pid",minvalue=0,parent=self.root)
        if b is not None:self.send("assign_players",p1=a,p2=b)
    def change_mode(self):
        m=simpledialog.askstring("Mode","casual / manual / rotation / arena",parent=self.root)
        if m in ("casual","manual","rotation","arena") and (m!="arena" or messagebox.askyesno("Arena","Arena cannot be switched back. Continue?")):self.send("change_room_mode",mode=m)
    def settings(self):
        n=simpledialog.askinteger("Settings","Minutes: 1, 3, 5, 10",parent=self.root)
        if n in (1,3,5,10):self.send("change_game_settings",minutes=n,rated=False)
    def chat_send(self):
        m=self.chat_msg.get()
        if 0<len(m.encode("utf8"))<=1024 and self.send("room_chat",message=m):self.chat_msg.set("")
    def train(self):
        try:n=self.skill.get()
        except tk.TclError:return
        if 0<=n<=20:self.send("create_training_game",mode=self.training.get(),color=self.color.get(),minutes=int(self.train_minutes.get()),difficulty=n)
    def claim(self):
        u=simpledialog.askstring("Claim draw","Intended UCI move or blank",parent=self.root)
        if u is not None:
            kw={"revision":self.game().get("revision")}
            if u.strip():kw["uci"]=u.strip()
            self.game_send("claim_draw",**kw)
    def jobs(self):
        j=self.state.get("jobs") or []
        return list(j.values()) if isinstance(j,dict) else [x[1] for x in j if isinstance(x,list) and len(x)==2]
    def cancel(self,post):
        j=next((x for x in self.jobs() if (x.get("type")=="request_post_game_analysis")==post),None)
        if j:self.send("cancel_post_game_analysis" if post else "cancel_assistance",job_id=j["job_id"])
    def source(self):
        if self.replay_source.get()=="Live history":return self.state.get("history",[]),None
        try:gid=int(self.replay_source.get().split()[1])
        except (ValueError,IndexError):return [],None
        g=next((x for x in self.state.get("completed",[]) if x.get("gid")==gid),None)
        return (g.get("history",[]),g) if g else ([],None)
    def update_ply(self):
        h,_=self.source();self.slider.configure(to=len(h));self.ply.set(len(h))
    def analysis_open(self):
        h,g=self.source()
        if self.state.get("playing") or (not g and not self.state.get("synced")):return
        kw={"ply":max(0,min(len(h),int(self.ply.get())))}
        if g:kw["gid"]=g["gid"]
        self.local("local_analysis_open",**kw)
    def post(self):
        h,g=self.source()
        if g:self.send("request_post_game_analysis",gid=g["gid"],ply=max(0,min(len(h),int(self.ply.get()))))
    def rematch(self):
        _,g=self.source()
        if g:self.send("request_rematch",gid=g["gid"])
    def rematch_reply(self,yes):
        m=next((x for x in reversed(self.state.get("notices",[])) if x.get("type") in ("rematch_request","rematch_cancelled")),None)
        if m and m["type"]=="rematch_request":self.send("respond_rematch",gid=m["gid"],accept=yes)
    def fen(self):return self.state.get("analysis_fen") or self.game().get("fen") or START
    def flip(self):self.flipped=not self.flipped;self.draw()
    def geometry(self):
        w,h=self.board.winfo_width(),self.board.winfo_height();s=max(1,min(w,h))/8
        return s,(w-s*8)/2,(h-s*8)/2
    def square(self,x,y):
        s,ox,oy=self.geometry();c=int((x-ox)//s);r=int((y-oy)//s)
        if not 0<=r<8 or not 0<=c<8:return None
        if self.flipped:r,c=7-r,7-c
        return chr(97+c)+str(8-r)
    def press(self,e):
        sq=self.square(e.x,e.y)
        if not sq:return
        self.origin=self.selected if self.selected and self.selected!=sq else sq
        self.selected=self.origin;self.draw()
    def release(self,e):
        sq=self.square(e.x,e.y);origin=getattr(self,"origin",None)
        if sq and origin and sq!=origin:
            u=origin+sq;p=squares(self.fen()).get(origin,"")
            if p.lower()=="p" and sq[1] in "18":
                n=simpledialog.askstring("Promotion","q / r / b / n",initialvalue="q",parent=self.root)
                if n not in ("q","r","b","n"):return
                u+=n
            self.move(u);self.selected=None;self.draw()
    def move(self,u):
        if self.state.get("analysis_fen"):self.local("local_analysis_move",uci=u.strip())
        elif self.state.get("playing") and not self.state.get("busy"):self.local("local_move",uci=u.strip())
    def draw(self):
        self.board.delete("all");s,ox,oy=self.geometry();cells=squares(self.fen())
        premove=self.state.get("premove","")
        targets={u[2:4] for u in self.state.get("legal_moves",[]) if self.selected and u[:2]==self.selected}
        for r in range(8):
            for c in range(8):
                rr,cc=(7-r,7-c) if self.flipped else (r,c)
                sq=chr(97+cc)+str(8-rr);x,y=ox+c*s,oy+r*s
                color="#e9dec8" if (rr+cc)%2==0 else "#7a8c79"
                if sq==self.selected:color="#ddbd50"
                elif premove and sq in (premove[:2],premove[2:4]):color="#a9b1e8"
                self.board.create_rectangle(x,y,x+s,y+s,fill=color,outline="")
                if sq in targets:self.board.create_oval(x+s*.42,y+s*.42,x+s*.58,y+s*.58,fill="#455d4a",outline="")
                p=cells.get(sq)
                if p:self.board.create_text(x+s*.5,y+s*.48,text=PIECES.get(p,p),font=("DejaVu Sans",max(10,int(s*.72))),fill="#171a1c")
                if c==0:self.board.create_text(x+3,y+3,text=sq[1],anchor="nw",font=("TkDefaultFont",8))
                if r==7:self.board.create_text(x+s-3,y+s-3,text=sq[0],anchor="se",font=("TkDefaultFont",8))
    def fill(self,widget,text):
        widget.configure(state="normal");widget.delete("1.0","end");widget.insert("end",text);widget.configure(state="disabled")
    def refresh_rooms(self):
        if not hasattr(self,"rooms"):return
        old=self.rooms.selection();self.rooms.delete(*self.rooms.get_children())
        term=self.filter.get().casefold()
        for r in self.state.get("rooms",[]):
            if term in str(r.get("name","")).casefold():
                self.rooms.insert("","end",iid=str(r["rid"]),values=(r["rid"],r.get("name"),r.get("mode"),r.get("is_private"),r.get("member_count")))
        if old and self.rooms.exists(old[0]):self.rooms.selection_set(old[0])
    def refresh(self):
        s=self.state;r=self.room();g=self.game();pid=s.get("pid");auth=pid is not None;connected=s.get("connected",False)
        lobby=auth and not r and not g and not s.get("queued");owner=auth and bool(r) and r.get("owner")==pid
        playing=s.get("playing",False);analysis=bool(s.get("analysis_fen"));busy=s.get("busy",False)
        gates={"login":connected and not auth,"auth":auth,"lobby":lobby,"room":bool(r),"owner":owner,"owner_idle":owner and not g and r.get("mode")!="arena","queued":s.get("queued"),"playing":playing,"board":playing or analysis,"draw":playing and g.get("draw_offer") is not None and g.get("draw_offer")!=pid,"assisted":s.get("assisted"),"assist":s.get("assisted") and s.get("my_turn"),"analysis":analysis,"analysis_ready":not playing and (bool(s.get("completed")) or s.get("synced")),"finished":bool(s.get("completed")) and not playing}
        for b,k in self.buttons:b.configure(state="normal" if gates.get(k) and (not busy or k=="analysis") else "disabled")
        self.status.set(s.get("status","Disconnected")+(" · pid "+str(pid) if auth else ""))
        self.title.set("Local analysis — not an official move" if analysis else ("Playing" if playing else "Spectating")+" · game "+str(g.get("gid")) if g else "No active game")
        self.room_info.set("Room "+str(r.get("rid"))+" · "+str(r.get("name"))+" · "+str(r.get("mode"))+"\nOwner "+str(r.get("owner"))+" | Queue "+str(r.get("waiting_queue",[]))+"\nArena "+str(r.get("arena") or "—") if r else "No room")
        self.members.delete(*self.members.get_children())
        seats={x["pid"]:x.get("ready") for x in r.get("players",[])}
        for m in r.get("members",[]):self.members.insert("","end",values=(m["pid"],m.get("username"),m.get("online"),m["pid"] in seats,seats.get(m["pid"],"")))
        self.pending.set("Requests: "+", ".join(str(x.get("pid"))+" "+str(x.get("username","")) for x in s.get("requests",[])))
        self.refresh_rooms()
        notices=s.get("notices",[])
        self.fill(self.chat,"\n".join(str(x.get("username",""))+": "+str(x.get("message","")) for x in notices if x.get("type")=="chat_message" and x.get("rid")==r.get("rid")))
        self.fill(self.events,"\n".join(json.dumps(x,ensure_ascii=False) for x in notices[-60:]))
        self.fill(self.job_text,"Pending:\n"+json.dumps(self.jobs(),ensure_ascii=False,indent=2)+"\nResults:\n"+json.dumps(s.get("results",[]),ensure_ascii=False,indent=2))
        values=["Live history"]+["Game "+str(x["gid"])+" · "+str((x.get("result") or {}).get("outcome","")) for x in s.get("completed",[])]
        self.replay_combo.configure(values=values)
        if self.replay_source.get() not in values:self.replay_source.set(values[0])
        hist,_=self.source();self.slider.configure(to=len(hist))
        if self.ply.get()>len(hist):self.ply.set(len(hist))
        self.fill(self.history,"\n".join(str(i+1)+". "+str(x.get("uci"))+"   "+str(x.get("white_time",""))+"/"+str(x.get("black_time","")) for i,x in enumerate(hist)))
        self.draw()
    def tick(self):
        latest=None
        while True:
            try:gen,item=self.bridge.inbox.get_nowait()
            except queue.Empty:break
            if gen==self.bridge.generation:latest=item
        if latest is not None:
            old=self.game();self.state=latest;new=self.game()
            if old!=new:self.clock_at=time.monotonic()
            if old.get("gid")!=new.get("gid"):self.selected=None
            self.refresh()
        g=self.game()
        def clock(side):
            if not g:return "—"
            if (g.get("settings") or {}).get("minutes")==0:return "∞"
            ms=g.get(side+"_time",0)
            if g.get("white_turn")== (side=="white") and g.get("result") is None:ms-=int((time.monotonic()-self.clock_at)*1000)
            sec=max(0,ms)//1000;return f"{sec//60:02}:{sec%60:02}"
        self.clock.set("White "+clock("white")+"     Black "+clock("black"))
        self.root.after(40,self.tick)

if __name__=="__main__":
    root=tk.Tk();App(root);root.mainloop()
