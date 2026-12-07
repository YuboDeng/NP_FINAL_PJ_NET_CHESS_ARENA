# NetChess Arena — Client/Server Protocol Handoff

Status: implementation contract for the fix/stockfish-protocol-handoff branch, based on main d5e7ed3. Static review only; compilation and integration tests must pass before merge. This is the wire protocol, not the JSON library or UCI reference.

## 1. Transport and client state

TCP IPv4, port 8080. UTF-8 NDJSON: one compact JSON object followed by LF (\n). TCP can fragment or combine messages; buffer bytes until LF, parse each complete line, and preserve unfinished bytes. Do not pretty-print JSON on the wire. Escape embedded line breaks in JSON strings. Server limits receive buffering to 1 MiB and queued output per connection to 4 MiB; overflow closes the connection. No TLS in this development server; do not send real passwords.

Every request has a string `type`. Successful synchronous responses contain the same type and `success:true`; errors usually contain `success:false,error:string`. Invalid JSON/missing or incorrectly typed mandatory fields produce `{"type":"error","success":false,"error":"invalid_request"}`; unknown authenticated commands produce error/unknown_request; unauthenticated commands except guest_login return their requested type/not_logged_in.

Server events can arrive before the matching acknowledgement, during other requests, or between requests. Events usually do not have a success field. Analysis terminal events do have success. Use a permanent receive loop and dispatch on type; do not assume the next line is the response. Since there is no general request_id, serialize requests awaiting an ACK (especially repeated requests of the same type); match asynchronous search results by job_id. Do not infer successful game creation solely from ACK: a game_started/game_state/game_finished event can arrive before it if the initial AI submission fails.

IDs (pid, rid, gid, job_id, revision, ply) are nonnegative integer JSON values; 0 is valid. Use uint64-compatible storage; do not use floating-point identifiers. Nullable IDs use JSON null, not -1. Server derives caller identity from connection, not request pid. Only guest login is wired; registered login, tokens, reconnect requests and persistent history are not yet exposed. Guest login after disconnect creates a new pid; disconnected sessions expire after 60 seconds. No heartbeat command exists.

## 2. Request catalogue

All commands below require authentication except guest_login. Required fields listed exclude type. All success responses include type/success in addition to the payload listed. A dash means no additional field. IDs are unsigned integers; strings/booleans are strict JSON types. Room/game membership and role checks are server-authoritative.

| Request type | Required fields | Additional success fields |
|---|---|---|
| guest_login | username:string | pid |
| logout | — | — |
| create_room | name:string, is_private:bool, mode:string, minutes:int, rated:bool | rid |
| list_rooms | — | rooms[] |
| join_room | rid | rid |
| leave_room | — | rid |
| get_room_state | — | room snapshot |
| request_join_room | rid | rid |
| approve_join_request | pid | rid,pid |
| reject_join_request | pid | rid,pid |
| cancel_join_request | rid | rid |
| get_pending_requests | — | rid,requests[] |
| transfer_owner | pid | rid,owner |
| change_game_settings | minutes:int,rated:bool | rid |
| assign_players | p1,p2 | rid |
| take_seat | — | rid |
| leave_seat | — | rid |
| join_queue | — | rid |
| leave_queue | — | rid |
| set_ready | ready:bool | rid |
| room_chat | message:string | — |
| get_game_state | gid | game snapshot |
| get_game_history | gid | gid,revision,ply,history[] |
| make_move | gid,revision,uci:string | gid,revision |
| undo_move | gid,revision | gid,revision |
| resign | gid | gid |
| offer_draw | gid | gid |
| respond_draw | gid,accept:bool | gid |
| claim_draw | gid,revision; optional uci:string/null | gid |
| join_matchmaking | mode:string,minutes:int | mode,minutes |
| leave_matchmaking | — | — |
| get_matchmaking_state | — | queued:bool; mode,minutes only if queued |
| request_rematch | gid | gid |
| respond_rematch | gid,accept:bool | gid; new_gid if accepted |
| create_training_game | mode:string,color:string,minutes:int,difficulty:int | gid |
| request_hint | gid,revision | job_id,gid,revision |
| request_evaluation | gid,revision | job_id,gid,revision |
| cancel_assistance | job_id | job_id |
| request_post_game_analysis | gid,ply | gid,ply,job_id |
| cancel_post_game_analysis | job_id | job_id |

Room modes: casual, manual, arena, rotation. Room and matchmaking minutes: 1,3,5,10. Matchmaking modes: random,rated (rated requires registered account and rating, not reachable through current guest-only authentication). Room chat 1–1024 bytes. Private room approval/rejection targets pid; owner is inferred from caller's current room. A player must be in lobby (no room, active game or matchmaking queue) to create/join room, enter matchmaking or training. Training is unrated and outside rooms. Manual assignment is controlled by owner; room-specific permissions and automatic queue rotation are server-authoritative. A rematch is currently offered for completed non-room, non-training, non-aborted PvP games.

