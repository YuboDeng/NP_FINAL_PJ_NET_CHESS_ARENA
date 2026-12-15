// NetChess Arena graphical client (SFML).
// The GUI only draws and turns mouse/keyboard input into the same text commands the
// CLI uses; networking, state sync, premove, reconnect and Stockfish live in App.
// Each frame: App::step(0) polls the socket and engine without blocking, then we draw.

#include <SFML/Graphics.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <iostream>
#include <map>
#include <set>

#include "app.hpp"

using namespace ncc;
using std::string;

namespace {

constexpr int WIN_W = 1240, WIN_H = 820;
constexpr float SQ = 84.f;
constexpr float BX = 24.f, BY = 92.f;              // board origin
constexpr float PX = 724.f, PW = 492.f;            // right panel
constexpr float LOG_Y = 500.f, LOG_H = 262.f;      // log/chat box
constexpr float INPUT_Y = 772.f;

const sf::Color BG(32, 34, 38), PANEL(44, 47, 53), LIGHT(238, 216, 181), DARK(181, 136, 99);
const sf::Color TEXT(230, 230, 230), MUTED(150, 155, 165), ACCENT(98, 153, 210);
const sf::Color BTN(66, 72, 82), BTN_HOVER(84, 92, 104), BTN_OFF(52, 55, 61);
const sf::Color LAST_MOVE(205, 210, 106, 140), PREMOVE(220, 80, 80, 130), HINT(80, 190, 110, 150);
const sf::Color CHECK(230, 60, 60, 170), DOT(30, 30, 30, 90);

sf::String U(const string &s) { return sf::String::fromUtf8(s.begin(), s.end()); }

string to_utf8(const sf::String &s) {
    auto u = s.toUtf8();
    return string(u.begin(), u.end());
}

string sq_name(int sq) { return string{static_cast<char>('a' + sq % 8), static_cast<char>('1' + sq / 8)}; }
int sq_index(const string &s) { return (s[0] - 'a') + (s[1] - '1') * 8; }

struct Field {
    sf::String text;
    string placeholder;
    bool numeric = false;
    std::size_t max_len = 64;
};

struct LogLine {
    string text;
    sf::Color color;
};

class Gui {
public:
    explicit Gui(Options o) : app(std::move(o)) {}
    int run();

    // Timed actions for demos and automated checks (--at MS ACTION):
    // "shot:FILE" saves a screenshot, "drag:e2e4" drags a piece, "click:X,Y" clicks,
    // "quit" closes the window; anything else is run as a text command.
    std::vector<std::pair<int, string>> timed;

private:
    struct View;
    App app;
    sf::RenderWindow win;
    sf::Font ui, pieces;

    // input
    sf::Vector2f mouse;
    bool clicked = false;          // left button released this frame (for buttons)
    sf::Vector2f click_pos;
    Field *focus = nullptr;
    Field f_host, f_port, f_name, f_room, f_input;

    // board interaction
    int drag_from = -1, selected = -1;
    bool dragging = false;
    string promo_from, promo_to;   // waiting for promotion choice
    bool user_flip = false;

    // modes / options
    bool replay_mode = false;
    int ai_level = 3;
    bool ai_black = false;
    int ai_color = 0;            // server training: 0 white, 1 black, 2 random
    bool ai_assisted = true;     // server training: assisted (hint/eval/undo) or challenge
    int ai_minutes = 0;          // server training clock, 0 = untimed
    bool arena_confirm = false;
    int room_minutes = 5, mm_minutes = 5;
    int room_mode = 0;
    bool room_private = false;
    const std::vector<string> modes{"casual", "manual", "arena", "rotation"};

    // server bookkeeping
    std::vector<std::pair<std::uint64_t, string>> join_requests;
    std::optional<std::uint64_t> rematch_from_gid;
    string rematch_from_name;

    std::deque<LogLine> log;
    int log_scroll = 0;
    bool log_dirty = true;
    std::vector<LogLine> wrapped;   // log wrapped to the box width (rebuilt when log changes)
    std::size_t next_timed = 0;

    void run_timed(const View &v) {
        int now = clock_.getElapsedTime().asMilliseconds();
        while (next_timed < timed.size() && timed[next_timed].first <= now) {
            string a = timed[next_timed++].second;
            if (a.rfind("shot:", 0) == 0) {
                sf::Texture t;
                t.create(win.getSize().x, win.getSize().y);
                t.update(win);
                if (!t.copyToImage().saveToFile(a.substr(5))) std::cerr << "screenshot failed\n";
            } else if (a.rfind("drag:", 0) == 0 && a.size() >= 9) {
                auto c = [&](const string &sq) {
                    auto p = sq_pos(sq_index(sq), v.flip);
                    return sf::Vector2f(p.x + SQ / 2, p.y + SQ / 2);
                };
                board_press(v, c(a.substr(5, 2)));
                mouse = c(a.substr(7, 2));
                board_release(v, mouse);
            } else if (a.rfind("click:", 0) == 0) {
                auto comma = a.find(',');
                click_pos = mouse = {std::stof(a.substr(6, comma - 6)), std::stof(a.substr(comma + 1))};
                clicked = true;
            } else if (a == "quit") {
                win.close();
            } else {
                app.submit(a);
            }
        }
    }

    // ---------------------------------------------------------------- helpers
    void add_log(const string &s, sf::Color c) {
        std::size_t start = 0;
        while (start <= s.size()) {
            std::size_t nl = s.find('\n', start);
            string line = s.substr(start, nl == string::npos ? string::npos : nl - start);
            if (!line.empty() && (log.empty() || log.back().text != line)) log.push_back({line, c});
            if (nl == string::npos) break;
            start = nl + 1;
        }
        while (log.size() > 300) log.pop_front();
        log_scroll = 0;
        log_dirty = true;
    }

    void text(const string &s, float x, float y, unsigned size = 16, sf::Color c = TEXT, bool bold = false) {
        sf::Text t(U(s), ui, size);
        t.setPosition(x, y);
        t.setFillColor(c);
        if (bold) t.setStyle(sf::Text::Bold);
        win.draw(t);
    }

    float text_width(const string &s, unsigned size) {
        sf::Text t(U(s), ui, size);
        return t.getLocalBounds().width;
    }

    void rect(float x, float y, float w, float h, sf::Color c, sf::Color outline = sf::Color::Transparent) {
        sf::RectangleShape r({w, h});
        r.setPosition(x, y);
        r.setFillColor(c);
        if (outline.a) { r.setOutlineColor(outline); r.setOutlineThickness(1.f); }
        win.draw(r);
    }

    bool hit(float x, float y, float w, float h, sf::Vector2f p) const {
        return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h;
    }

