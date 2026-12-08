"""Pure presentation helpers for the existing C++ client's JSON snapshots."""
import math

START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
MODE_NAMES = {"casual":"Casual", "manual":"Hosted", "rotation":"Rotation", "arena":"Arena"}
ERRORS = {
    "player_busy":"Finish or leave your current activity first.",
    "not_room_owner":"Only the host can do that.",
    "registered_account_required":"This activity requires a registered account.",
    "game_not_spectatable":"That game is not available for spectating.",
    "player_not_online":"That player is offline.",
    "player_not_in_game":"That player is not in a game.",
    "invalid_move":"That move is not legal.",
    "illegal_move":"That move is not legal.",
    "assistance_already_pending":"An engine request is already running.",
    "game_not_accessible":"This game is no longer accessible.",
    "rematch_not_available":"A rematch is no longer available.",
    "invalid_resume_token":"Your session has expired.",
    "applicant_offline":"The applicant is offline.",
    "unknown_request":"This action is not available on this server.",
}

def board_squares(fen):
    out = {}
    ranks = (fen or START_FEN).split()[0].split("/")
    if len(ranks) != 8:
        return {}
    for row, rank in enumerate(ranks):
        col = 0
        for p in rank:
            if p in "12345678":
                col += int(p)
            elif p in "PNBRQKpnbrqk" and col < 8:
                out[chr(97+col)+str(8-row)] = p
                col += 1
            else:
                return {}
        if col != 8:
            return {}
    return out

def member_name(room, pid, own_pid=None, own_name="", fallback="Opponent"):
    if pid is None:
        return "Stockfish"
    if pid == own_pid and own_name:
        return own_name
    return next((m.get("username") or fallback for m in room.get("members", [])
                 if m.get("pid") == pid), fallback)

def room_policy(room, pid):
    seats = {p["pid"]: bool(p.get("ready")) for p in room.get("players", [])}
    mode = room.get("mode")
    active = room.get("current_game") is not None
    owner = pid is not None and room.get("owner") == pid
    seated = pid is not None and pid in seats
    queued = pid is not None and pid in room.get("waiting_queue", [])
    return {
        "take_seat": mode == "casual" and not active and not seated and len(seats) < 2,
        "leave_seat": seated,
        "join_queue": mode in ("arena", "rotation") and not seated and not queued,
        "leave_queue": queued,
        "set_ready": seated and not active,
        "ready": seats.get(pid, False),
        "owner": owner,
        "assign_players": owner and not active and mode == "manual",
        "settings": owner and not active and mode != "arena",
        "active": active,
    }

def as_values(raw):
    if isinstance(raw, dict):
        return list(raw.values())
    if isinstance(raw, list):
        return [v[1] for v in raw if isinstance(v, list) and len(v)==2 and isinstance(v[1],dict)]
    return []

def game_result(game, pid):
    result = game.get("result") or {}
    outcome = result.get("outcome")
    if not outcome:
        return ""
    reason = result.get("reason", "").replace("_", " ").capitalize()
    participant = pid is not None and pid in (game.get("white"),game.get("black"))
    if outcome == "draw":
        title = "Draw"
    elif outcome == "aborted":
        title = "Game cancelled"
    elif outcome in ("white_win","black_win"):
        winner = game.get("white" if outcome=="white_win" else "black")
        title = ("You won!" if winner==pid else "You lost") if participant else (
            "White wins" if outcome=="white_win" else "Black wins")
    else:
        title = "Game over"
    return title + (" · "+reason if reason else "")

def time_label(game, white, elapsed=0):
    if not game:
        return "—"
    if (game.get("settings") or {}).get("minutes") == 0:
        return "∞"
    ms = game.get("white_time" if white else "black_time", 0)
    if game.get("result") is None and game.get("white_turn")==white:
        ms -= int(max(0,elapsed)*1000)
    sec = max(0,ms)//1000
    return f"{sec//60:02}:{sec%60:02}"

def score_label(score):
    if not isinstance(score,dict):
        return None
    value = score.get("value")
    if not isinstance(value,(int,float)):
        return None
    bound={"lowerbound":"≥","upperbound":"≤"}.get(score.get("bound"),"")
    if score.get("type")=="mate":
        return bound + ("White" if value>0 else "Black") + f" mates in {abs(value)}"
    if score.get("type")=="cp":
        return bound+f"{value/100:+.2f} (White)"
    return None

def white_share(score):
    if not score_label(score):
        return None
    v=score["value"]
    if score.get("type")=="mate":
        return .98 if v>0 else .02
    return .5+.47*math.tanh(v/400)