## 3. Snapshot schemas

Room list entry: {rid,owner,name,is_private,mode,member_count,player_count}.
Pending request entry: {pid,username,online}.
Room snapshot (room_state event; get_room_state ACK substitutes type and adds success):

```json
{"type":"room_state","rid":0,"owner":0,"name":"Lobby","is_private":false,"mode":"casual","settings":{"minutes":5,"rated":false},"members":[{"pid":0,"username":"Alice","online":true}],"players":[{"pid":0,"ready":false}],"waiting_queue":[],"current_game":null,"arena":null}
```

arena, if present, is an object: champion (pid/null), win_streak, daily_streak, daily_highest_streak, daily_champion (pid/null), highest_win_streak, record_holder (pid/null), total_defenses. All counts are nonnegative integers.

Game snapshot (game_state event; get_game_state ACK substitutes type and adds success):

```json
{"type":"game_state","gid":0,"rid":null,"settings":{"minutes":0,"rated":false},"white":0,"black":null,"fen":"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1","white_turn":true,"white_time":0,"black_time":0,"revision":0,"training":{"mode":"assisted","difficulty":10},"draw_offer":null,"result":null}
```

For ordinary PvP, training=null and both player IDs are present. For training exactly one player ID is null (AI). rid=null for matchmaking/training. Clock fields are integer milliseconds; minutes=0 means untimed, not an expired clock. Client may interpolate the active clock locally but must resync to server snapshots; no periodic clock push guarantee. FEN and white_turn are authoritative. Revision increments on successful moves and undo, never decreases on undo. Do not equate revision to ply.

result is null or {outcome,reason}. Outcomes: white_win, black_win, draw, aborted. Reasons: checkmate, stalemate, insufficient_material, threefold_repetition, fivefold_repetition, fifty_move_rule, seventy_five_move_rule, resignation, timeout, draw_agreement, disconnect, aborted.

History entries: {uci:string,white_time:int,black_time:int}; ply=history.length. UCI uses e2e4, e7e8q, standard castling e1g1/e1c1. History begins at standard initial position. get_game_history only serves accessible live games; game_finished includes final history before removal. Spectators in a room may query its live game; only players can make moves. Local replay/analysis board must not send simulated moves as make_move.

## 4. Server events

| Type | Fields besides type | Delivery |
|---|---|---|
| room_state | room snapshot | room members |
| player_joined / player_left | rid,pid,username | room members |
| join_request | rid,pid,username | room owner |
| join_request_approved / join_request_rejected | rid | applicant |
| join_request_cancelled | rid,pid | room owner |
| owner_changed | rid,old_owner,new_owner | room members |
| chat_message | rid,pid,username,message | room members |
| game_started | rid (nullable),gid | room members or participants |
| game_state | game snapshot | room members or participants |
| move_made | gid,pid (null for AI),uci,revision,white_time,black_time | room members or participants |
| game_finished | game snapshot fields plus history,ply,rating | room members or participants |
| matchmaking_failed | error | matched players |
| daily_arena_result | rid,date (YYYY-MM-DD),champion,highest_streak | room members |
| rematch_request | gid,pid,username | opponent |
| rematch_rejected / rematch_cancelled | gid | opponent |
| hint_result / evaluation_result | job_id,gid,revision,success,status; result/error fields below | requester |
| post_game_analysis_result | job_id,gid,ply,success,status; result/error fields below | requester |

game_finished rating is null or {white:{old_rating,new_rating},black:{old_rating,new_rating}}. The final game_state normally precedes game_finished. Save final history locally; subsequent get_game_state/get_game_history for that gid can fail. Room state may follow settlement. Joining an existing room does not guarantee an unsolicited game_state: inspect current_game and request it and history explicitly. A cancelled rematch or a failed matchmaking attempt is not a game result.

## 5. Training and asynchronous analysis

```json
{"type":"create_training_game","mode":"assisted","color":"black","minutes":0,"difficulty":10}
```

mode=challenge or assisted; color=white,black,random (human preference); minutes=0,1,3,5,10; difficulty=integer 0–20 (Stockfish Skill Level, not Elo). If human is black, server schedules first AI move automatically. AI searches for 1000 ms plus queue/IPC overhead; server clock remains authoritative. AI failure or rejected AI submission aborts the game; no automatic retry. AI move_made uses pid:null. Challenge prohibits hint/evaluation/undo. Assisted allows them only with the relevant game/turn permissions; undo restores the position before the last human move, invalidates old jobs, increments revision, and broadcasts game_state. Reload get_game_history after undo.