    // Immediate-mode button: draws itself, returns true when clicked this frame.
    bool button(const string &label, float x, float y, float w, float h = 30.f, bool enabled = true,
                bool active = false) {
        bool over = enabled && hit(x, y, w, h, mouse);
        rect(x, y, w, h, !enabled ? BTN_OFF : active ? ACCENT : over ? BTN_HOVER : BTN);
        float tw = text_width(label, 15);
        text(label, x + (w - tw) / 2, y + (h - 20) / 2, 15, enabled ? TEXT : MUTED);
        return enabled && clicked && hit(x, y, w, h, click_pos);
    }

    void field(Field &f, float x, float y, float w, float h = 30.f) {
        bool focused = focus == &f;
        rect(x, y, w, h, sf::Color(28, 30, 34), focused ? ACCENT : sf::Color(80, 85, 95));
        if (clicked && hit(x, y, w, h, click_pos)) focus = &f;
        string s = to_utf8(f.text);
        if (s.empty() && !focused) text(f.placeholder, x + 8, y + 5, 15, MUTED);
        else {
            // show the tail if the text is too long
            sf::Text t(f.text, ui, 15);
            float tw = t.getLocalBounds().width;
            float off = std::max(0.f, tw - (w - 20));
            t.setPosition(x + 8 - off, y + 5);
            t.setFillColor(TEXT);
            sf::View old = win.getView();
            sf::View clip(sf::FloatRect(x, y, w, h));
            clip.setViewport(sf::FloatRect(x / WIN_W, y / WIN_H, w / WIN_W, h / WIN_H));
            win.setView(clip);
            win.draw(t);
            if (focused && (clock_.getElapsedTime().asMilliseconds() / 500) % 2 == 0)
                rect(x + 9 + tw - off, y + 6, 2, h - 12, TEXT);
            win.setView(old);
        }
    }

    sf::Clock clock_;

    string name_of(std::optional<std::uint64_t> pid) {
        if (!pid) return "Stockfish";
        if (app.st.pid && *pid == *app.st.pid) return app.st.username + " (you)";
        if (app.st.room.is_object()) {
            for (const auto &m : app.st.room.value("members", json::array())) {
                if (m.value("pid", std::uint64_t(-1)) == *pid) {
                    string n = m.value("username", string());
                    if (!n.empty()) return n;
                }
            }
        }
        return "player " + std::to_string(*pid);
    }

    // ---------------------------------------------------------------- board model
    struct View {
        chess::Board board{START_FEN};
        string last;
        bool flip = false;
        bool interactive = false;     // the user can drag pieces
        chess::Color mine = chess::Color::NONE;
        bool my_turn = false;
        string top_name, bottom_name, top_clock, bottom_clock;
        bool top_active = false, bottom_active = false;
        string banner;
    };

    bool local_view() const { return app.local.active || (!app.local.moves.empty() && !app.st.game); }

    View make_view() {
        View v;
        auto now = Clock::now();
        if (replay_mode && app.replay.loaded) {
            if (auto b = board_at(app.replay.start_fen, app.replay.moves, app.replay.ply)) v.board = *b;
            v.last = app.replay.ply ? app.replay.moves[app.replay.ply - 1] : "";
            // keep the orientation the player had during the game
            bool black_side = false;
            if (local_view()) black_side = !app.local.human_white;
            else if (app.st.pid) {
                const GameView *g = app.st.game ? &*app.st.game : app.st.last_finished ? &*app.st.last_finished : nullptr;
                black_side = g && g->black && *g->black == *app.st.pid;
            }
            v.flip = black_side != user_flip;
            v.top_name = "Black";
            v.bottom_name = "White";
            if (v.flip) std::swap(v.top_name, v.bottom_name);
            v.banner = "";
            return v;
        }
        if (local_view()) {
            const auto &l = app.local;
            v.board = l.board;
            v.last = l.moves.empty() ? "" : l.moves.back();
            v.mine = l.human_white ? chess::Color::WHITE : chess::Color::BLACK;
            v.my_turn = l.active && v.board.sideToMove() == v.mine && !l.req;
            v.interactive = l.active;
            v.flip = (!l.human_white) != user_flip;
            string you = (app.st.username.empty() ? string("You") : app.st.username);
            string ai = "Stockfish Lv " + std::to_string(l.level);
            bool white_bottom = !v.flip;
            v.bottom_name = white_bottom == l.human_white ? you : ai;
            v.top_name = white_bottom == l.human_white ? ai : you;
            bool wtm = v.board.sideToMove() == chess::Color::WHITE;
            v.bottom_active = l.active && wtm == white_bottom;
            v.top_active = l.active && !v.bottom_active;
            if (!l.active) {
                auto over = local_game_over(v.board);
                v.banner = over.first.empty() ? "Game stopped" : over.first + " (" + over.second + ")";
            }
            return v;
        }
        if (app.st.game) {
            const GameView &g = *app.st.game;
            v.board = g.board;
            v.last = g.last_move;
            Role r = app.st.my_role();
            if (r == Role::WHITE) v.mine = chess::Color::WHITE;
            if (r == Role::BLACK) v.mine = chess::Color::BLACK;
            v.interactive = v.mine != chess::Color::NONE && !g.finished();
            v.my_turn = app.st.my_turn();
            v.flip = (r == Role::BLACK) != user_flip;
            bool white_bottom = !v.flip;
            string wn = name_of(g.white), bn = name_of(g.black);
            string wc = g.minutes > 0 ? format_ms(app.st.remaining_ms(true, now)) : "--:--";
            string bc = g.minutes > 0 ? format_ms(app.st.remaining_ms(false, now)) : "--:--";
            v.bottom_name = white_bottom ? wn : bn;
            v.top_name = white_bottom ? bn : wn;
            v.bottom_clock = white_bottom ? wc : bc;
            v.top_clock = white_bottom ? bc : wc;
            bool running = !g.finished();
            v.bottom_active = running && g.white_turn() == white_bottom;
            v.top_active = running && !v.bottom_active;
            if (g.finished()) {
                string outcome = g.result.value("outcome", string());
                string reason = g.result.value("reason", string());
                v.banner = outcome + (reason.empty() ? "" : " (" + reason + ")");
            }
            return v;
        }
        v.flip = user_flip;
        v.top_name = "";
        v.bottom_name = "";
        return v;
    }

    sf::Vector2f sq_pos(int sq, bool flip) const {
        int f = sq % 8, r = sq / 8;
        int col = flip ? 7 - f : f, row = flip ? r : 7 - r;
        return {BX + col * SQ, BY + row * SQ};
    }

    int sq_at(sf::Vector2f p, bool flip) const {
        if (!hit(BX, BY, 8 * SQ, 8 * SQ, p)) return -1;
        int col = static_cast<int>((p.x - BX) / SQ), row = static_cast<int>((p.y - BY) / SQ);
        int f = flip ? 7 - col : col, r = flip ? row : 7 - row;
        return f + r * 8;
    }

