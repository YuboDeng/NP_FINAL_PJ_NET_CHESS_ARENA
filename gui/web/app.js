"use strict";
const $=id=>document.getElementById(id),main=$("main"),token=location.hash.slice(1)||sessionStorage.getItem("arena_token")||"";
if(location.hash){sessionStorage.setItem("arena_token",token);history.replaceState(null,"",location.pathname)}
const START="rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",MODES={casual:"Casual",manual:"Hosted",rotation:"Rotation",arena:"Arena"},TIMES=["1","3","5","10"],GLYPHS={p:"♟",r:"♜",n:"♞",b:"♝",q:"♛",k:"♚"};
let s={},seq=-1,generation=-1,name="",page="",renderer=null,view3d=true,flipped=false,selected=null,replay=null,ply=null,clockAt=performance.now(),lastGame=null,lastRoom=null,lastFinished=null,lastAck="",noticeCursor=[],applied=new Set(),sending=false,hold=0,refreshAt=0,lastBoard="",filter="",modal=false;
const auth=()=>s.pid!=null,room=()=>s.room||{},game=()=>s.game||{},live=()=>replay===null&&game().gid!=null,display=()=>replay===null?game():(s.completed||[]).find(g=>g.gid===replay)||{},hist=()=>replay===null?s.history||[]:display().history||[],analysis=()=>ply!==null&&!!s.analysis_fen&&!s.playing,fen=()=>analysis()?s.analysis_fen:display().fen||START,playing=()=>live()&&s.playing&&!game().result,lobby=()=>auth()&&room().rid==null&&game().gid==null&&!s.queued,busy=()=>sending||s.busy||performance.now()<hold;
function status(t){$("status").textContent=t}
function el(tag,text="",cls=""){let n=document.createElement(tag);n.textContent=text;if(cls)n.className=cls;return n}
function btn(label,fn,primary=false,disabled=false){let b=el("button",label,primary?"primary":"");b.type="button";b.disabled=!!disabled;b.onclick=fn;return b}
function put(id,value){let n=$(id);if(n&&n.textContent!==String(value))n.textContent=value}
function fill(id,key,build){let n=$(id);if(!n||n.dataset.key===key)return;n.dataset.key=key;n.replaceChildren();build(n)}
function add(p,...nodes){p.append(...nodes.filter(Boolean))}
function member(pid,fallback="Opponent"){if(pid==null)return "Stockfish";if(pid===s.pid)return name;return (room().members||[]).find(m=>m.pid===pid)?.username||fallback}
function vals(raw){return Array.isArray(raw)?raw.filter(x=>Array.isArray(x)&&x.length===2).map(x=>x[1]):Object.values(raw||{})}
function result(g){let r=g.result;if(!r)return "";let part=s.pid!=null&&(g.white===s.pid||g.black===s.pid),winner=r.outcome==="white_win"?g.white:g.black;let label=r.outcome==="draw"?"Draw":r.outcome==="aborted"?"Game cancelled":part?(winner===s.pid?"Victory":"Defeat"):(r.outcome==="white_win"?"White wins":"Black wins");return label+" · "+String(r.reason||"").replaceAll("_"," ")}
async function command(type,args={},force=false){
 if(busy()&&!force){status("Wait for the current action.");return false}
 sending=true;try{let r=await fetch("/api/command",{method:"POST",headers:{"Content-Type":"application/json","X-NetChess-Token":token},body:JSON.stringify({type,...args})}),v=await r.json();if(!r.ok||!v.ok){status(v.error||"Request failed");return false}hold=performance.now()+180;return true}catch(e){status("Local client bridge unavailable");return false}finally{sending=false}
}
function gameCmd(type,args={}){if(live())return command(type,{gid:game().gid,...args})}
function form(title,fields,action,fn){
 if($("dialog").open)return;
 modal=true;put("form-title",title);put("form-submit",action);let f=$("fields");f.replaceChildren();
 for(let [key,label,value,choices] of fields){let row=el("label",label,"form-field"),input;if(choices){input=el("select");for(let c of choices){let opt=el("option",typeof c==="string"?c:c[1]);opt.value=typeof c==="string"?c:c[0];input.append(opt)}}else{input=el("input");input.required=true;input.maxLength=128}input.name=key;input.value=value;row.append(input);f.append(row)}
 $("form").onsubmit=async e=>{e.preventDefault();$("form-submit").disabled=true;try{if(await fn(Object.fromEntries(new FormData($("form")))))$("dialog").close()}finally{$("form-submit").disabled=false}};
 $("dialog").showModal()
}
$("form-cancel").onclick=()=>$("dialog").close();$("dialog").onclose=()=>modal=false;
function choosePromotion(u){form("Promote your pawn",[["piece","Choose a piece","q",[["q","♛  Queen"],["r","♜  Rook"],["b","♝  Bishop"],["n","♞  Knight"]]]],"Promote",v=>sendMove(u+v.piece))}
function go(p){if(p==="room"&&room().rid==null)p="lobby";if(p==="game"&&game().gid==null&&replay===null)p="history";if(page===p)return;if(page==="game"&&p!=="game"&&analysis()){command("local_analysis_close",{},true);ply=null}if(renderer){renderer.destroy();renderer=null}page=p;selected=null;lastBoard="";main.replaceChildren();builders[p]();update()}
function header(){
 let online=!!s.connected;$("connection").textContent=online?"Connected":s.connecting?"Connecting":"Offline";$("connection").classList.toggle("online",online);put("identity",auth()?name+" · Guest":"");$("disconnect").hidden=!online&&!s.connecting;$("nav").hidden=!auth();
 for(let b of $("nav").querySelectorAll("button[data-page]")){let p=b.dataset.page;b.hidden=p==="room"&&room().rid==null||p==="game"&&game().gid==null&&replay===null;b.classList.toggle("active",p===page)}
}
$("disconnect").onclick=()=>{if(!playing()||confirm("Disconnect from your active game?"))command("local_disconnect",{},true)};
for(let b of $("nav").querySelectorAll("button[data-page]"))b.onclick=()=>{if(b.dataset.page==="game"&&game().gid!=null){replay=null;ply=null;flipped=game().black===s.pid;if(page==="game"){page="";go("game");return}}go(b.dataset.page)};
const builders={
 login(){
  main.innerHTML='<div class="login"><div class="hero"><div class="eyebrow">A MULTIPLAYER CHESS EXPERIENCE</div><h1>Make your<br><em>next move.</em></h1><div class="hero-art">♞</div><p class="muted">Challenge friends, discover live matches and train with Stockfish. A local-network chess arena with an immersive 3D board.</p></div><div class="card"><div class="eyebrow">ENTER THE ARENA</div><h2>Welcome, player.</h2><p class="muted lead">Connect to your chess server.</p><form id="login-form"><label class="form-field">Display name<input name="name" maxlength="40" value="Guest" required></label><label class="form-field">Server IPv4 address<input name="host" value="127.0.0.1" required></label><label class="form-field">TCP port<input name="port" type="number" min="1" max="65535" value="8080" required></label><button class="primary wide" id="login-btn">Enter as guest</button></form><p class="muted lead">No cloud service required. Guest access.</p></div></div>';
  $("login-form").onsubmit=async e=>{e.preventDefault();let v=Object.fromEntries(new FormData(e.target));await command("local_connect",{name:v.name,host:v.host,port:Number(v.port)})}
 },
 lobby(){
  main.innerHTML='<div class="eyebrow">YOUR NEXT GAME</div><h1>Welcome to the arena.</h1><p class="muted lead">Choose your opponent, find a room, or sharpen your tactics.</p><div id="cards" class="cards"></div><div id="queue-status" class="notice"></div><div class="card"><div class="section-head"><h2>Discover rooms</h2><div class="actions"><input id="search" placeholder="Find a room…" aria-label="Find a room"><button id="refresh" class="ghost">Refresh</button></div></div><div class="list" id="rooms"></div><p class="muted lead">Join a public room to play or observe its ongoing match. Private rooms require host approval.</p></div>';
  $("search").value=filter;$("search").oninput=e=>{filter=e.target.value;updateLobby()};$("refresh").onclick=()=>command("list_rooms");refreshAt=0
 },
 room(){
  main.innerHTML='<div class="eyebrow">MULTIPLAYER ROOM</div><h1 id="room-title"></h1><p class="muted lead" id="room-info"></p><div class="actions" id="room-actions"></div><div class="room-grid"><div class="card"><h2>Room members</h2><div id="members"></div><div id="host-actions" class="actions"></div><div id="requests"></div></div><div class="card" id="room-chat"></div></div>';
  buildChat("room-chat")
 },
 game(){
  main.innerHTML='<div class="game-head"><div><div class="eyebrow">THE CHESS TABLE</div><h1 id="game-title"></h1></div><div class="muted" id="game-meta"></div></div><div class="game-layout"><section class="stage"><div id="board-host"></div><div class="stage-controls" id="board-controls"></div></section><section class="game-side"><div id="top-player" class="player"></div><div class="card small-card"><div id="turn" class="turn"></div><div id="result" class="result-banner"></div><div id="moves" class="moves"></div><div id="replay-controls" class="actions"></div></div><div id="bottom-player" class="player"></div><div class="card small-card"><div id="game-actions" class="actions"></div><div id="eval" class="muted"></div><div class="eval-bar" id="eval-bar" hidden><div class="eval-fill" id="eval-fill"></div></div></div><div id="game-chat" class="card small-card"></div></section></div>';
  for(let id of ["top-player","bottom-player"]){let n=$(id);add(n,el("div","","player-name"),el("div","—","clock"))}
  buildChat("game-chat");setupBoard()
 },
 history(){
  main.innerHTML='<div class="eyebrow">YOUR SESSION</div><h1>Game history.</h1><p class="muted lead">Review games completed during this connection. Permanent account history is not connected yet.</p><div class="card" id="history-list"></div>'
 }
};
function quick(){form("Quick match",[["minutes","Minutes per side","3",TIMES]],"Find opponent",v=>command("join_matchmaking",{mode:"random",minutes:+v.minutes}))}
function create(){form("Create a room",[["name","Room name",name+"'s room"],["mode","Room type","casual",Object.entries(MODES)],["minutes","Minutes per side","3",TIMES],["access","Privacy","public",["public","private"]]],"Create room",v=>command("create_room",{name:v.name.trim(),mode:v.mode,minutes:+v.minutes,rated:false,is_private:v.access==="private"}))}
function train(){form("Play Stockfish",[["mode","Training mode","assisted",[["assisted","Assisted practice"],["challenge","Challenge"]]],["color","Play as","random",["random","white","black"]],["minutes","Minutes per side","0",[["0","Unlimited"],...TIMES]],["difficulty","Engine skill (0–20)","5",Array.from({length:21},(_,i)=>String(i))]],"Start game",v=>command("create_training_game",{mode:v.mode,color:v.color,minutes:+v.minutes,difficulty:+v.difficulty}))}
function updateLobby(){
 if(!$("cards"))return;let can=lobby(),blocked=!can;
 fill("cards",String(can),n=>{for(let [symbol,title,desc,action,fn] of [["♞","Play online","Random opponent · Unrated","Find a match",quick],["♜","Play computer","Challenge or assisted practice","Train with AI",train],["♟","Host a room","Invite friends · Four modes","Create room",create]]){let c=el("article","","card action-card");add(c,el("span",symbol,"symbol"),el("h2",title),el("p",desc,"muted"),btn(action,fn,true,blocked));n.append(c)}});
 fill("queue-status",String(s.queued)+can,n=>{if(s.queued)add(n,el("span","Searching for an opponent… "),btn("Cancel",()=>command("leave_matchmaking")));else if(!can)n.textContent="Finish your current activity before joining another match."});
 let rs=(s.rooms||[]).filter(r=>String(r.name||"").toLowerCase().includes(filter.toLowerCase()));
 fill("rooms",JSON.stringify([rs,[...applied],can]),n=>{if(!rs.length)n.append(el("p","No rooms found. Create one and invite a friend.","muted"));for(let r of rs){let row=el("div","","list-row"),pending=applied.has(r.rid);add(row,el("span",r.name||"Room","name"),el("span",MODES[r.mode]||r.mode,"hide-small"),el("span",r.is_private?"Private":"Public","tag"),el("span",String(r.player_count||0)+"/2 seats · "+String(r.member_count||0),"hide-small"),btn(pending?"Cancel request":r.is_private?"Apply":"Join / watch",()=>command(pending?"cancel_join_request":r.is_private?"request_join_room":"join_room",{rid:r.rid}),!pending,blocked));n.append(row)}});
}
function buildChat(id){let n=$(id);n.replaceChildren();add(n,el("h3","Room chat"),el("div","","chat"));let f=el("form","","chat-form"),i=el("input");i.placeholder="Say something…";i.maxLength=500;i.setAttribute("aria-label","Chat message");let b=btn("Send",()=>{});b.type="submit";b.onclick=null;add(f,i,b);f.onsubmit=async e=>{e.preventDefault();if(i.value.trim()&&await command("room_chat",{message:i.value.trim()}))i.value=""};n.append(f)}
function updateChat(id){let n=$(id);if(!n)return;n.hidden=room().rid==null;if(n.hidden)return;let log=n.querySelector(".chat"),t=(s.notices||[]).filter(x=>x.type==="chat_message"&&x.rid===room().rid).map(x=>(x.username||member(x.pid,"Player"))+":  "+x.message).join("\n\n")||"No messages yet.";if(log.textContent!==t){let end=log.scrollTop+log.clientHeight>=log.scrollHeight-15;log.textContent=t;if(end)log.scrollTop=log.scrollHeight}}
function updateRoom(){
 let r=room(),seat=(r.players||[]).find(p=>p.pid===s.pid),owner=r.owner===s.pid,active=r.current_game!=null,queued=(r.waiting_queue||[]).includes(s.pid);
 put("room-title",r.name||"Room");put("room-info",(MODES[r.mode]||r.mode||"")+" · "+(r.settings?.minutes||"—")+" min · "+(r.is_private?"Private":"Public")+(r.arena?" · Win streak "+r.arena.win_streak:""));
 fill("room-actions",JSON.stringify([r.mode,seat,owner,active,queued,r.players?.length]),n=>{
 if(active)add(n,btn("Watch / return to game",()=>go("game"),true));
 if(r.mode==="casual"&&!active&&!seat&&(r.players||[]).length<2)add(n,btn("Take a seat",()=>command("take_seat"),true));
 if(seat&&!active)add(n,btn(seat.ready?"Not ready":"Ready to play",()=>command("set_ready",{ready:!seat.ready}),true));
 if(seat)add(n,btn("Leave seat",()=>{if(!playing()||confirm("Leaving forfeits your game. Continue?"))command("leave_seat")}));
 if(["arena","rotation"].includes(r.mode)&&!seat)add(n,btn(queued?"Leave queue":"Join playing queue",()=>command(queued?"leave_queue":"join_queue"),!queued));
 add(n,btn("Leave room",()=>{if(!playing()||confirm("Leaving forfeits your game. Continue?"))command("leave_room")}));
 });
 fill("members",JSON.stringify([r.members,r.players,r.owner,r.waiting_queue,s.pid]),n=>{for(let m of r.members||[]){let p=(r.players||[]).find(x=>x.pid===m.pid),row=el("div","","member"),left=el("div");add(left,el("strong",m.username+(m.pid===s.pid?" (you)":"")),el("div",(m.pid===r.owner?"Host · ":"")+(p?(p.ready?"Ready":"Seated"):(r.waiting_queue||[]).includes(m.pid)?"Waiting":"Spectator"),"muted"));add(row,left,el("span",m.online?"Online":"Offline","tag"));if(owner&&m.pid!==s.pid)add(row,btn("Make host",()=>{if(confirm("Transfer host controls?"))command("transfer_owner",{pid:m.pid})}));n.append(row)}});
 fill("host-actions",JSON.stringify([owner,active,r.mode,r.members,r.settings]),n=>{if(!owner)return;if(!active&&r.mode!=="arena"){add(n,btn("Change mode",()=>form("Room mode",[["mode","Mode",r.mode,Object.entries(MODES)]],"Save",v=>v.mode==="arena"&&!confirm("Arena mode cannot be switched back. Continue?")?false:command("change_room_mode",{mode:v.mode}))),btn("Time control",()=>form("Time control",[["minutes","Minutes per side",String(r.settings?.minutes||3),TIMES]],"Save",v=>command("change_game_settings",{minutes:+v.minutes,rated:false}))));}
 if(!active&&r.mode==="manual"){let choices=(r.members||[]).filter(m=>m.online).map(m=>[String(m.pid),m.username+" (#"+m.pid+")"]);if(choices.length>=2)add(n,btn("Assign players",()=>form("Assign two players",[["a","First player",choices[0][0],choices],["b","Second player",choices[1][0],choices]],"Assign",v=>v.a!==v.b&&command("assign_players",{p1:+v.a,p2:+v.b}))))}
 });
 fill("requests",JSON.stringify([owner,s.requests]),n=>{if(!owner)return;add(n,el("h3","Join requests"),btn("Refresh",()=>command("get_pending_requests")));for(let q of s.requests||[]){let row=el("div","","member");add(row,el("span",q.username||"Player"),btn("Approve",()=>command("approve_join_request",{pid:q.pid}),true),btn("Decline",()=>command("reject_join_request",{pid:q.pid})));n.append(row)}});
 updateChat("room-chat")
}
function setupBoard(){
 if(renderer){renderer.destroy();renderer=null}let host=$("board-host");host.replaceChildren();
 if(view3d){let c=el("canvas");c.setAttribute("aria-label","Interactive 3D chessboard");host.append(c);try{renderer=new ArenaBoard(c,selectSquare,clearSelection);renderer.orient(flipped);c.addEventListener("webglcontextlost",e=>{e.preventDefault();view3d=false;status("Graphics context lost. Switched to 2D.");setupBoard()},{once:true})}catch(e){view3d=false;status("WebGL unavailable. Using 2D board.");host.replaceChildren()}}
 if(!renderer){let b=el("div","","board2d");b.id="flat-board";host.append(b)}
 let f=$("board-controls");f.replaceChildren();add(f,btn(renderer?"2D board":"3D board",()=>{view3d=!view3d;setupBoard()},true),btn("Flip",()=>{flipped=!flipped;if(renderer)renderer.orient(flipped);updateGame()}));
 if(renderer)add(f,btn("Top view",()=>renderer.top()),btn("Reset camera",()=>renderer.reset()));
 add(f,el("span",renderer?"Right drag: orbit · Scroll: zoom":"Click a piece and destination","muted"));lastBoard="";updateBoard()
}
function boardEnabled(){return playing()||analysis()}
function clearSelection(){selected=null;if(s.premove)command("local_cancel_premove",{},true);updateBoard()}
function canPick(sq){let p=parseFen(fen())[sq];if(!p||!boardEnabled())return false;if(analysis()||s.my_turn)return (s.legal_moves||[]).some(u=>u.slice(0,2)===sq);return (p===p.toUpperCase())===(game().white===s.pid)}
function selectSquare(sq){
 if(!boardEnabled()||busy()||modal)return;
 if(!selected){if(canPick(sq))selected=sq;updateBoard();return}
 if(selected===sq){selected=null;updateBoard();return}
 if(canPick(sq)){selected=sq;updateBoard();return}
 let u=selected+sq,p=parseFen(fen())[selected];selected=null;updateBoard();
 if(p&&p.toLowerCase()==="p"&&"18".includes(sq[1]))choosePromotion(u);else sendMove(u)
}
async function sendMove(u){if(!boardEnabled())return false;if((analysis()||s.my_turn)&&!(s.legal_moves||[]).includes(u)){status("That move is not legal.");return false}return command(analysis()?"local_analysis_move":"local_move",{uci:u})}
function hint(){return live()&&s.assisted&&s.my_turn&&!analysis()?vals(s.results).filter(x=>x.type==="hint_result"&&x.success&&x.gid===game().gid&&x.revision===game().revision).sort((a,b)=>b.job_id-a.job_id)[0]?.bestmove||"":""}
function updateBoard(){
 if(page!=="game"||!$("board-host"))return;
 let h=hist(),last=analysis()?(ply>0?h[ply-1]?.uci||"":""):h.at(-1)?.uci||"",targets=selected?(s.legal_moves||[]).filter(u=>u.slice(0,2)===selected).map(u=>u.slice(2,4)):[],data={fen:fen(),selected,targets,last,premove:live()?s.premove||"":"",hint:hint(),animate:live()&&!analysis()};
 let key=JSON.stringify([data,flipped]);if(key===lastBoard)return;lastBoard=key;
 if(renderer){renderer.set(data);return}
 let b=$("flat-board");if(!b)return;b.replaceChildren();let cells=parseFen(data.fen);
 for(let r of (flipped?"12345678":"87654321"))for(let f of (flipped?"hgfedcba":"abcdefgh")){
 let sq=f+r,p=cells[sq],n=btn(p?GLYPHS[p.toLowerCase()]:"",()=>selectSquare(sq));n.setAttribute("aria-label",sq+(p?" "+p:""));n.className=((FILES.indexOf(f)+Number(r))%2===0?"light":"dark")+(sq===selected?" selected":data.premove&&[data.premove.slice(0,2),data.premove.slice(2,4)].includes(sq)?" premove":last&&[last.slice(0,2),last.slice(2,4)].includes(sq)?" last":"")+(targets.includes(sq)?" target":"")+(p&&p===p.toUpperCase()?" white-piece":" black-piece");b.append(n)}
}
function openPly(n){if(s.playing){status("Replay is available after your game.");return}if(replay===null&&!s.synced){status("Waiting for synchronized history.");return}n=Math.max(0,Math.min(hist().length,n));command("local_analysis_open",{ply:n,...(replay!==null?{gid:replay}:{})}).then(ok=>{if(ok){ply=n;selected=null;updateGame()}})}
function returnLive(){command("local_analysis_close",{},true);ply=null;selected=null;if(game().gid!=null){replay=null;flipped=game().black===s.pid;if(renderer)renderer.orient(flipped)}updateGame()}
function updateGame(){
 if(!$("game-title"))return;let g=display(),h=hist(),r=room(),p=playing(),a=analysis(),pending=vals(s.jobs),post=pending.find(j=>j.type==="request_post_game_analysis"),assist=pending.find(j=>j.type!=="request_post_game_analysis");
 put("game-title",a?"Local analysis":replay!==null?"Game review":p?"Your game":"Live spectating");
 let watching=(r.members||[]).filter(m=>m.online&&m.pid!==g.white&&m.pid!==g.black).length;
 put("game-meta",g.rid!=null&&r.rid===g.rid?r.name+" · "+watching+" watching":g.training?"Stockfish training":"Online match");
 put("turn",p?s.my_turn?"Your turn":"Opponent's turn":a?"Explore a variation":"");put("result",result(g));
 fill("moves",JSON.stringify(h),n=>{if(!h.length)n.append(el("p","The first move awaits.","muted"));for(let i=0;i<h.length;i+=2){let row=el("div","","move-row");add(row,el("span",String(i/2+1),"muted"),btn(h[i].uci,()=>openPly(i+1)),h[i+1]?btn(h[i+1].uci,()=>openPly(i+2)):el("span"));n.append(row)}n.scrollTop=n.scrollHeight});
 fill("replay-controls",JSON.stringify([!!s.playing,ply,h.length,replay,s.synced]),n=>{let disabled=!!s.playing;add(n,btn("|‹",()=>openPly(0),false,disabled),btn("‹",()=>openPly((ply??h.length)-1),false,disabled),btn("›",()=>openPly((ply??h.length)+1),false,disabled),btn("›|",()=>openPly(h.length),false,disabled),btn("Live / final",returnLive,false,disabled),el("span","Ply "+(ply??h.length)+"/"+h.length,"muted"))});
 let draw=p&&g.draw_offer!=null&&g.draw_offer!==s.pid,participant=s.pid!=null&&(g.white===s.pid||g.black===s.pid);
 fill("game-actions",JSON.stringify([p,a,draw,s.assisted,s.my_turn,assist?.job_id,post?.job_id,replay,g.gid,g.result,lobby(),ply,s.premove]),n=>{
 if(p){add(n,btn("Resign",()=>{if(confirm("Resign this game?"))gameCmd("resign")}));
 if(draw)add(n,btn("Accept draw",()=>gameCmd("respond_draw",{accept:true}),true),btn("Decline",()=>gameCmd("respond_draw",{accept:false})));else add(n,btn("Offer draw",()=>gameCmd("offer_draw")));
 add(n,btn("Claim draw",()=>{let u=prompt("Optional intended move in UCI (blank for current position):","");if(u!==null)gameCmd("claim_draw",{revision:game().revision,...(u.trim()?{uci:u.trim()}: {})})}));if(s.premove)add(n,btn("Cancel premove",clearSelection));
 if(s.assisted){add(n,btn("Undo",()=>gameCmd("undo_move",{revision:game().revision})));if(s.my_turn&&!assist)add(n,btn("Hint",()=>gameCmd("request_hint",{revision:game().revision}),true),btn("Evaluate",()=>gameCmd("request_evaluation",{revision:game().revision})));if(assist)add(n,btn("Cancel engine",()=>command("cancel_assistance",{job_id:assist.job_id})))}
 }else{if(a)add(n,btn("Undo variation",()=>command("local_analysis_undo")),btn("Redo variation",()=>command("local_analysis_redo")));else add(n,btn("Review position",()=>openPly(hist().length),true));
 if(replay!==null&&participant&&g.result?.outcome!=="aborted"){add(n,post?btn("Cancel analysis",()=>command("cancel_post_game_analysis",{job_id:post.job_id})):btn("Analyze recorded ply",()=>command("request_post_game_analysis",{gid:replay,ply:ply??hist().length}),true));if(lobby()&&g.rid==null&&!g.training)add(n,btn("Rematch",()=>command("request_rematch",{gid:replay})))}
 if(r.rid!=null)add(n,btn("Back to room",()=>go("room")));else add(n,btn("Lobby",()=>go("lobby")))
 }});
 let evaluation=vals(s.results).filter(x=>x.success&&x.gid===g.gid&&(replay!==null?x.type==="post_game_analysis_result"&&x.ply===(ply??h.length):s.assisted&&s.my_turn&&!a&&x.revision===g.revision)).sort((x,y)=>y.job_id-x.job_id)[0],score=evaluation?.info?.score;
 let label=score?(score.type==="cp"?(score.value>=0?"+":"")+(score.value/100).toFixed(2)+" (White)":(score.value>0?"White":"Black")+" mates in "+Math.abs(score.value)):"";
 put("eval",(replay!==null&&label?"Recorded ply · ":"")+label+(hint()?" · Hint: "+hint():"")+(pending.length&&!label?"Engine thinking…":""));$("eval-bar").hidden=!score;if(score){let share=score.type==="mate"?(score.value>0?98:2):50+47*Math.tanh(score.value/400);$("eval-fill").style.width=share+"%"}
 updateBoard();updateClocks();updateChat("game-chat")
}
function updateClocks(){if(page!=="game"||!$("top-player"))return;let g=display(),h=hist();for(let [id,white] of [["top-player",flipped],["bottom-player",!flipped]]){
 let node=$(id),pid=g[white?"white":"black"],active=live()&&!analysis()&&!g.result&&g.white_turn===white&&g.gid!=null,ms=g[white?"white_time":"black_time"]||0;
 if(analysis()&&ply!==null)ms=ply===0?(g.settings?.minutes||0)*60000:(h[ply-1]?.[white?"white_time":"black_time"]||0);
 else if(active)ms-=performance.now()-clockAt;
 let sec=Math.max(0,Math.ceil(ms/1000)),clock=g.settings?.minutes===0?"∞":String(Math.floor(sec/60)).padStart(2,"0")+":"+String(sec%60).padStart(2,"0");
 node.classList.toggle("active",active);node.children[0].textContent=(white?"♔ ":"♚ ")+(g.gid!=null?member(pid,white?"White":"Black"):"—")+(pid!=null&&pid===s.pid?" (you)":"");node.children[1].textContent=clock;
 }}
