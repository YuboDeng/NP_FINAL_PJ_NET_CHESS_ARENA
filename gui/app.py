#!/usr/bin/env python3
"""NetChess Arena desktop interface. The C++ client owns all network I/O."""
import json
import pathlib
import queue
import subprocess
import threading
import time
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog
from presentation import (START_FEN, MODE_NAMES, ERRORS, board_squares,
                          member_name, room_policy, as_values, game_result,
                          time_label, score_label, white_share)

ROOT = pathlib.Path(__file__).resolve().parents[1]
BG="#171f1a"; PANEL="#222e25"; RAISED="#2e3b30"; LINE="#3c4c3e"
FG="#eff2e9"; MUTED="#acbaaa"; ACCENT="#b6d29b"; INK="#20301c"
DANGER="#e5a39c"; GOLD="#e9ca74"
PIECES=dict(zip("KQRBNPkqrbnp","♚♛♜♝♞♟♚♛♜♝♞♟"))
TIMES=("1","3","5","10")

class Bridge:
    """Child process; reader and writer never block the Tk event loop."""
    def __init__(self):
        self.proc=None; self.generation=0
        self.inbox=queue.Queue(maxsize=32); self.outbox=None
    def publish(self,g,msg):
        item=(g,msg)
        try:self.inbox.put_nowait(item)
        except queue.Full:
            try:self.inbox.get_nowait()
            except queue.Empty:pass
            try:self.inbox.put_nowait(item)
            except queue.Full:pass
    def start(self,host,port):
        self.stop()
        p=subprocess.Popen([str(ROOT/"client/build/client_cli"),host,str(port)],
                           stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True,bufsize=1)
        self.proc=p; g=self.generation; q=queue.Queue(maxsize=32); self.outbox=q
        def read():
            try:
                for line in p.stdout:
                    msg=json.loads(line)
                    if isinstance(msg,dict):self.publish(g,msg)
            except (ValueError,OSError):pass
            finally:
                p.stdout.close()
                self.publish(g,{"connected":False,"status":"Connection closed"})
        def write():
            try:
                while True:
                    data=q.get()
                    if data is None:break
                    p.stdin.write(data+"\n");p.stdin.flush()
            except (OSError,ValueError):pass
            finally:
                try:p.stdin.close()
                except OSError:pass
        threading.Thread(target=read,daemon=True).start()
        threading.Thread(target=write,daemon=True).start()
    def send(self,msg):
        if not self.proc or self.proc.poll() is not None or not self.outbox:return False
        data=json.dumps(msg,ensure_ascii=True,separators=(",",":"))
        if len(data)>65536:return False
        try:self.outbox.put_nowait(data);return True
        except queue.Full:return False
    def stop(self):
        self.generation+=1
        p,self.proc=self.proc,None; q,self.outbox=self.outbox,None
        if q:
            # Discard commands for a connection that is intentionally closed.
            while True:
                try:q.get_nowait()
                except queue.Empty:break
            q.put_nowait(None)
        if p:
            def reap():
                if p.poll() is None:
                    try:p.terminate()
                    except ProcessLookupError:pass
                try:p.wait(timeout=2)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            threading.Thread(target=reap,daemon=True).start()