    static int piece_at(const chess::Board &b, int sq) {
        return static_cast<int>(b.at(chess::Square(sq)).internal());  // 0..11, 12 = none
    }

    void draw_piece(int pc, float x, float y, float size = SQ) {
        static const char32_t glyph[6] = {U'♟', U'♞', U'♝', U'♜', U'♛', U'♚'};
        if (pc < 0 || pc >= 12) return;
        bool white = pc < 6;
        sf::Text t(sf::String(static_cast<sf::Uint32>(glyph[pc % 6])), pieces, static_cast<unsigned>(size * 0.82f));
        t.setFillColor(white ? sf::Color(250, 250, 250) : sf::Color(25, 25, 25));
        t.setOutlineColor(white ? sf::Color(30, 30, 30) : sf::Color(200, 200, 200));
        t.setOutlineThickness(white ? 1.6f : 0.8f);
        auto lb = t.getLocalBounds();
        t.setPosition(x + (size - lb.width) / 2 - lb.left, y + (size - lb.height) / 2 - lb.top);
        win.draw(t);
    }

    void draw_board(const View &v) {
        // player bars
        auto bar = [&](float y, const string &name, const string &clk, bool active) {
            rect(BX, y, 8 * SQ, 36, PANEL);
            if (active) rect(BX, y, 5, 36, ACCENT);
            text(name, BX + 14, y + 7, 18, TEXT, active);
            if (!clk.empty()) {
                float w = text_width(clk, 22);
                rect(BX + 8 * SQ - w - 24, y + 3, w + 18, 30, active ? sf::Color(230, 230, 230) : sf::Color(60, 64, 72));
                text(clk, BX + 8 * SQ - w - 15, y + 4, 22, active ? sf::Color(20, 20, 20) : TEXT, true);
            }
        };
        bar(BY - 44, v.top_name, v.top_clock, v.top_active);
        bar(BY + 8 * SQ + 8, v.bottom_name, v.bottom_clock, v.bottom_active);

        std::set<int> last_sq, pre_sq, hint_sq;
        if (v.last.size() >= 4) { last_sq.insert(sq_index(v.last.substr(0, 2))); last_sq.insert(sq_index(v.last.substr(2, 2))); }
        if (!replay_mode && !local_view() && app.st.premove && app.st.premove->size() >= 4) {
            pre_sq.insert(sq_index(app.st.premove->substr(0, 2)));
            pre_sq.insert(sq_index(app.st.premove->substr(2, 2)));
        }
        if (!replay_mode && app.hint_move.size() >= 4 && app.hint_fen == v.board.getFen()) {
            hint_sq.insert(sq_index(app.hint_move.substr(0, 2)));
            hint_sq.insert(sq_index(app.hint_move.substr(2, 2)));
        }
        int check_sq = v.board.inCheck() ? v.board.kingSq(v.board.sideToMove()).index() : -1;

        int from = dragging ? drag_from : selected;
        std::set<int> targets;
        if (from >= 0 && v.my_turn) {
            for (const auto &u : legal_ucis(v.board))
                if (sq_index(u.substr(0, 2)) == from) targets.insert(sq_index(u.substr(2, 2)));
        }

        for (int sq = 0; sq < 64; ++sq) {
            auto p = sq_pos(sq, v.flip);
            bool light = (sq % 8 + sq / 8) % 2 == 1;
            rect(p.x, p.y, SQ, SQ, light ? LIGHT : DARK);
            if (last_sq.count(sq)) rect(p.x, p.y, SQ, SQ, LAST_MOVE);
            if (hint_sq.count(sq)) rect(p.x, p.y, SQ, SQ, HINT);
            if (pre_sq.count(sq)) rect(p.x, p.y, SQ, SQ, PREMOVE);
            if (sq == check_sq) rect(p.x, p.y, SQ, SQ, CHECK);
            if (sq == from) rect(p.x, p.y, SQ, SQ, sf::Color(90, 140, 220, 120));
        }
        // coordinates
        for (int i = 0; i < 8; ++i) {
            int f = v.flip ? 7 - i : i, r = v.flip ? i : 7 - i;
            text(string(1, static_cast<char>('a' + f)), BX + i * SQ + SQ - 12, BY + 8 * SQ - 20, 13,
                 i % 2 ? DARK : LIGHT);
            text(string(1, static_cast<char>('1' + r)), BX + 3, BY + i * SQ + 2, 13, i % 2 ? LIGHT : DARK);
        }
        for (int sq = 0; sq < 64; ++sq) {
            if (dragging && sq == drag_from) continue;
            auto p = sq_pos(sq, v.flip);
            draw_piece(piece_at(v.board, sq), p.x, p.y);
        }
        for (int t : targets) {
            auto p = sq_pos(t, v.flip);
            sf::CircleShape c(piece_at(v.board, t) < 12 ? SQ * 0.45f : SQ * 0.15f);
            if (piece_at(v.board, t) < 12) {
                c.setFillColor(sf::Color::Transparent);
                c.setOutlineColor(DOT);
                c.setOutlineThickness(-6.f);
            } else {
                c.setFillColor(DOT);
            }
            c.setOrigin(c.getRadius(), c.getRadius());
            c.setPosition(p.x + SQ / 2, p.y + SQ / 2);
            win.draw(c);
        }
        if (dragging && drag_from >= 0) draw_piece(piece_at(v.board, drag_from), mouse.x - SQ / 2, mouse.y - SQ / 2);

        if (!v.banner.empty() && !replay_mode) {
            float w = std::max(320.f, text_width(v.banner, 24) + 60);
            float x = BX + (8 * SQ - w) / 2, y = BY + 4 * SQ - 50;
            rect(x, y, w, 100, sf::Color(20, 20, 24, 225), ACCENT);
            text("Game over", x + (w - text_width("Game over", 18)) / 2, y + 14, 18, MUTED);
            text(v.banner, x + (w - text_width(v.banner, 24)) / 2, y + 44, 24, TEXT, true);
        }
        if (replay_mode && app.replay.loaded) {
            string s = "Replay  " + std::to_string(app.replay.ply) + " / " + std::to_string(app.replay.moves.size());
            text(s, BX + 8 * SQ - text_width(s, 14) - 10, BY - 62, 14, ACCENT);
        }

        // promotion chooser
        if (!promo_to.empty()) {
            int to = sq_index(promo_to);
            auto p = sq_pos(to, v.flip);
            bool white = v.mine == chess::Color::WHITE;
            const char *opts = "qrbn";
            int base = white ? 0 : 6;
            int idx[4] = {4, 3, 2, 1};
            float y0 = p.y;
            float dy = (p.y < BY + 4 * SQ) ? SQ : -SQ;
            for (int i = 0; i < 4; ++i) {
                float y = y0 + dy * i;
                rect(p.x, y, SQ, SQ, sf::Color(245, 245, 245), ACCENT);
                draw_piece(base + idx[i], p.x, y);
                if (clicked && hit(p.x, y, SQ, SQ, click_pos)) {
                    app.submit("move " + promo_from + promo_to + opts[i]);
                    promo_from.clear();
                    promo_to.clear();
                    clicked = false;
                    break;
                }
            }
        }
    }