function updateHistory(){fill("history-list",JSON.stringify([s.completed,s.playing]),n=>{let gs=(s.completed||[]).slice().reverse();if(!gs.length)add(n,el("p","Complete a game to begin your collection.","muted"));for(let g of gs){let row=el("div","","member"),left=el("div");add(left,el("strong",g.training?"Stockfish":"Online game"),el("div",result(g)+" · "+(g.history||[]).length+" plies","muted"));add(row,left,btn("Review",()=>{replay=g.gid;ply=null;flipped=g.black===s.pid;go("game")},true,!!s.playing));n.append(row)}})}
function update(){header();if(page==="login"&&$("login-btn"))$("login-btn").disabled=!!s.connecting||!!s.connected&&!auth();else if(page==="lobby")updateLobby();else if(page==="room")updateRoom();else if(page==="game")updateGame();else if(page==="history")updateHistory()}
function acceptState(next){
 let old=s;s=next;if(JSON.stringify(old.game)!==JSON.stringify(s.game))clockAt=performance.now();
 if(s.ack&&JSON.stringify(s.ack)!==lastAck){let ack=s.ack;lastAck=JSON.stringify(ack);if(!ack.success)status(String(ack.error||"Request failed").replaceAll("_"," "));else{if(ack.type==="request_join_room"||ack.type==="spectate_player"&&ack.pending)applied.add(ack.rid);if(ack.type==="cancel_join_request")applied.delete(ack.rid);if(ack.type==="guest_login")status("Welcome to NetChess Arena, "+name+".");else status(String(ack.type).replaceAll("_"," ")+" · OK")}}
 let notices=s.notices||[],overlap=0;for(let k=Math.min(noticeCursor.length,notices.length);k>0;k--){if(JSON.stringify(noticeCursor.slice(-k))===JSON.stringify(notices.slice(0,k))){overlap=k;break}}for(let n of notices.slice(overlap)){if(["join_request_approved","join_request_rejected","join_request_cancelled"].includes(n.type))applied.delete(n.rid);if(n.type==="rematch_request"&&lobby()){let yes=confirm("Opponent invites you to a rematch. Accept?");command("respond_rematch",{gid:n.gid,accept:yes},true)}}noticeCursor=notices;
 if(!auth()){if(page!=="login")go("login");if(!s.connected&&!s.connecting)status(s.status||"Disconnected");update();return}
 let gid=game().gid??null,rid=room().rid??null,finished=(s.completed||[]).at(-1)?.gid??null;
 if(gid!==null&&gid!==lastGame){replay=ply=null;selected=null;flipped=game().black===s.pid;if(page==="game")page="";go("game")}
 else if(gid===null&&finished!==null&&finished!==lastFinished){replay=finished;ply=null;selected=null;flipped=display().black===s.pid;if(page==="game")page="";go("game")}
 else if(rid!==null&&rid!==lastRoom&&gid===null){applied.delete(rid);go("room")}
 else if(rid===null&&lastRoom!==null&&page==="room")go("lobby");
 else if(page==="login")go("lobby");
 lastGame=gid;lastRoom=rid;lastFinished=finished;if(old.game?.revision!==s.game?.revision)selected=null;
 if(s.status!==old.status&&/Illegal move|timeout|unsafe ACK/.test(s.status||""))status(s.status);update()
}
async function poll(){
 try{let r=await fetch("/api/state?since="+seq,{headers:{"X-NetChess-Token":token},cache:"no-store"});if(!r.ok)throw Error(r.status===403?"Open the exact URL printed by web_app.py":"Local bridge unavailable");let v=await r.json();name=v.name;
 if(v.generation!==generation){generation=v.generation;lastGame=lastRoom=lastFinished=replay=ply=null;selected=null;noticeCursor=[];applied.clear();lastAck="";seq=-1}
 if(v.seq!==seq){for(let e of v.events||[]){if(e.seq>seq){acceptState(e.state);seq=e.seq}}if(v.seq!==seq){seq=v.seq;acceptState(v.state)}}
 if(page==="lobby"&&lobby()&&!busy()&&performance.now()>=refreshAt){refreshAt=performance.now()+5000;command("list_rooms")}
 }catch(e){status(e.message||"Local bridge unavailable")}
 setTimeout(poll,120)
}
go("login");poll();setInterval(updateClocks,100);