class Board(tk.Canvas):
    def __init__(self,parent,app):
        super().__init__(parent,bg=BG,highlightthickness=0,width=560,height=560)
        self.app=app;self.selected=None;self.origin=None
        self.bind("<Configure>",lambda _:self.paint())
        self.bind("<ButtonPress-1>",self.press)
        self.bind("<ButtonRelease-1>",self.release)
        self.bind("<Button-3>",lambda _:self.cancel())
    def layout(self):
        w,h=self.winfo_width(),self.winfo_height()
        s=max(1,min(w,h))/8
        return s,(w-s*8)/2,(h-s*8)/2
    def square(self,x,y):
        s,ox,oy=self.layout()
        col=int((x-ox)//s);row=int((y-oy)//s)
        if not 0<=col<8 or not 0<=row<8:return None
        if self.app.flipped:row,col=7-row,7-col
        return chr(97+col)+str(8-row)
    def center(self,sq):
        s,ox,oy=self.layout();c=ord(sq[0])-97;r=8-int(sq[1])
        if self.app.flipped:r,c=7-r,7-c
        return ox+(c+.5)*s,oy+(r+.5)*s
    def cancel(self):
        self.selected=None;self.origin=None
        if self.app.state.get("premove"):self.app.local("local_cancel_premove")
        self.paint()
    def press(self,event):
        if not self.app.board_enabled():return
        sq=self.square(event.x,event.y)
        if not sq:return
        if self.app.can_select(sq):
            self.origin=sq
        else:
            self.origin=self.selected
        self.selected=self.origin
        self.paint()
    def release(self,event):
        sq=self.square(event.x,event.y)
        if self.origin and sq and self.origin!=sq and self.app.board_enabled():
            move=self.origin+sq
            piece=board_squares(self.app.fen()).get(self.origin,"")
            if piece.lower()=="p" and sq[1] in "18":
                promo=self.app.choose_promotion(piece.isupper())
                if not promo:return
                move+=promo
            self.selected=None;self.origin=None
            self.app.move(move)
        self.paint()
    def paint(self):
        if not self.winfo_exists():return
        self.delete("all");s,ox,oy=self.layout();a=self.app
        cells=board_squares(a.fen());g=a.display_game()
        hist=a.history()
        last=(hist[-1].get("uci","") if hist and not a.analyzing() else "")
        premove=a.state.get("premove","") if a.live_board() else ""
        legal=a.state.get("legal_moves",[]) if a.board_enabled() else []
        targets={u[2:4] for u in legal if self.selected and u[:2]==self.selected}
        for r in range(8):
            for c in range(8):
                rr,cc=(7-r,7-c) if a.flipped else (r,c)
                sq=chr(97+cc)+str(8-rr);x=ox+c*s;y=oy+r*s
                light=(rr+cc)%2==0
                color="#e9e5d2" if light else "#779368"
                if last and sq in (last[:2],last[2:4]):color="#bbc66c" if light else "#99ac52"
                if premove and sq in (premove[:2],premove[2:4]):color="#9a9dc9"
                if sq==self.selected:color="#e5c566"
                self.create_rectangle(x,y,x+s,y+s,fill=color,outline="")
                p=cells.get(sq)
                if p:
                    font=("DejaVu Sans",max(12,int(s*.69)))
                    if p.isupper():
                        for dx,dy in ((-1,0),(1,0),(0,-1),(0,1)):
                            self.create_text(x+s/2+dx,y+s*.48+dy,text=PIECES[p],font=font,fill="#252a25")
                    self.create_text(x+s/2,y+s*.48,text=PIECES[p],font=font,
                                     fill="#fffdf3" if p.isupper() else "#242823")
                if sq in targets:
                    if p:self.create_rectangle(x+2,y+2,x+s-2,y+s-2,outline="#43613d",width=3)
                    else:self.create_oval(x+s*.41,y+s*.41,x+s*.59,y+s*.59,fill="#486246",outline="")
                if c==0:self.create_text(x+4,y+3,text=sq[1],anchor="nw",font=("TkDefaultFont",9),fill="#374933")
                if r==7:self.create_text(x+s-4,y+s-3,text=sq[0],anchor="se",font=("TkDefaultFont",9),fill="#374933")
        hint=a.current_hint()
        if len(hint)>=4 and hint[:2] in self.all_squares() and hint[2:4] in self.all_squares():
            x1,y1=self.center(hint[:2]);x2,y2=self.center(hint[2:4])
            self.create_line(x1,y1,x2,y2,fill="#ebbd46",width=max(3,int(s*.10)),arrow="last",
                             arrowshape=(max(8,int(s*.25)),max(10,int(s*.30)),max(5,int(s*.13))))
    @staticmethod
    def all_squares():
        return {f+r for f in "abcdefgh" for r in "12345678"}

class App:
    def __init__(self,root):
        self.root=root;self.bridge=Bridge();self.state={}
        self.page=None;self.flipped=False;self.replay_gid=None;self.replay_ply=None
        self.clock_at=time.monotonic();self.wait_until=0;self.next_refresh=0
        self.auto_login=None;self.user_name="";self.applied={};self.last_ack=None
        self.pending_rematch=None;self.nav_signature=None
        self.last_game=None;self.last_room=None;self.last_finished=None
        self.board_widget=None;self.action_signature=None;self.widgets={};self.chat_var=tk.StringVar()
        self.host=tk.StringVar(value="127.0.0.1");self.port=tk.StringVar(value="8080")
        self.name=tk.StringVar(value="Guest");self.filter=tk.StringVar()
        self.status=tk.StringVar(value="Ready to connect")
        root.title("NetChess Arena")
        root.geometry("1220x800");root.minsize(980,680);root.configure(bg=BG)
        self.style()
        self.header=ttk.Frame(root,style="Panel.TFrame",padding=(22,14));self.header.pack(fill="x")
        ttk.Label(self.header,text="♞  NetChess Arena.",style="Brand.TLabel").pack(side="left")
        self.nav=ttk.Frame(self.header,style="Panel.TFrame");self.nav.pack(side="left",padx=30)
        self.identity=ttk.Label(self.header,text="Offline",style="Muted.TLabel");self.identity.pack(side="right",padx=12)
        self.disconnect_btn=ttk.Button(self.header,text="Disconnect",command=self.disconnect);self.disconnect_btn.pack(side="right")
        self.body=ttk.Frame(root,padding=(22,16));self.body.pack(fill="both",expand=True)
        ttk.Label(root,textvariable=self.status,style="Muted.TLabel",padding=(22,8)).pack(fill="x")
        root.protocol("WM_DELETE_WINDOW",self.close)
        self.show("login");self.tick()
    def style(self):
        st=ttk.Style(self.root);st.theme_use("clam")
        st.configure(".",background=BG,foreground=FG,font=("DejaVu Sans",10))
        st.configure("TFrame",background=BG);st.configure("Panel.TFrame",background=PANEL)
        st.configure("TLabel",background=BG,foreground=FG)
        for name,size,color,bg,weight in [
            ("Brand",19,ACCENT,PANEL,"bold"),("Hero",27,FG,BG,"bold"),
            ("Heading",15,FG,BG,"bold"),("PanelHeading",13,FG,PANEL,"bold"),
            ("Muted",10,MUTED,BG,"normal"),("PanelMuted",10,MUTED,PANEL,"normal"),
            ("Player",13,FG,PANEL,"bold"),("Clock",25,FG,PANEL,"bold"),
            ("ActiveClock",25,INK,ACCENT,"bold"),("Result",18,GOLD,BG,"bold")]:
            st.configure(name+".TLabel",font=("DejaVu Sans",size,weight),foreground=color,background=bg)
        st.configure("TButton",background=RAISED,foreground=FG,padding=(12,9),borderwidth=0)
        st.map("TButton",background=[("disabled",PANEL),("active",LINE)],foreground=[("disabled","#748174")])
        st.configure("Accent.TButton",background=ACCENT,foreground=INK,font=("DejaVu Sans",10,"bold"))
        st.map("Accent.TButton",background=[("disabled",PANEL),("active","#c9e0b7")],
               foreground=[("disabled","#748174"),("!disabled",INK)])
        st.configure("Treeview",background=PANEL,fieldbackground=PANEL,foreground=FG,rowheight=32,borderwidth=0)
        st.configure("Treeview.Heading",background=RAISED,foreground=MUTED,font=("DejaVu Sans",10,"bold"))
        st.map("Treeview",background=[("selected","#526b4b")],foreground=[("selected",FG)])
        st.configure("TEntry",fieldbackground=RAISED,foreground=FG,insertcolor=FG,padding=8)
        st.configure("TCombobox",fieldbackground=RAISED,foreground=FG,selectforeground=FG,selectbackground=RAISED,arrowcolor=FG)
        st.map("TCombobox",fieldbackground=[("readonly",RAISED)],foreground=[("readonly",FG)])
        st.configure("TCheckbutton",background=BG,foreground=FG)
        st.configure("TNotebook",background=BG,borderwidth=0)
        st.configure("TNotebook.Tab",background=RAISED,foreground=MUTED,padding=(10,7))
        st.map("TNotebook.Tab",background=[("selected",PANEL)],foreground=[("selected",FG)])
    def label(self,p,t="",style="TLabel",**kw):
        return ttk.Label(p,text=t,style=style,**kw)
    def button(self,p,t,fn,accent=False,side="left",**kw):
        b=ttk.Button(p,text=t,command=fn,style="Accent.TButton" if accent else "TButton",**kw)
        b.pack(side=side,padx=(0,5),pady=3);return b
    def row(self,p,**kw):
        f=ttk.Frame(p,**kw);f.pack(fill="x",pady=4);return f
    def tree(self,p,columns,headers,widths,height=7):
        f=ttk.Frame(p);f.pack(fill="both",expand=True,pady=5)
        t=ttk.Treeview(f,columns=columns,show="headings",height=height,selectmode="browse")
        for k,h,w in zip(columns,headers,widths):t.heading(k,text=h);t.column(k,width=w,minwidth=45)
        scroll=ttk.Scrollbar(f,orient="vertical",command=t.yview);t.configure(yscrollcommand=scroll.set)
        t.pack(side="left",fill="both",expand=True);scroll.pack(side="right",fill="y");return t
    def text(self,p,height=6):
        t=tk.Text(p,bg=PANEL,fg=FG,insertbackground=FG,highlightthickness=0,relief="flat",
                  padx=10,pady=8,wrap="word",height=height,state="disabled",font=("DejaVu Sans",10))
        t.pack(fill="both",expand=True);return t
    def fill(self,w,text):
        if getattr(w,"_content",None)==text:return
        old=w.yview();at_end=not old or old[1]>.95
        w.configure(state="normal");w.delete("1.0","end");w.insert("1.0",text);w.configure(state="disabled")
        if at_end:w.see("end")
        else:w.yview_moveto(old[0])
        w._content=text
    def rows(self,t,rows):
        rows=list(rows)
        if getattr(t,"_rows",None)==rows:return
        sel=t.selection();pos=t.yview()
        for i in t.get_children():t.delete(i)
        for key,values in rows:t.insert("","end",iid=str(key),values=values)
        if sel and t.exists(sel[0]):t.selection_set(sel[0]);t.focus(sel[0])
        if pos:t.yview_moveto(pos[0])
        t._rows=rows
    @staticmethod
    def pick(t):
        sel=t.selection()
        return int(sel[0]) if sel else None
    def game(self):return self.state.get("game") or {}
    def room(self):return self.state.get("room") or {}
    def pid(self):return self.state.get("pid")
    def authenticated(self):return self.pid() is not None
    def live_board(self):return self.replay_gid is None and bool(self.game())
    def display_game(self):
        if self.replay_gid is not None:
            return next((x for x in self.state.get("completed",[]) if x.get("gid")==self.replay_gid),{})
        return self.game()
    def history(self):
        return self.display_game().get("history",[]) if self.replay_gid is not None else self.state.get("history",[])
    def analyzing(self):return self.replay_ply is not None and bool(self.state.get("analysis_fen")) and not self.state.get("playing")
    def fen(self):return (self.state.get("analysis_fen") if self.analyzing() else None) or self.display_game().get("fen") or START_FEN
    def name_for(self,pid,fallback="Opponent"):
        return member_name(self.room(),pid,self.pid(),self.user_name,fallback)
    def busy(self):return self.state.get("busy",False) or time.monotonic()<self.wait_until
    def is_lobby(self):return self.authenticated() and not self.room() and not self.game() and not self.state.get("queued")
    def send(self,t,**kw):
        if not self.state.get("connected") or self.busy():
            self.status.set("Please wait for the current action.");return False
        if self.bridge.send({"type":t,**kw}):
            self.wait_until=time.monotonic()+.18;return True
        self.status.set("Unable to send request.");return False
    def local(self,t,**kw):
        if self.bridge.send({"type":t,**kw}):return True
        self.status.set("Client is not connected.");return False
    def game_send(self,t,**kw):
        if self.live_board() and self.game().get("gid") is not None:
            return self.send(t,gid=self.game()["gid"],**kw)
        return False
    def connect(self):
        host=self.host.get().strip();name=self.name.get().strip()
        try:
            port=int(self.port.get())
            if not host or not name or not 1<=port<=65535:raise ValueError()
            self.bridge.start(host,port);self.state={};self.auto_login=name
            self.user_name=name;self.wait_until=0;self.last_ack=None;self.applied.clear();self.pending_rematch=None
            self.replay_gid=self.replay_ply=None
            self.last_game=self.last_room=self.last_finished=None
            self.status.set("Connecting…")
        except (OSError,ValueError):
            self.status.set("Check address, port and guest name; build the C++ client first.")
    def disconnect(self):
        if self.state.get("playing") and not messagebox.askyesno("Disconnect","Your active game may be lost. Disconnect?",parent=self.root):return
        self.bridge.stop();self.state={};self.auto_login=None;self.applied.clear();self.pending_rematch=None
        self.replay_gid=self.replay_ply=None;self.last_game=self.last_room=self.last_finished=None
        self.show("login");self.status.set("Disconnected")
    def close(self):self.bridge.stop();self.root.destroy()
    def nav_update(self):
        auth=self.authenticated()
        signature=(auth,self.page,bool(self.room()),bool(self.game()) or self.replay_gid is not None,self.is_lobby())
        if self.nav_signature!=signature:
            self.nav_signature=signature
            for w in self.nav.winfo_children():w.destroy()
            if auth:
                for title,page,ok in [("Lobby","lobby",True),("Room","room",bool(self.room())),
                                      ("Game","game",bool(self.game()) or self.replay_gid is not None),
                                      ("History","history",True)]:
                    if ok:self.button(self.nav,title,lambda p=page:self.navigate(p),accent=self.page==page)
                if self.is_lobby():self.button(self.nav,"Sign out",lambda:self.send("logout"))
        self.identity.configure(text=self.user_name+"  ·  Guest" if auth else "Connected" if self.state.get("connected") else "Offline")
        self.disconnect_btn.configure(state="normal" if self.bridge.proc and self.bridge.proc.poll() is None else "disabled")
    def navigate(self,page):
        if page=="room" and not self.room():page="lobby"
        if page=="game" and self.game() and self.replay_gid is not None:self.return_live();return
        if page!="game" and self.state.get("analysis_fen"):
            self.local("local_analysis_close");self.replay_ply=None
        self.show(page)
    def show(self,page):
        self.page=page;self.widgets={};self.board_widget=None;self.action_signature=None
        for w in self.body.winfo_children():w.destroy()
        getattr(self,"build_"+page)()
        self.nav_update();self.update_page()
    def build_login(self):
        area=ttk.Frame(self.body);area.place(relx=.5,rely=.45,anchor="center",width=460)
        self.label(area,"♞",style="Hero.TLabel").pack(anchor="center")
        self.label(area,"Play. Observe. Connect.",style="Hero.TLabel").pack(pady=(4,12))
        self.label(area,"A multiplayer chess arena",style="Muted.TLabel").pack(pady=(0,24))
        for title,var in [("Your display name",self.name),("Server IPv4 / localhost",self.host),("Port",self.port)]:
            self.label(area,title,style="Muted.TLabel").pack(anchor="w",pady=(8,3))
            ttk.Entry(area,textvariable=var).pack(fill="x")
        ttk.Button(area,text="Enter arena as guest",command=self.connect,style="Accent.TButton").pack(fill="x",pady=18)
        self.label(area,"Guest access · Private LAN or local server",style="Muted.TLabel").pack()
    def build_lobby(self):
        self.label(self.body,"Welcome to the arena",style="Hero.TLabel").pack(anchor="w")
        self.label(self.body,"Choose a time control, find a room, or practise against Stockfish.",style="Muted.TLabel").pack(anchor="w",pady=(3,14))
        cards=ttk.Frame(self.body);cards.pack(fill="x")
        for i,(title,desc,action,fn) in enumerate([
            ("Play online","Random opponent · Unrated","Find a match",self.match_dialog),
            ("Play computer","Challenge or assisted practice","Set up training",self.train_dialog),
            ("Create a room","Invite friends · Four room modes","Create room",self.create_dialog)]):
            cards.columnconfigure(i,weight=1,uniform="cards")
            f=ttk.Frame(cards,style="Panel.TFrame",padding=15);f.grid(row=0,column=i,sticky="nsew",padx=(0,8))
            self.label(f,title,style="PanelHeading.TLabel").pack(anchor="w")
            self.label(f,desc,style="PanelMuted.TLabel",wraplength=260).pack(anchor="w",pady=(5,12))
            self.widgets["lobby_action_"+str(i)]=self.button(f,action,fn,True)
        self.widgets["queue"]=self.label(self.body,"",style="Heading.TLabel");self.widgets["queue"].pack(anchor="w",pady=7)
        bar=self.row(self.body);self.label(bar,"Rooms",style="Heading.TLabel").pack(side="left",padx=(0,12))
        ttk.Entry(bar,textvariable=self.filter,width=24).pack(side="left",padx=5)
        self.button(bar,"Refresh",lambda:self.send("list_rooms"))
        self.widgets["join"]=self.button(bar,"Join / watch",self.join_room,True)
        self.widgets["cancel_application"]=self.button(bar,"Cancel application",self.cancel_application)
        self.widgets["cancel_search"]=self.button(bar,"Cancel search",lambda:self.send("leave_matchmaking"))
        self.widgets["rooms"]=self.tree(self.body,("name","mode","access","seats","members"),
                                           ("Room","Mode","Access","Seats","Members"),(260,120,100,80,80),height=9)
        self.widgets["rooms"].bind("<Double-1>",lambda _:self.join_room())
        self.widgets["filter_trace"]=None
        self.filter.trace_add("write",self.filter_changed) if not getattr(self,"filter_bound",False) else None
        self.filter_bound=True
        foot=self.row(self.body)
        self.label(foot,"Join an occupied room to observe its live game. Private rooms require approval.",style="Muted.TLabel").pack(side="left")
        self.widgets["watch"]=self.button(foot,"Advanced: watch by ID",self.watch_by_id,side="right")
        self.next_refresh=0
    def filter_changed(self,*_):
        if self.page=="lobby":self.update_lobby()
    def update_lobby(self):
        if "rooms" not in self.widgets:return
        for i in range(3):
            self.widgets["lobby_action_"+str(i)].configure(state="normal" if self.is_lobby() else "disabled")
        for key,on in (("join",self.is_lobby()),("watch",self.is_lobby()),("cancel_application",bool(self.applied) and self.is_lobby()),("cancel_search",bool(self.state.get("queued")))):
            self.widgets[key].configure(state="normal" if on else "disabled")
        self.widgets["queue"].configure(text="Searching for an opponent…" if self.state.get("queued") else
            "You are in a room or game. Return using the navigation above." if not self.is_lobby() else "")
        term=self.filter.get().casefold()
        self.rows(self.widgets["rooms"],((r["rid"],(r.get("name",""),MODE_NAMES.get(r.get("mode"),r.get("mode")),
                   "Await approval" if r["rid"] in self.applied else "Private" if r.get("is_private") else "Public",
                   str(r.get("player_count",0))+"/2",r.get("member_count",0)))
                  for r in self.state.get("rooms",[]) if term in r.get("name","").casefold()))
    def form(self,title,fields,action,submit):
        d=tk.Toplevel(self.root);d.title(title);d.configure(bg=BG);d.transient(self.root);d.grab_set();d.resizable(False,False)
        f=ttk.Frame(d,padding=20);f.pack(fill="both",expand=True)
        self.label(f,title,style="Heading.TLabel").pack(anchor="w",pady=(0,12))
        variables={}
        for key,label,initial,choices in fields:
            self.label(f,label,style="Muted.TLabel").pack(anchor="w",pady=(8,3))
            v=tk.StringVar(value=initial);variables[key]=v
            w=ttk.Combobox(f,textvariable=v,values=choices,state="readonly",width=32) if choices else ttk.Entry(f,textvariable=v,width=34)
            w.pack(fill="x")
        def go():
            try:ok=submit({k:v.get() for k,v in variables.items()})
            except ValueError:ok=False
            if ok:d.destroy()
            else:self.status.set("Check the selected values or wait for the current action.")
        r=self.row(f);self.button(r,action,go,True);self.button(r,"Cancel",d.destroy)
    def match_dialog(self):
        if self.is_lobby():self.form("Quick match",[("minutes","Minutes per side","3",TIMES)],"Find opponent",
            lambda v:self.send("join_matchmaking",mode="random",minutes=int(v["minutes"])))
    def train_dialog(self):
        if self.is_lobby():self.form("Play Stockfish",[
            ("mode","Training mode","assisted",("assisted","challenge")),
            ("color","Play as","random",("random","white","black")),
            ("minutes","Minutes (0 = unlimited)","0",("0",)+TIMES),
            ("difficulty","Engine skill (0–20)","5",tuple(str(i) for i in range(21)))],
            "Start game",lambda v:self.send("create_training_game",mode=v["mode"],color=v["color"],
                                             minutes=int(v["minutes"]),difficulty=int(v["difficulty"])))
    def create_dialog(self):
        if self.is_lobby():self.form("Create a room",[
            ("name","Room name",self.user_name+"'s room",None),
            ("mode","Room mode","casual",tuple(MODE_NAMES)),
            ("minutes","Minutes per side","3",TIMES),("privacy","Access","Public",("Public","Private"))],
            "Create room",lambda v:bool(v["name"].strip()) and self.send("create_room",name=v["name"].strip(),mode=v["mode"],
                         minutes=int(v["minutes"]),rated=False,is_private=v["privacy"]=="Private"))
    def join_room(self):
        if not self.is_lobby():return
        rid=self.pick(self.widgets["rooms"])
        if rid is None:return
        if rid in self.applied:self.status.set("Waiting for the host's approval.");return
        r=next((x for x in self.state.get("rooms",[]) if x.get("rid")==rid),None)
        if r:self.send("request_join_room" if r.get("is_private") else "join_room",rid=rid)
    def cancel_application(self):
        if self.page!="lobby":return
        rid=self.pick(self.widgets["rooms"])
        if rid not in self.applied and len(self.applied)==1:rid=next(iter(self.applied))
        if rid in self.applied:self.send("cancel_join_request",rid=rid)
    def watch_by_id(self):
        if not self.is_lobby():return
        n=simpledialog.askinteger("Watch a player","Player ID (advanced)",minvalue=0,parent=self.root)
        if n is not None:self.send("spectate_player",pid=n)
    def build_room(self):
        self.widgets["room_title"]=self.label(self.body,"",style="Hero.TLabel");self.widgets["room_title"].pack(anchor="w")
        self.widgets["room_info"]=self.label(self.body,"",style="Muted.TLabel");self.widgets["room_info"].pack(anchor="w",pady=(4,8))
        self.widgets["room_actions"]=self.row(self.body)
        layout=ttk.Panedwindow(self.body,orient="horizontal");layout.pack(fill="both",expand=True)
        left=ttk.Frame(layout,padding=6);right=ttk.Frame(layout,padding=6);layout.add(left,weight=2);layout.add(right,weight=1)
        self.label(left,"Members",style="Heading.TLabel").pack(anchor="w")
        self.widgets["members"]=self.tree(left,("name","role","status"),("Player","Role","Status"),(190,120,100))
        self.widgets["host_actions"]=self.row(left)
        request_panel=ttk.Frame(left);self.widgets["request_panel"]=request_panel
        self.label(request_panel,"Join requests",style="Heading.TLabel").pack(anchor="w")
        self.widgets["requests"]=self.tree(request_panel,("name","online"),("Applicant","Status"),(190,100),height=3)
        self.widgets["request_actions"]=self.row(request_panel)
        self.make_chat(right)
    def make_chat(self,parent):
        self.label(parent,"Room chat",style="Heading.TLabel").pack(anchor="w",pady=(0,6))
        self.widgets["chat"]=self.text(parent,height=7)
        r=self.row(parent);e=ttk.Entry(r,textvariable=self.chat_var);e.pack(side="left",fill="x",expand=True)
        e.bind("<Return>",lambda _:self.chat_send());self.button(r,"Send",self.chat_send)
    def chat_send(self):
        msg=self.chat_var.get().strip()
        if self.room() and 0<len(msg.encode("utf8"))<=1024 and self.send("room_chat",message=msg):self.chat_var.set("")
    def update_chat(self):
        if "chat" not in self.widgets:return
        rid=self.room().get("rid")
        messages=[f'{x.get("username","Player")}:  {x.get("message","")}' for x in self.state.get("notices",[])
                  if x.get("type")=="chat_message" and rid is not None and x.get("rid")==rid]
        self.fill(self.widgets["chat"],"\n\n".join(messages) if messages else "No messages yet.")
    def update_room(self):
        r=self.room()
        if not r:return
        p=room_policy(r,self.pid());seats={x["pid"]:x.get("ready") for x in r.get("players",[])}
        self.widgets["room_title"].configure(text=r.get("name") or "Room")
        settings=r.get("settings") or {};queue_ids=r.get("waiting_queue",[]);arena=r.get("arena") or {}
        detail=f'{MODE_NAMES.get(r.get("mode"),r.get("mode"))} · {settings.get("minutes","?")} min · '+("Private" if r.get("is_private") else "Public")
        if queue_ids:detail+=" · Queue: "+", ".join(self.name_for(x,"Player") for x in queue_ids)
        if arena:detail+=f' · Arena streak {arena.get("win_streak",0)}'
        self.widgets["room_info"].configure(text=detail)
        self.rows(self.widgets["members"],((m["pid"],(m.get("username",""),
                   ("Host · " if m["pid"]==r.get("owner") else "")+("Seated" if m["pid"] in seats else "Waiting" if m["pid"] in queue_ids else "Spectator"),
                   "Offline" if not m.get("online") else "Ready" if seats.get(m["pid"]) else "Online")) for m in r.get("members",[])))
        panel=self.widgets["request_panel"]
        if p["owner"] and not panel.winfo_manager():panel.pack(fill="x")
        elif not p["owner"] and panel.winfo_manager():panel.pack_forget()
        self.rows(self.widgets["requests"],((m["pid"],(m.get("username",""),"Offline" if m.get("online") is False else "Pending")) for m in self.state.get("requests",[]) if p["owner"]))
        signature=(tuple(p.items()),bool(self.game()),len(r.get("members",[])))
        if signature!=self.action_signature:
            self.action_signature=signature
            for key in ("room_actions","host_actions","request_actions"):
                for w in self.widgets[key].winfo_children():w.destroy()
            f=self.widgets["room_actions"]
            if p["active"]:self.button(f,"Open live game",lambda:self.navigate("game"),True)
            if p["take_seat"]:self.button(f,"Take a seat",lambda:self.send("take_seat"),True)
            if p["leave_seat"]:self.button(f,"Leave seat",lambda:self.leave("leave_seat"))
            if p["join_queue"]:self.button(f,"Join playing queue",lambda:self.send("join_queue"),True)
            if p["leave_queue"]:self.button(f,"Leave queue",lambda:self.send("leave_queue"))
            if p["set_ready"]:self.button(f,"Not ready" if p["ready"] else "Ready to play",lambda:self.send("set_ready",ready=not p["ready"]),True)
            self.button(f,"Leave room",lambda:self.leave("leave_room"),side="right")
            if p["owner"]:
                f=self.widgets["host_actions"]
                if p["assign_players"]:self.button(f,"Assign players",self.assign_dialog)
                if p["settings"]:self.button(f,"Change mode",self.settings_dialog);self.button(f,"Time control",self.time_dialog)
                self.button(f,"Transfer host",self.transfer)
                f=self.widgets["request_actions"]
                self.button(f,"Refresh",lambda:self.send("get_pending_requests"))
                self.button(f,"Approve",lambda:self.approve(True),True)
                self.button(f,"Decline",lambda:self.approve(False))
        self.update_chat()
    def leave(self,kind):
        if self.state.get("playing") and not messagebox.askyesno("Leave game","This counts as resigning the active game. Continue?",parent=self.root):return
        self.send(kind)
    def assign_dialog(self):
        members=[m for m in self.room().get("members",[]) if m.get("online")]
        names={}
        for m in members:
            name=m.get("username") or "Player"
            label=name if sum(x.get("username")==name for x in members)==1 else f'{name} (#{m["pid"]})'
            names[label]=m["pid"]
        choices=tuple(names)
        if len(choices)>=2:self.form("Choose two players",[
            ("a","First player",choices[0],choices),("b","Second player",choices[1],choices)],
            "Assign",lambda v:v["a"]!=v["b"] and self.send("assign_players",p1=names[v["a"]],p2=names[v["b"]]))
    def settings_dialog(self):
        # Separate mode and time operations because the protocol has separate ACKs.
        self.form("Room mode",[("mode","Mode",self.room().get("mode","casual"),tuple(MODE_NAMES))],
                  "Change mode",self.set_mode)
        # Time settings are available through a dedicated action on the same room page.
    def set_mode(self,v):
        mode=v["mode"]
        if mode==self.room().get("mode"):return True
        if mode=="arena" and not messagebox.askyesno("Arena mode","Arena cannot be switched back. Continue?",parent=self.root):return False
        return self.send("change_room_mode",mode=mode)
    def time_dialog(self):
        self.form("Time control",[("minutes","Minutes per side",str((self.room().get("settings") or {}).get("minutes",3)),TIMES)],
                  "Save time",lambda v:self.send("change_game_settings",minutes=int(v["minutes"]),rated=False))
    def transfer(self):
        pid=self.pick(self.widgets["members"])
        if pid is not None and pid!=self.pid() and messagebox.askyesno("Transfer host","Give hosting controls to the selected player?",parent=self.root):
            self.send("transfer_owner",pid=pid)
    def approve(self,yes):
        pid=self.pick(self.widgets["requests"])
        if pid is not None:self.send("approve_join_request" if yes else "reject_join_request",pid=pid)
    def build_game(self):
        title=self.row(self.body);self.widgets["game_title"]=self.label(title,"",style="Heading.TLabel");self.widgets["game_title"].pack(side="left")
        self.widgets["game_caption"]=self.label(title,"",style="Muted.TLabel");self.widgets["game_caption"].pack(side="right")
        layout=ttk.Panedwindow(self.body,orient="horizontal");layout.pack(fill="both",expand=True)
        left=ttk.Frame(layout,padding=(0,0,10,0));right=ttk.Frame(layout,padding=(8,0,0,0))
        layout.add(left,weight=3);layout.add(right,weight=2)
        self.board_widget=Board(left,self);self.board_widget.pack(fill="both",expand=True)
        f=self.row(left);self.button(f,"Flip board",self.flip)
        self.widgets["premove_label"]=self.label(f,"",style="Muted.TLabel");self.widgets["premove_label"].pack(side="right")
        self.widgets["top_name"],self.widgets["top_clock"]=self.player_card(right)
        self.widgets["result"]=self.label(right,"",style="Result.TLabel",wraplength=420);self.widgets["result"].pack(fill="x",pady=5)
        self.label(right,"Move history",style="Heading.TLabel").pack(anchor="w")
        self.widgets["moves"]=self.tree(right,("number","white","black"),("#","White","Black"),(45,125,125),height=5)
        self.widgets["moves"].bind("<Double-1>",lambda _:self.review_selected())
        self.widgets["replay_actions"]=self.row(right)
        for label,offset in [("|‹",0),("‹",-1),("›",1),("›|",None)]:
            self.button(self.widgets["replay_actions"],label,lambda v=offset:self.step_replay(v))
        self.widgets["ply"]=self.label(self.widgets["replay_actions"],"",style="Muted.TLabel");self.widgets["ply"].pack(side="left",padx=5)
        self.button(self.widgets["replay_actions"],"Live / final",self.return_live,side="right")
        self.widgets["bottom_name"],self.widgets["bottom_clock"]=self.player_card(right)
        self.widgets["game_actions"]=self.row(right)
        self.widgets["eval"]=self.label(right,"",style="Muted.TLabel",wraplength=410);self.widgets["eval"].pack(fill="x")
        self.widgets["eval_bar"]=tk.Canvas(right,height=9,bg=PANEL,highlightthickness=0);self.widgets["eval_bar"].pack(fill="x",pady=(2,7))
        self.widgets["eval_bar"].bind("<Configure>",lambda _:self.update_evaluation())
        self.widgets["extra_actions"]=self.row(right)
        if self.room():self.make_chat(right)
        else:
            self.widgets["engine_note"]=self.label(right,"",style="Muted.TLabel",wraplength=410);self.widgets["engine_note"].pack(fill="x")
    def player_card(self,parent):
        f=ttk.Frame(parent,style="Panel.TFrame",padding=10);f.pack(fill="x",pady=4)
        name=self.label(f,"",style="Player.TLabel");name.pack(side="left")
        clock=self.label(f,"—",style="Clock.TLabel");clock.pack(side="right")
        return name,clock
    def update_game(self):
        g=self.display_game();hist=self.history();s=self.state
        analysis=self.analyzing();live=self.live_board();playing=live and s.get("playing") and g.get("result") is None
        self.widgets["game_title"].configure(text="Local analysis" if analysis else "Game review" if self.replay_gid is not None else
            "Your game" if playing else "Live spectating" if live else "Game")
        room=self.room();players={g.get("white"),g.get("black")}
        spectators=sum(1 for m in room.get("members",[]) if m.get("online") and m.get("pid") not in players)
        caption=(room.get("name","")+"  ·  "+str(spectators)+" watching") if room and g.get("rid")==room.get("rid") else ("Stockfish training" if g.get("training") else "Online match")
        self.widgets["game_caption"].configure(text=caption)
        self.widgets["result"].configure(text=game_result(g,self.pid()) or ("Your turn" if playing and s.get("my_turn") else "Opponent's turn" if playing else "Live game" if live else ""))
        top_white=self.flipped
        for side,white in (("top",top_white),("bottom",not top_white)):
            pid=g.get("white" if white else "black")
            name=self.name_for(pid,"White" if white else "Black") if g else "—"
            self.widgets[side+"_name"].configure(text=("♔ " if white else "♚ ")+name+(" (you)" if pid is not None and pid==self.pid() else ""))
        self.rows(self.widgets["moves"],((i+1,(i//2+1,hist[i].get("uci",""),hist[i+1].get("uci","") if i+1<len(hist) else "")) for i in range(0,len(hist),2)))
        self.widgets["ply"].configure(text=f'Ply {self.replay_ply if self.replay_ply is not None else len(hist)} / {len(hist)}')
        self.widgets["premove_label"].configure(text="Premove: "+s["premove"] if live and s.get("premove") else "Drag or click to move" if playing or analysis else "Read-only board")
        pending=as_values(s.get("jobs"))
        assist=[j for j in pending if j.get("type")!="request_post_game_analysis"]
        post=[j for j in pending if j.get("type")=="request_post_game_analysis"]
        draw=playing and g.get("draw_offer") is not None and g.get("draw_offer")!=self.pid()
        can_review=(not s.get("playing")) and (self.replay_gid is not None or s.get("synced"))
        signature=(playing,bool(draw),bool(s.get("assisted") and playing),bool(s.get("my_turn")),bool(assist),bool(post),analysis,can_review,self.replay_gid,self.is_lobby(),g.get("gid"))
        if signature!=self.action_signature:
            self.action_signature=signature
            for key in ("game_actions","extra_actions"):
                for w in self.widgets[key].winfo_children():w.destroy()
            f=self.widgets["game_actions"];extra=self.widgets["extra_actions"]
            if playing:
                self.button(f,"Resign",self.resign)
                if draw:
                    self.button(f,"Accept draw",lambda:self.game_send("respond_draw",accept=True),True)
                    self.button(f,"Decline",lambda:self.game_send("respond_draw",accept=False))
                else:self.button(f,"Offer draw",lambda:self.game_send("offer_draw"))
                self.button(f,"Claim draw",self.claim)
                self.button(f,"Cancel premove",lambda:self.local("local_cancel_premove"))
                if s.get("assisted"):
                    self.button(extra,"Undo",lambda:self.game_send("undo_move",revision=self.game().get("revision")))
                    if s.get("my_turn") and not assist:
                        self.button(extra,"Hint",lambda:self.game_send("request_hint",revision=self.game().get("revision")),True)
                        self.button(extra,"Evaluate",lambda:self.game_send("request_evaluation",revision=self.game().get("revision")))
                    if assist:self.button(extra,"Cancel engine",lambda:self.send("cancel_assistance",job_id=assist[0]["job_id"]))
            else:
                if can_review and not analysis:self.button(f,"Review position",lambda:self.open_ply(len(self.history())),True)
                if analysis:
                    self.button(f,"Undo variation",lambda:self.local("local_analysis_undo"))
                    self.button(f,"Redo variation",lambda:self.local("local_analysis_redo"))
                if self.replay_gid is not None:
                    participant=self.pid() is not None and self.pid() in (g.get("white"),g.get("black"))
                    if participant and (g.get("result") or {}).get("outcome")!="aborted":
                        if not post:self.button(extra,"Analyze recorded ply",self.post_analysis,True)
                        else:self.button(extra,"Cancel analysis",lambda:self.send("cancel_post_game_analysis",job_id=post[0]["job_id"]))
                    if participant and self.is_lobby() and g.get("rid") is None and not g.get("training"):
                        self.button(extra,"Rematch",lambda:self.send("request_rematch",gid=g["gid"]))
                    self.button(extra,"Back",lambda:self.navigate("room" if self.room() else "lobby"))
                elif self.room():self.button(extra,"Leave room",lambda:self.leave("leave_room"))
        self.update_evaluation();self.update_chat()
        if self.board_widget:self.board_widget.paint()
        self.update_clocks()
    def update_clocks(self):
        if self.page!="game" or "top_clock" not in self.widgets:return
        g=self.display_game();live=self.live_board() and not self.analyzing()
        elapsed=time.monotonic()-self.clock_at if live else 0
        display=g
        if self.analyzing():
            display=dict(g);hist=self.history();n=self.replay_ply
            if n and n<=len(hist):
                display.update({k:hist[n-1].get(k,0) for k in ("white_time","black_time")})
            elif n==0:
                ms=(g.get("settings") or {}).get("minutes",0)*60000
                display.update(white_time=ms,black_time=ms)
        for side,white in (("top",self.flipped),("bottom",not self.flipped)):
            active=live and g.get("result") is None and g.get("white_turn")==white
            self.widgets[side+"_clock"].configure(text=time_label(display,white,elapsed),style="ActiveClock.TLabel" if active else "Clock.TLabel")
    def evaluation_result(self):
        g=self.display_game()
        matches=[]
        for r in as_values(self.state.get("results")):
            if r.get("gid")!=g.get("gid") or not r.get("success"):continue
            if self.replay_gid is not None:
                if r.get("type")=="post_game_analysis_result" and r.get("ply")==self.replay_ply:matches.append(r)
            elif self.live_board() and not self.analyzing() and self.state.get("assisted") and self.state.get("my_turn") and r.get("revision")==g.get("revision"):
                matches.append(r)
        return max(matches,key=lambda r:r.get("job_id",0)) if matches else {}
    def current_hint(self):
        if self.live_board() and not self.analyzing() and self.state.get("assisted") and self.state.get("my_turn"):
            hints=[r for r in as_values(self.state.get("results")) if r.get("type")=="hint_result" and r.get("success") and
                   r.get("gid")==self.game().get("gid") and r.get("revision")==self.game().get("revision")]
            if hints:return max(hints,key=lambda r:r.get("job_id",0)).get("bestmove") or ""
        return ""
    def update_evaluation(self):
        if "eval_bar" not in self.widgets:return
        r=self.evaluation_result();info=r.get("info") or {};score=info.get("score");label=score_label(score)
        pending=as_values(self.state.get("jobs"))
        prefix="Recorded ply · " if self.replay_gid is not None else ""
        text=prefix+label if label else "Engine thinking…" if pending else ""
        if label and info.get("depth"):text+=f' · depth {info["depth"]}'
        if self.current_hint():text+=(" · " if text else "")+"Hint: "+self.current_hint()
        self.widgets["eval"].configure(text=text)
        c=self.widgets["eval_bar"];c.delete("all");share=white_share(score)
        if share is not None:
            w,h=c.winfo_width(),c.winfo_height();c.create_rectangle(0,0,w,h,fill="#252824",outline="")
            c.create_rectangle(0,0,w*share,h,fill="#f2eee2",outline="")
    def board_enabled(self):
        return self.page=="game" and (self.analyzing() or
               self.live_board() and self.state.get("playing") and self.game().get("result") is None)
    def can_select(self,sq):
        piece=board_squares(self.fen()).get(sq)
        if not piece:return False
        if self.analyzing() or self.state.get("my_turn"):
            return any(u[:2]==sq for u in self.state.get("legal_moves",[]))
        return piece.isupper()==(self.game().get("white")==self.pid())
    def choose_promotion(self,white):
        d=tk.Toplevel(self.root);d.title("Promote pawn");d.configure(bg=BG);d.transient(self.root);d.grab_set()
        selected=[]
        f=ttk.Frame(d,padding=14);f.pack()
        self.label(f,"Choose promotion",style="Heading.TLabel").pack(anchor="w")
        row=self.row(f)
        for p in "qrbn":
            def choose(v=p):selected.append(v);d.destroy()
            self.button(row,PIECES[p.upper()]+" "+{"q":"Queen","r":"Rook","b":"Bishop","n":"Knight"}[p],choose)
        self.root.wait_window(d)
        return selected[0] if selected else None
    def move(self,u):
        if not self.board_enabled():return
        if self.analyzing():self.local("local_analysis_move",uci=u)
        elif not self.busy() and self.local("local_move",uci=u):self.wait_until=time.monotonic()+.18
    def flip(self):
        self.flipped=not self.flipped
        if self.page=="game":self.update_game()
    def resign(self):
        if messagebox.askyesno("Resign","Resign this game?",parent=self.root):self.game_send("resign")
    def claim(self):
        u=simpledialog.askstring("Claim draw","Optional intended move (e.g. e2e4); blank for current position.",parent=self.root)
        if u is not None:
            kw={"revision":self.game().get("revision")}
            if u.strip():kw["uci"]=u.strip()
            self.game_send("claim_draw",**kw)
    def open_ply(self,n):
        if self.state.get("playing"):self.status.set("Replay is available to spectators or after the game.");return
        h=self.history()
        if self.replay_gid is None and not self.state.get("synced"):self.status.set("Waiting for move history.");return
        n=max(0,min(len(h),n));kw={"ply":n}
        if self.replay_gid is not None:kw["gid"]=self.replay_gid
        if self.local("local_analysis_open",**kw):self.replay_ply=n;self.update_game()
    def step_replay(self,offset):
        if offset==0:self.open_ply(0)
        elif offset is None:self.open_ply(len(self.history()))
        else:self.open_ply((self.replay_ply if self.replay_ply is not None else len(self.history()))+offset)
    def review_selected(self):
        i=self.pick(self.widgets["moves"])
        if i is not None:self.open_ply(min(len(self.history()),i+1))
    def return_live(self):
        self.local("local_analysis_close");self.replay_ply=None
        if self.game():
            self.replay_gid=None;self.flipped=self.game().get("black")==self.pid();self.show("game")
        elif self.page=="game":self.update_game()
    def post_analysis(self):
        if self.replay_gid is not None:
            n=self.replay_ply if self.replay_ply is not None else len(self.history())
            self.replay_ply=n;self.send("request_post_game_analysis",gid=self.replay_gid,ply=n)
    def build_history(self):
        self.label(self.body,"Game history",style="Hero.TLabel").pack(anchor="w")
        self.label(self.body,"Completed games in this connection. Select a game to review its moves.",style="Muted.TLabel").pack(anchor="w",pady=8)
        self.widgets["history"]=self.tree(self.body,("game","result","time","moves"),("Game","Result","Time control","Plies"),(160,310,110,80),height=10)
        self.widgets["history"].bind("<Double-1>",lambda _:self.review_game())
        self.button(self.body,"Review selected game",self.review_game,True)
    def update_history(self):
        self.rows(self.widgets["history"],((g["gid"],("Stockfish" if g.get("training") else "Online game",game_result(g,self.pid()),
                    str((g.get("settings") or {}).get("minutes",0))+" min",len(g.get("history",[])))) for g in reversed(self.state.get("completed",[]))))
    def review_game(self):
        if self.state.get("playing"):self.status.set("Finish your game before reviewing another.");return
        gid=self.pick(self.widgets["history"])
        if gid is not None:
            self.local("local_analysis_close");self.replay_gid=gid;self.replay_ply=None
            self.flipped=self.display_game().get("black")==self.pid();self.show("game")
    def update_page(self):
        fn=getattr(self,"update_"+str(self.page),None)
        if fn:fn()
    def handle_ack(self,ack):
        if not isinstance(ack,dict) or ack==self.last_ack:return
        self.last_ack=ack;t=ack.get("type")
        if ack.get("success"):
            if t in ("request_join_room","spectate_player") and (t=="request_join_room" or ack.get("pending")):
                self.applied[ack["rid"]]=True;self.status.set("Application sent. Waiting for host approval.")
            elif t=="cancel_join_request":self.applied.pop(ack.get("rid"),None);self.status.set("Application cancelled.")
            elif t=="request_rematch":self.status.set("Rematch invitation sent.")
            elif t=="join_matchmaking":self.status.set("Searching for an opponent…")
            elif t=="guest_login":self.status.set("Welcome, "+self.user_name+"!")
        else:
            err=ack.get("error","request_failed")
            self.status.set(ERRORS.get(err,err.replace("_"," ").capitalize()+"."))
    def handle_snapshot(self,new):
        old=self.state;self.state=new
        if self.game()!= (old.get("game") or {}):self.clock_at=time.monotonic()
        if self.auto_login and new.get("connected") and not new.get("busy"):
            name=self.auto_login
            if self.send("guest_login",username=name):self.auto_login=None
        if not new.get("connected"):
            if self.auto_login and self.bridge.proc and self.bridge.proc.poll() is None and new.get("status")!="Connection closed":return
            self.auto_login=None
            if self.page!="login":self.replay_gid=self.replay_ply=None;self.show("login")
            self.status.set(new.get("status","Disconnected"));self.nav_update();return
        self.handle_ack(new.get("ack"))
        if self.authenticated():
            notices=new.get("notices",[]);prior=old.get("notices",[])
            overlap=0
            for count in range(min(len(prior),len(notices)),0,-1):
                if prior[-count:]==notices[:count]:
                    overlap=count;break
            for n in notices[overlap:]:
                if n.get("type") in ("join_request_rejected","join_request_cancelled","join_request_approved"):
                    self.applied.pop(n.get("rid"),None)
            gid=self.game().get("gid");rid=self.room().get("rid")
            completed=new.get("completed",[]);finished=completed[-1].get("gid") if completed else None
            if gid is not None and gid!=self.last_game:
                self.replay_gid=self.replay_ply=None
                self.local("local_analysis_close")
                self.flipped=self.game().get("black")==self.pid();self.show("game")
            elif gid is None and finished is not None and finished!=self.last_finished:
                self.replay_gid=finished;self.replay_ply=None
                if new.get("analysis_fen"):self.local("local_analysis_close")
                self.flipped=self.display_game().get("black")==self.pid();self.show("game")
            elif rid is not None and rid!=self.last_room and gid is None:
                self.applied.pop(rid,None);self.chat_var.set("");self.show("room")
                if self.room().get("owner")==self.pid():self.next_refresh=0
            elif rid is None and self.last_room is not None and (self.page=="room" or self.page=="game" and self.replay_gid is None):self.show("lobby")
            elif self.page=="login":self.show("lobby")
            self.last_game,self.last_room,self.last_finished=gid,rid,finished
            notices=new.get("notices",[])
            prior=old.get("notices",[])
            if notices!=prior and notices:
                last=notices[-1]
                if last.get("type")=="rematch_request" and (not prior or last!=prior[-1]):
                    if self.is_lobby():
                        accepted=messagebox.askyesno("Rematch",str(last.get("username","Opponent"))+" invites you to play again. Accept?",parent=self.root)
                        # Defer until current ACK has settled.
                        self.pending_rematch=(last["gid"],accepted)
                elif last.get("type")=="join_request_rejected":self.status.set("The host declined your application.")
                elif last.get("type")=="matchmaking_failed":self.status.set("No match found. Try another time control.")
                elif last.get("type")=="rematch_rejected":self.status.set("The rematch was declined.")
            if new.get("status")!=old.get("status"):
                status=new.get("status","")
                if status.startswith("Illegal move"):self.status.set("That move is not legal.")
                elif status.startswith("Premove:"):self.status.set("Premove queued. Right-click the board to cancel.")
                elif "timeout" in status.lower():self.status.set(status)
            self.nav_update();self.update_page()
        elif self.page!="login":
            self.replay_gid=self.replay_ply=None;self.applied.clear();self.pending_rematch=None
            self.last_game=self.last_room=self.last_finished=None
            self.show("login");self.status.set("Signed out.")
    def tick(self):
        for _ in range(32):
            try:g,item=self.bridge.inbox.get_nowait()
            except queue.Empty:break
            if g==self.bridge.generation:
                # Process every full snapshot in arrival order; transient game transitions
                # and ACKs can carry user-visible information.
                self.handle_snapshot(item)
        if getattr(self,"pending_rematch",None) and self.authenticated() and not self.busy():
            gid,yes=self.pending_rematch;self.pending_rematch=None
            self.send("respond_rematch",gid=gid,accept=yes)
        if self.page=="lobby" and self.is_lobby() and not self.busy() and time.monotonic()>=self.next_refresh:
            if self.send("list_rooms"):self.next_refresh=time.monotonic()+5
        self.update_clocks()
        self.root.after(40,self.tick)

if __name__=="__main__":
    root=tk.Tk();App(root);root.mainloop()