    // ---------------------------------------------------------------- board input
    void try_move(const View &v, int from, int to) {
        if (from < 0 || to < 0 || from == to) return;
        int pc = piece_at(v.board, from);
        bool pawn = pc == 0 || pc == 6;
        int to_rank = to / 8;
        string uci = sq_name(from) + sq_name(to);
        if (pawn && (to_rank == 7 || to_rank == 0)) {
            promo_from = sq_name(from);
            promo_to = sq_name(to);
            return;
        }
        app.submit("move " + uci);
    }

    bool own_piece(const View &v, int sq) const {
        int pc = piece_at(v.board, sq);
        if (pc >= 12) return false;
        return (pc < 6) == (v.mine == chess::Color::WHITE);
    }

    void board_press(const View &v, sf::Vector2f p) {
        if (!promo_to.empty()) return;
        int sq = sq_at(p, v.flip);
        if (sq < 0 || !v.interactive) return;
        if (own_piece(v, sq)) {
            drag_from = sq;
            dragging = true;
            return;
        }
        if (selected >= 0) {
            try_move(v, selected, sq);
            selected = -1;
        }
    }

    void board_release(const View &v, sf::Vector2f p) {
        if (!dragging) return;
        dragging = false;
        int to = sq_at(p, v.flip);
        if (to == drag_from) {
            selected = selected == drag_from ? -1 : drag_from;  // click to select, click again to clear
        } else if (to >= 0) {
            try_move(v, drag_from, to);
            selected = -1;
        }
        drag_from = -1;
    }

    // ---------------------------------------------------------------- right panel
    float section(const string &title, float y) {
        text(title, PX, y, 13, MUTED, true);
        return y + 22;
    }

    void panel_login(float y) {
        y = section("CONNECT TO SERVER", y);
        text("Host", PX, y + 5, 15, MUTED);
        field(f_host, PX + 60, y, 220);
        text("Port", PX + 296, y + 5, 15, MUTED);
        field(f_port, PX + 340, y, 90);
        y += 40;
        text("Name", PX, y + 5, 15, MUTED);
        field(f_name, PX + 60, y, 220);
        bool can = !to_utf8(f_name.text).empty();
        if (button(app.net.connected() ? "Log in" : "Connect & log in", PX + 296, y, 196, 30, can)) {
            string name = to_utf8(f_name.text);
            if (!app.net.connected()) {
                app.st.username = name;
                app.submit("connect " + to_utf8(f_host.text) + " " + to_utf8(f_port.text));
            } else {
                app.submit("login " + name);
            }
        }
        y += 44;
        if (app.want_connected && !app.net.connected() && app.next_reconnect != Clock::time_point{})
            text("Connection lost, reconnecting (attempt " + std::to_string(app.reconnect_attempt + 1) + ")...",
                 PX, y, 14, sf::Color(230, 180, 80));
        y += 30;
        panel_ai(y);
    }

    float panel_ai(float y) {
        bool server = app.net.connected() && app.st.pid && !local_view();
        y = section(server ? "PLAY AGAINST STOCKFISH (ON SERVER)" : "PLAY AGAINST STOCKFISH (OFFLINE)", y);
        text("Lv", PX, y + 5, 15, MUTED);
        if (button("-", PX + 26, y, 26)) ai_level = std::max(1, ai_level - 1);
        text(std::to_string(ai_level), PX + 60, y + 4, 17);
        if (button("+", PX + 76, y, 26)) ai_level = std::min(8, ai_level + 1);
        if (server) {
            static const char *colors[] = {"white", "black", "random"};
            static const int mins[] = {0, 1, 3, 5, 10};
            if (button(colors[ai_color], PX + 110, y, 76)) ai_color = (ai_color + 1) % 3;
            if (button(ai_assisted ? "assisted" : "challenge", PX + 192, y, 94)) ai_assisted = !ai_assisted;
            if (button(ai_minutes ? std::to_string(ai_minutes) + " min" : "no clock", PX + 292, y, 84)) {
                int i = 0;
                while (mins[i] != ai_minutes) ++i;
                ai_minutes = mins[(i + 1) % 5];
            }
            if (button("Start", PX + 382, y, 110)) {
                replay_mode = false;
                app.analysis.clear();
                app.submit("train " + std::to_string(ai_level) + " " + colors[ai_color] + " " +
                           (ai_assisted ? "assisted" : "challenge") + " " + std::to_string(ai_minutes));
            }
            return y + 44;
        }
        if (button(ai_black ? "black" : "white", PX + 110, y, 76)) ai_black = !ai_black;
        if (button(app.local.active ? "New game" : "Start", PX + 192, y, 94)) {
            replay_mode = false;
            app.analysis.clear();
            app.submit("ai " + std::to_string(ai_level) + (ai_black ? " black" : " white"));
        }
        if (app.local.active) {
            if (button(app.hint_pending() ? "Thinking..." : "Hint", PX + 292, y, 84, 30, !app.hint_pending()))
                app.submit("hint");
            if (button("Stop", PX + 382, y, 110)) app.submit("ai off");
        }
        return y + 44;
    }