Example human request and ACK:
```json
{"type":"request_hint","gid":5,"revision":8}
{"type":"request_hint","success":true,"job_id":12,"gid":5,"revision":8}
```

The ACK is acceptance, not completion. Hint/evaluation use skill 20 and 1000 ms search. At most one tracked assistance request per current training position, regardless of purpose. Duplicate requests return assistance_already_pending and existing job_id. Do not send both simultaneously. Result is private, never modifies the board. Match job_id and gid/revision; discard if game or revision changed. Server silently invalidates old assistance jobs when a move/undo/settlement changes state; client must clear their pending UI on new revision or finish. Explicit cancel_assistance accepts job_id and returns ACK; while the position remains valid a terminal cancelled event follows. If revision changes first, terminal event may be suppressed. No live depth/progress event; show an indeterminate searching indicator after acceptance.

```json
{"type":"hint_result","job_id":12,"gid":5,"revision":8,"success":true,"status":"success","bestmove":"g1f3","ponder":"b8c6","info":{"depth":18,"seldepth":24,"score":{"type":"cp","value":35,"bound":"exact","perspective":"white"},"nodes":305000,"nps":305000,"time_ms":1000,"pv":["g1f3","b8c6"]}}
```

evaluation_result has identical shape. status=success,failed,cancelled,timeout. On failure success=false and error:string; bestmove/ponder/info may be absent. On success bestmove and ponder are string or null; info is object or null. Hint requires bestmove; evaluation requires info.score. Score type=cp or mate; cp is integer centipawn (divide by 100 for conventional display), mate is signed moves to mate. Positive favors white, negative black. Bound exact/lowerbound/upperbound; sign and bound normalized to white perspective by server. PV is an array of UCI moves, not a guaranteed line. Depth/seldepth are plies, nodes/nps nonnegative integer counters, time_ms milliseconds. Mate zero alone does not identify the winner; use actual position/result. AI move itself does not carry search info.

## 6. Post-game replay analysis

```json
{"type":"request_post_game_analysis","gid":5,"ply":24}
{"type":"request_post_game_analysis","success":true,"gid":5,"ply":24,"job_id":45}
```

ply=0 means initial position; ply=history.length is final position; intermediate values analyze that prefix. Only original participants may request. Server cache holds latest 128 non-aborted games with history <=2048 plies, in memory only, scoped to original pid. No persistence across restart/logout/new guest identity, no archive listing. A cache miss or unauthorized request returns game_not_accessible. One outstanding post-game analysis per requester, skill 20, 1500 ms search. Result uses post_game_analysis_result, same fields as assistance except ply replaces revision. Terminal positions may have no bestmove or score; no score yields analysis_unavailable. Accepted search owns a history copy, so eviction does not invalidate it. Cancel via {"type":"cancel_post_game_analysis","job_id":45}; ACK then terminal status cancelled; wait for terminal event before new request. Results not retained for offline clients. Whole-game batch analysis and streaming progress are not implemented.

## 7. Errors and client recovery

General: invalid_request, unknown_request, not_logged_in. Per-command errors include invalid_gid/rid/pid/revision/ply/job_id/minutes, player_busy, not_in_room, not_room_owner, game_not_accessible, and operation-specific *_failed. Move rejection codes: game_not_found, stale_position, not_your_turn, illegal_move, timeout, game_finished. On stale_position, reload game_state and history. Training: invalid_training_mode, invalid_color, invalid_difficulty, create_training_game_failed. Assistance: assistance_not_allowed, assistance_already_pending, history_unavailable, assistance_submission_failed, assistance_not_accessible, assistance_cancelled, no_bestmove, evaluation_unavailable. Post-game: analysis_already_pending, analysis_submission_failed, analysis_not_accessible, analysis_cancelled, analysis_unavailable. Engine failure strings may be human-readable diagnostics, not stable enum values: handle unknown errors generically using status/success. Queue is shared across all features (64 outstanding jobs, 30 s queue deadline); no priority scheduling.

## 8. Handoff boundaries and verification

Implemented on this branch: guest auth, room and matchmaking requests, game state/moves/history, AI training/undo/hint/evaluation, bounded post-game position analysis. Not implemented as wire endpoints: registered login/reconnection token/heartbeat, DB history/list/rating profile/leaderboard, live engine progress, batch game review. Do not build UI assuming these are available. DB integration must use persistent account/game IDs rather than transient pid/gid for authorization and history. Current no-TLS server is for local development.

Build on Linux/WSL:
```bash
sudo apt install g++ make nlohmann-json3-dev stockfish
cd server
make clean && make build
./server
```
Run existing tests from another terminal: python3 server/tests/test_application.py (from repo root, server running on localhost:8080). Run new Stockfish integration tests if present. No test pass is claimed by this document.