    void panel_lobby(float y) {
        text("Logged in as " + app.st.username + "  (pid " + std::to_string(*app.st.pid) + ")", PX, y, 15);
        if (button("Log out", PX + PW - 90, y - 4, 90, 26)) app.submit("logout");
        y += 30;
        y = section("ROOMS", y);
        if (button("Refresh", PX + PW - 90, y - 26, 90, 24)) app.submit("rooms");
        int shown = 0;
        for (const auto &r : app.st.rooms) {
            if (shown == 3) break;
            std::uint64_t rid = r.value("rid", std::uint64_t(0));
            bool priv = r.value("is_private", false);
            string line = "#" + std::to_string(rid) + "  " + r.value("name", string()) + "  " +
                          r.value("mode", string()) + "  " + r.value("player_count", json(0)).dump() + "/2 seated, " +
                          r.value("member_count", json(0)).dump() + " in room" + (priv ? "  [private]" : "");
            rect(PX, y, PW, 32, PANEL);
            text(line, PX + 8, y + 6, 14);
            if (priv) {
                if (button("Request", PX + PW - 84, y + 2, 80, 28)) app.submit("request " + std::to_string(rid));
            } else if (button("Join", PX + PW - 84, y + 2, 80, 28)) {
                app.submit("join " + std::to_string(rid));
            }
            y += 36;
            ++shown;
        }
        if (app.st.rooms.empty()) { text("No rooms yet. Create one below.", PX, y, 14, MUTED); y += 26; }
        y += 6;
        y = section("CREATE ROOM", y);
        field(f_room, PX, y, 150);
        if (button(std::to_string(room_minutes) + " min", PX + 158, y, 70)) {
            static const int mins[] = {1, 3, 5, 10};
            int i = 0;
            while (mins[i] != room_minutes) ++i;
            room_minutes = mins[(i + 1) % 4];
        }
        if (button(modes[room_mode], PX + 236, y, 90)) room_mode = (room_mode + 1) % 4;
        if (button(room_private ? "private" : "public", PX + 334, y, 70)) room_private = !room_private;
        if (button("Create", PX + 412, y, 80)) {
            string name = to_utf8(f_room.text);
            if (name.empty()) name = app.st.username + "'s room";
            std::replace(name.begin(), name.end(), ' ', '_');
            app.submit("create " + name + " " + std::to_string(room_minutes) + " " + modes[room_mode] + " 0 " +
                       (room_private ? "1" : "0"));
        }
        y += 44;
        y = section("QUICK MATCH", y);
        if (button(std::to_string(mm_minutes) + " min", PX, y, 70, 30, !app.st.in_matchmaking)) {
            static const int mins[] = {1, 3, 5, 10};
            int i = 0;
            while (mins[i] != mm_minutes) ++i;
            mm_minutes = mins[(i + 1) % 4];
        }
        if (!app.st.in_matchmaking) {
            if (button("Find opponent", PX + 78, y, 140)) app.submit("quick " + std::to_string(mm_minutes));
        } else {
            text("Searching...", PX + 84, y + 5, 15, ACCENT);
            if (button("Cancel", PX + 196, y, 80)) app.submit("cancelmm");
        }
        y += 44;
        y = panel_players(y);
        y = panel_ai(y);
        panel_finished(y);
    }

    // Other online players from list_players; room games can be watched from here.
    float panel_players(float y) {
        y = section("ONLINE PLAYERS", y);
        if (button("Refresh", PX + PW - 90, y - 26, 90, 24)) app.submit("players");
        std::vector<const json *> others;
        for (const auto &p : app.st.players)
            if (!app.st.pid || p.value("pid", std::uint64_t(0)) != *app.st.pid) others.push_back(&p);
        std::stable_sort(others.begin(), others.end(), [](const json *a, const json *b) {
            return a->value("spectatable", false) > b->value("spectatable", false);
        });
        int shown = 0;
        for (const json *p : others) {
            if (shown == 3) break;
            std::uint64_t ppid = p->value("pid", std::uint64_t(0));
            rect(PX, y, PW, 32, PANEL);
            text("#" + std::to_string(ppid) + "  " + p->value("username", string()) + "  " + p->value("status", string()),
                 PX + 8, y + 6, 14);
            if (p->value("spectatable", false)) {
                bool priv = p->value("requires_approval", false);
                if (button(priv ? "Ask to watch" : "Watch", PX + PW - 114, y + 2, 110, 28))
                    app.submit("spectate " + std::to_string(ppid));
            }
            y += 36;
            ++shown;
        }
        if (others.empty()) { text("No other players online.", PX, y, 14, MUTED); y += 26; }
        else if (others.size() > 3) { text("+" + std::to_string(others.size() - 3) + " more (/players)", PX, y, 13, MUTED); y += 22; }
        return y + 6;
    }

    // Rematch / replay / analysis after a game ended (also offline games).
    float panel_finished(float y) {
        bool have_finished = app.st.last_finished || (app.st.game && app.st.game->finished()) ||
                             (!app.local.active && !app.local.moves.empty());
        if (!have_finished && !app.replay.loaded) return y;
        y = section("AFTER THE GAME", y);
        float x = PX;
        if (!replay_mode) {
            if (button("Replay", x, y, 90)) {
                app.load_replay();
                if (app.replay.loaded) { replay_mode = true; app.replay.ply = 0; }
            }
        } else {
            if (button("|<", x, y, 40)) app.replay.ply = 0;
            if (button("<", x + 44, y, 40)) app.replay.ply = app.replay.ply ? app.replay.ply - 1 : 0;
            if (button(">", x + 88, y, 40)) app.replay.ply = std::min(app.replay.ply + 1, app.replay.moves.size());
            if (button(">|", x + 132, y, 40)) app.replay.ply = app.replay.moves.size();
            if (button("Exit", x + 176, y, 60)) replay_mode = false;
            x += 150;
        }
        x += 96;
        if (button(app.analyzer.active() ? "Analyzing " + std::to_string(app.analyzer.progress()) + "/" +
                                               std::to_string(app.analyzer.total())
                                         : "Analyze",
                   x, y, 150, 30, !app.analyzer.active()))
            app.submit("analyze 10");
        if (app.analyzer.active())
            text(app.server_analysis ? "by server" : "local engine", x + 4, y + 32, 12, MUTED);
        x += 158;
        bool direct = app.st.last_finished && !app.st.last_finished->rid && !app.st.rid &&
                      app.st.last_finished->training.is_null();
        if (direct && app.net.connected() && !(app.st.game && !app.st.game->finished())) {
            if (button("Rematch", x, y, 90)) app.submit("rematch");
        }
        y += 40;
        if (rematch_from_gid) {
            text(rematch_from_name + " wants a rematch", PX, y + 5, 15, ACCENT);
            if (button("Accept", PX + 280, y, 90)) { app.submit("rematch yes"); rematch_from_gid.reset(); }
            if (button("Decline", PX + 376, y, 90)) { app.submit("rematch no"); rematch_from_gid.reset(); }
            y += 40;
        }
        if (replay_mode && !app.analysis.empty() && app.replay.ply > 0 && app.replay.ply <= app.analysis.size()) {
            const auto &m = app.analysis[app.replay.ply - 1];
            char ev[32];
            std::snprintf(ev, sizeof ev, "%+.2f", m.eval_after / 100.0);
            string s = std::to_string((m.ply + 1) / 2) + (m.ply % 2 ? ". " : "... ") + m.san + "   eval " + ev;
            if (!m.label.empty()) s += "   " + m.label + " (best " + m.best + ")";
            text(s, PX, y, 15, m.label.empty() ? TEXT : sf::Color(240, 150, 90));
            y += 26;
        }
        return y;
    }

    float panel_game(float y) {
        const GameView &g = *app.st.game;
        Role r = app.st.my_role();
        string who = r == Role::WHITE ? "You play white" : r == Role::BLACK ? "You play black" : "Spectating";
        string turn = g.finished() ? "finished" : (g.white_turn() ? "white to move" : "black to move");
        bool training = g.training.is_object();
        bool assisted = training && g.training.value("mode", string()) == "assisted";
        string title = "GAME #" + std::to_string(g.gid);
        if (training)
            title += "  vs STOCKFISH ON SERVER  ·  " + g.training.value("mode", string()) + "  ·  skill " +
                     g.training.value("difficulty", json(0)).dump();
        y = section(title, y);
        text(who + "   ·   " + turn + "   ·   rev " + std::to_string(g.revision), PX, y, 15);
        y += 28;
        bool playing = (r == Role::WHITE || r == Role::BLACK) && !g.finished();
        if (playing) {
            float x = PX;
            if (button("Resign", x, y, 90)) app.submit("resign");
            x += 96;
            if (training) {
                bool can = assisted && app.st.my_turn();
                if (button(app.hint_pending() ? "Thinking..." : "Hint", x, y, 90, 30, can && !app.hint_pending()))
                    app.submit("hint");
                x += 96;
                if (button(app.eval_pending() ? "Thinking..." : "Evaluate", x, y, 100, 30, can && !app.eval_pending()))
                    app.submit("eval");
                x += 106;
                if (button("Undo", x, y, 80, 30, assisted)) app.submit("undo");
                x += 86;
                if (button("Flip", x, y, 60)) user_flip = !user_flip;
                y += 38;
                if (!assisted) text("Challenge mode: no hints, evaluation or undo", PX, y, 14, MUTED);
                else if (!app.eval_text.empty()) text("Evaluation (white's view): " + app.eval_text, PX, y, 14, ACCENT);
                else if (!app.st.my_turn()) text("Stockfish is thinking...", PX, y, 14, MUTED);
                y += 24;
                return y;
            }
            bool offered = !g.draw_offer.is_null();
            bool offered_by_me = offered && app.st.pid && g.draw_offer.is_number() &&
                                 g.draw_offer.get<std::uint64_t>() == *app.st.pid;
            if (offered && !offered_by_me) {
                if (button("Accept draw", x, y, 110)) app.submit("accept");
                if (button("Decline", x + 116, y, 80)) app.submit("decline");
                x += 202;
            } else {
                if (button(offered_by_me ? "Draw offered" : "Offer draw", x, y, 110, 30, !offered)) app.submit("draw");
                x += 116;
            }
            if (button("Flip", x, y, 60)) user_flip = !user_flip;
            y += 38;
            if (app.st.premove)
                text("Premove queued: " + *app.st.premove + "   (right click to cancel)", PX, y, 14, PREMOVE);
            else if (!app.st.my_turn())
                text("Opponent's turn - you can drag a premove", PX, y, 14, MUTED);
            y += 24;
        } else {
            if (button("Flip", PX, y, 60)) user_flip = !user_flip;
            y += 40;
        }
        return y;
    }

    void panel_room(float y) {
        const json &rm = app.st.room;
        if (!rm.is_object()) {
            text("Loading room...", PX, y, 15, MUTED);
            return;
        }
        std::uint64_t owner = rm.value("owner", std::uint64_t(-1));
        bool i_own = app.st.pid && owner == *app.st.pid;
        string mode = rm.value("mode", string());
        string title = "ROOM #" + rm.value("rid", json()).dump() + "  " + rm.value("name", string()) + "  ·  " + mode +
                       "  ·  " + rm.value("settings", json::object()).value("minutes", json()).dump() + " min" +
                       (rm.value("is_private", false) ? "  ·  private" : "");
        y = section(title, y);
        if (button("Leave room", PX + PW - 100, y - 26, 100, 24)) {
            replay_mode = false;
            app.submit("leave");
        }

        // seats
        std::set<std::uint64_t> seated;
        bool me_seated = false, me_ready = false;
        int nseats = 0;
        for (const auto &p : rm.value("players", json::array())) {
            std::uint64_t pid = p.value("pid", std::uint64_t(0));
            bool ready = p.value("ready", false);
            seated.insert(pid);
            if (app.st.pid && pid == *app.st.pid) { me_seated = true; me_ready = ready; }
            rect(PX, y, PW / 2 - 4, 30, PANEL);
            text(name_of(pid) + (pid == owner ? "  (owner)" : ""), PX + 8, y + 5, 15);
            text(ready ? "READY" : "not ready", PX + PW / 2 - 80, y + 6, 13, ready ? sf::Color(120, 200, 120) : MUTED);
            y += 34;
            ++nseats;
        }
        for (; nseats < 2; ++nseats) {
            rect(PX, y, PW / 2 - 4, 30, PANEL);
            text("empty seat", PX + 8, y + 5, 15, MUTED);
            y += 34;
        }
        // spectators
        float sy = y - 68;
        text("Spectators", PX + PW / 2 + 8, sy, 13, MUTED);
        sy += 18;
        string specs;
        for (const auto &m : rm.value("members", json::array())) {
            std::uint64_t pid = m.value("pid", std::uint64_t(0));
            if (seated.count(pid)) continue;
            specs += (specs.empty() ? "" : ", ") + name_of(pid) + (m.value("online", true) ? "" : " (offline)");
        }
        text(specs.empty() ? "-" : specs, PX + PW / 2 + 8, sy, 14);

        bool game_on = app.st.game && !app.st.game->finished();
        if (!game_on) {
            float x = PX;
            bool queue_mode = mode == "arena" || mode == "rotation";
            if (queue_mode) {
                std::uint64_t me = app.st.pid.value_or(std::uint64_t(-1));
                bool queued = false;
                for (const auto &q : rm.value("waiting_queue", json::array()))
                    if (q.is_number() && q.get<std::uint64_t>() == me) queued = true;
                if (!me_seated) {
                    if (button(queued ? "Leave queue" : "Join queue", x, y, 110)) app.submit(queued ? "unqueue" : "queue");
                    x += 116;
                }
            } else if (mode != "manual" || i_own) {
                if (button(me_seated ? "Leave seat" : "Take seat", x, y, 110)) app.submit(me_seated ? "unseat" : "seat");
                x += 116;
            }
            if (me_seated && button(me_ready ? "Not ready" : "Ready", x, y, 100, 30, true, !me_ready))
                app.submit(me_ready ? "ready 0" : "ready 1");
            if (i_own && mode != "arena") {
                // casual -> manual -> rotation; arena is permanent (server rule), so it asks first
                static const std::map<string, string> next_mode{
                    {"casual", "manual"}, {"manual", "rotation"}, {"rotation", "casual"}};
                auto it = next_mode.find(mode);
                if (it != next_mode.end() && button("Mode: " + it->second, PX + PW - 230, y, 120))
                    app.submit("mode " + it->second);
                if (button(arena_confirm ? "Confirm arena?" : "Make arena", PX + PW - 104, y, 104, 30, true,
                           arena_confirm)) {
                    if (arena_confirm) app.submit("mode arena");
                    arena_confirm = !arena_confirm;
                }
            }
            y += 40;
        }
        if (i_own && !join_requests.empty()) {
            y = section("JOIN REQUESTS", y);
            for (std::size_t i = 0; i < join_requests.size() && i < 3; ++i) {
                auto [pid, name] = join_requests[i];
                text(name + " (pid " + std::to_string(pid) + ")", PX, y + 5, 15);
                if (button("Approve", PX + 260, y, 100)) app.submit("approve " + std::to_string(pid));
                if (button("Reject", PX + 366, y, 100)) app.submit("reject " + std::to_string(pid));
                y += 36;
            }
        }
        if (app.st.game) y = panel_game(y);
        panel_finished(y);
    }

    void draw_panel() {
        float y = 52;
        bool logged_in = app.net.connected() && app.st.pid;
        if (local_view() && !app.st.game && !app.st.rid) {
            y = section("OFFLINE GAME", y);
            text(app.local.active ? (app.local.req ? "Stockfish is thinking..." : "Your move")
                                  : "Game over",
                 PX, y, 15);
            if (button("Flip", PX + PW - 160, y - 4, 70)) user_flip = !user_flip;
            if (button("Back", PX + PW - 84, y - 4, 84)) {
                app.submit("ai off");
                app.local = LocalGame{};
                replay_mode = false;
            }
            y += 36;
            y = panel_ai(y);
            panel_finished(y);
        } else if (!logged_in) {
            panel_login(y);
        } else if (app.st.rid) {
            panel_room(y);
        } else if (app.st.game && !app.st.game->finished()) {
            y = panel_game(y);
        } else {
            panel_lobby(y);
        }
    }

    void draw_log() {
        rect(PX, LOG_Y, PW, LOG_H, sf::Color(26, 28, 32), sf::Color(60, 64, 72));
        const float lh = 19.f;
        int rows = static_cast<int>((LOG_H - 10) / lh);
        // wrap lines to the box width
        const float max_w = PW - 20;
        if (log_dirty) wrapped.clear();
        for (const auto &l : log_dirty ? log : std::deque<LogLine>{}) {
            // greedy wrap at spaces, falling back to a hard break for long words / CJK text
            sf::String s = U(l.text);
            std::size_t start = 0;
            while (start < s.getSize()) {
                std::size_t end = start, last_space = sf::String::InvalidPos;
                while (end < s.getSize()) {
                    sf::Text t(s.substring(start, end - start + 1), ui, 14);
                    if (t.getLocalBounds().width > max_w) break;
                    if (s[end] == ' ') last_space = end;
                    ++end;
                }
                if (end < s.getSize() && last_space != sf::String::InvalidPos && last_space > start) end = last_space + 1;
                if (end == start) end = start + 1;
                wrapped.push_back({to_utf8(s.substring(start, end - start)), l.color});
                start = end;
            }
        }
        log_dirty = false;
        int total = static_cast<int>(wrapped.size());
        log_scroll = std::clamp(log_scroll, 0, std::max(0, total - rows));
        int start = std::max(0, total - rows - log_scroll);
        for (int i = 0; i < rows && start + i < total; ++i)
            text(wrapped[start + i].text, PX + 8, LOG_Y + 5 + i * lh, 14, wrapped[start + i].color);
        field(f_input, PX, INPUT_Y, PW - 80);
        if (button("Send", PX + PW - 74, INPUT_Y, 74)) submit_input();
    }

    void submit_input() {
        string s = to_utf8(f_input.text);
        f_input.text.clear();
        if (s.empty()) return;
        if (s[0] == '/') app.submit(s.substr(1));
        else if (app.st.rid) app.submit("chat " + s);
        else app.submit(s);
    }

    void draw_top() {
        text("NetChess Arena", BX, 10, 22, TEXT, true);
        string status;
        if (app.net.connected()) status = "online  " + app.opt.host + ":" + std::to_string(app.opt.port);
        else if (app.want_connected) status = "reconnecting...";
        else status = "offline";
        sf::Color c = app.net.connected() ? sf::Color(120, 200, 120) : sf::Color(230, 180, 80);
        text(status, PX + PW - text_width(status, 14), 16, 14, c);
        if (!app.eval_text.empty() && app.live_eval) text("eval " + app.eval_text, PX, 16, 14, MUTED);
    }

    void on_message(const json &m) {
        string type = m.value("type", string());
        auto who = [&]() { return m.value("username", string("someone")); };
        sf::Color info(170, 190, 220);
        if (type == "player_joined") add_log(who() + " joined the room", info);
        else if (type == "player_left") add_log(name_of(m.value("pid", std::uint64_t(0))) + " left the room", info);
        else if (type == "join_request") add_log(who() + " asks to join (approve below)", ACCENT);
        else if (type == "join_request_approved") add_log("your join request was approved", info);
        else if (type == "join_request_rejected") add_log("your join request was rejected", sf::Color(240, 130, 110));
        else if (type == "owner_changed") add_log("room owner changed", info);
        else if (type == "rematch_request") add_log(who() + " wants a rematch", ACCENT);
        else if (type == "daily_arena_result") add_log("daily arena result: " + m.dump(), info);

        if (type == "join_request") {
            join_requests.push_back({m.value("pid", std::uint64_t(0)), m.value("username", string())});
        } else if (type == "get_pending_requests" && m.value("success", false)) {
            join_requests.clear();
            for (const auto &r : m.value("requests", json::array()))
                join_requests.push_back({r.value("pid", std::uint64_t(0)), r.value("username", string())});
        } else if ((type == "approve_join_request" || type == "reject_join_request") && m.value("success", false)) {
            app.submit("pending");
        } else if (type == "join_request_cancelled") {
            app.submit("pending");
        } else if (type == "rematch_request") {
            rematch_from_gid = m.value("gid", std::uint64_t(0));
            rematch_from_name = m.value("username", string("opponent"));
        } else if (type == "rematch_cancelled" || type == "rematch_rejected") {
            rematch_from_gid.reset();
        } else if (type == "game_started") {
            rematch_from_gid.reset();
            replay_mode = false;
            app.analysis.clear();
            app.hint_move.clear();
            app.local = LocalGame{};
            selected = drag_from = -1;
            dragging = false;
        } else if (type == "leave_room" && m.value("success", false)) {
            join_requests.clear();
            app.submit("players");
        } else if ((type == "guest_login" || type == "resume") && m.value("success", false)) {
            app.submit("rooms");
            app.submit("players");
        } else if ((type == "create_room" || type == "join_room") && m.value("success", false)) {
            app.local = LocalGame{};
            replay_mode = false;
        }
    }
};

int Gui::run() {
    win.create(sf::VideoMode(WIN_W, WIN_H), "NetChess Arena", sf::Style::Titlebar | sf::Style::Close);
    win.setFramerateLimit(60);

    const char *ui_fonts[] = {"/mnt/c/Windows/Fonts/msjh.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"};
    bool ok = false;
    for (const char *f : ui_fonts) if ((ok = ui.loadFromFile(f))) break;
    if (!ok || !pieces.loadFromFile("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")) {
        std::cerr << "cannot load fonts (need fonts-dejavu-core)\n";
        return 1;
    }

    f_host.text = U(app.opt.host);
    f_port.text = U(std::to_string(app.opt.port));
    f_port.numeric = true;
    f_name.text = U(app.opt.name);
    f_name.placeholder = "your name";
    f_room.placeholder = "room name";
    f_input.placeholder = "chat in room, or /command  (e.g. /help)";
    f_input.max_len = 1000;

    app.opt.show_board = false;  // the GUI draws the board itself
    app.sink = [this](const string &s, bool is_note) {
        // Raw event dumps from the text client are replaced by friendlier lines (on_message).
        static const char *raw[] = {"player_joined {", "player_left {", "join_request {", "owner_changed {",
                                    "rematch_request {", "join_request_approved {", "join_request_rejected {",
                                    "daily_arena_result {", "get_pending_requests {", "room "};
        for (const char *r : raw) if (s.rfind(r, 0) == 0) return;
        sf::Color c = is_note ? MUTED : TEXT;
        if (s.rfind("[chat]", 0) == 0) c = sf::Color(140, 200, 255);
        else if (s.find("failed") != string::npos || s.find("rejected") != string::npos) c = sf::Color(240, 130, 110);
        else if (s.rfind("game started", 0) == 0 || s.rfind("hint", 0) == 0) c = sf::Color(150, 220, 150);
        else if (s.find(" over: ") != string::npos) c = sf::Color(240, 200, 120);
        add_log(s, c);
    };
    app.on_message = [this](const json &m) { on_message(m); };
    add_log("Welcome to NetChess Arena. Enter a name and connect, or play Stockfish offline.", TEXT);
    add_log("Drag pieces to move. Drag during the opponent's turn to set a premove.", MUTED);
    app.start();

    while (win.isOpen()) {
        clicked = false;
        View v = make_view();
        sf::Event e;
        while (win.pollEvent(e)) {
            switch (e.type) {
            case sf::Event::Closed:
                win.close();
                break;
            case sf::Event::MouseMoved:
                mouse = {static_cast<float>(e.mouseMove.x), static_cast<float>(e.mouseMove.y)};
                break;
            case sf::Event::MouseButtonPressed: {
                sf::Vector2f p(static_cast<float>(e.mouseButton.x), static_cast<float>(e.mouseButton.y));
                if (e.mouseButton.button == sf::Mouse::Left) {
                    focus = nullptr;
                    board_press(v, p);
                } else if (e.mouseButton.button == sf::Mouse::Right) {
                    selected = -1;
                    promo_from.clear();
                    promo_to.clear();
                    if (app.st.premove) app.submit("premove off");
                }
                break;
            }
            case sf::Event::MouseButtonReleased:
                if (e.mouseButton.button == sf::Mouse::Left) {
                    sf::Vector2f p(static_cast<float>(e.mouseButton.x), static_cast<float>(e.mouseButton.y));
                    board_release(v, p);
                    clicked = true;
                    click_pos = p;
                }
                break;
            case sf::Event::MouseWheelScrolled:
                if (hit(PX, LOG_Y, PW, LOG_H, mouse)) log_scroll += e.mouseWheelScroll.delta > 0 ? 3 : -3;
                break;
            case sf::Event::TextEntered:
                if (focus && e.text.unicode >= 32 && e.text.unicode != 127) {
                    if (focus->numeric && (e.text.unicode < '0' || e.text.unicode > '9')) break;
                    if (focus->text.getSize() < focus->max_len) focus->text += e.text.unicode;
                }
                break;
            case sf::Event::KeyPressed:
                if (e.key.code == sf::Keyboard::BackSpace && focus && !focus->text.isEmpty())
                    focus->text.erase(focus->text.getSize() - 1);
                else if (e.key.code == sf::Keyboard::Enter && focus == &f_input)
                    submit_input();
                else if (e.key.code == sf::Keyboard::Escape) {
                    focus = nullptr;
                    selected = -1;
                }
                else if (!focus && replay_mode && e.key.code == sf::Keyboard::Left)
                    app.replay.ply = app.replay.ply ? app.replay.ply - 1 : 0;
                else if (!focus && replay_mode && e.key.code == sf::Keyboard::Right)
                    app.replay.ply = std::min(app.replay.ply + 1, app.replay.moves.size());
                break;
            default:
                break;
            }
        }
        run_timed(v);
        if (!app.step(0)) win.close();

        v = make_view();
        if (!v.interactive) { dragging = false; drag_from = -1; selected = -1; }
        win.clear(BG);
        draw_top();
        draw_board(v);
        draw_panel();
        draw_log();
        win.display();
    }
    app.shutdown();
    return 0;
}

void usage(const char *argv0) {
    std::cerr << "usage: " << argv0 << " [--host H] [--port P] [--name NAME] [--engine PATH] [--no-engine] [--offline]\n";
}

}  // namespace

int main(int argc, char **argv) {
    Options o;
    std::vector<std::pair<int, string>> timed;
    o.offline = true;  // connect from the login panel unless --name is given
    for (int i = 1; i < argc; ++i) {
        string a = argv[i];
        auto next = [&]() -> string {
            if (i + 1 >= argc) { usage(argv[0]); std::exit(2); }
            return argv[++i];
        };
        if (a == "--host") o.host = next();
        else if (a == "--port") o.port = static_cast<std::uint16_t>(std::stoi(next()));
        else if (a == "--name") { o.name = next(); o.offline = false; }
        else if (a == "--engine") o.engine_path = next();
        else if (a == "--no-engine") o.use_engine = false;
        else if (a == "--offline") o.offline = true;
        else if (a == "--at") {
            int ms = std::stoi(next());
            timed.push_back({ms, next()});
        }
        else { usage(argv[0]); return 2; }
    }
    Gui gui(o);
    std::stable_sort(timed.begin(), timed.end(),
                     [](const auto &x, const auto &y) { return x.first < y.first; });
    gui.timed = timed;
    return gui.run();
}
