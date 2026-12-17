#include "window.hpp"
#include <QApplication>
#include <QDir>
#include <QTest>
#include <QMessageBox>
#include <QMenu>
#include <iostream>
#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <stdexcept>
using namespace arena;
#define CHECK(x)                                                                                           \
    do {                                                                                                   \
        if (!(x))                                                                                          \
            throw std::runtime_error("line " + std::to_string(__LINE__) + ": " + #x);                      \
    } while (false)
template <class T> T *item(Window &w, const char *key) {
    auto *result = w.findChild<T *>(key);
    CHECK(result);
    return result;
}
template <class F> void waitFor(F fn, int line) {
    for (int i = 0; i < 650; ++i) {
        if (fn())
            return;
        QTest::qWait(15);
    }
    throw std::runtime_error("Timeout on line " + std::to_string(line));
}
#define WAIT(x) waitFor([&] { return (x); }, __LINE__)
void button(Window &w, const char *key) {
    auto b = item<QPushButton>(w, key);
    if (!b->isEnabled() || !b->isVisible())
        throw std::runtime_error(std::string("Inactive control ") + key);
    QTest::mouseClick(b, Qt::LeftButton);
}
void drag(Window &w, std::string u) {
    auto board = static_cast<BoardWidget *>(item<QWidget>(w, "chessBoard"));
    auto a = board->squareCenter(u.substr(0, 2)), b = board->squareCenter(u.substr(2, 2));
    QTest::mousePress(board, Qt::LeftButton, Qt::NoModifier, a);
    QTest::mouseMove(board, b);
    QTest::mouseRelease(board, Qt::LeftButton, Qt::NoModifier, b);
}
void capture(Window &w, QString file) {
    auto dir = qEnvironmentVariable("ARENA_SCREENSHOTS");
    if (dir.isEmpty())
        return;
    QTest::qWait(90);
    CHECK(w.grab().save(QDir(dir).filePath(file + ".png")));
}
struct Mock : Endpoint {
    std::deque<json> sent;
    void open(std::string, int, json req) override {
        sent.push_back(req);
    }
    void poll() override {}
    bool post(json j) override {
        sent.push_back(std::move(j));
        return true;
    }
    void reset() override {
        sent.clear();
    }
};
json position() {
    return {{"type", "game_state"},  {"white", 0},         {"black", 1},
            {"rid", nullptr},        {"gid", 0},           {"settings", {{"minutes", 3}, {"rated", false}}},
            {"fen", ncc::START_FEN}, {"white_turn", true}, {"white_time", 180000},
            {"black_time", 180000},  {"revision", 0},      {"training", nullptr},
            {"draw_offer", nullptr}, {"result", nullptr}};
}
void mock() {
    Mock ep;
    Window w(ep);
    w.resize(1190, 810);
    w.show();
    QTest::qWait(50);
    capture(w, "login");
    CHECK(item<QLineEdit>(w, "password")->echoMode() == QLineEdit::Password);
    item<QLineEdit>(w, "username")->setText("Observer");
    button(w, "guest");
    ep.receive({{"type", "guest_login"}, {"success", true}, {"pid", 2}});
    ep.receive({{"type", "get_session_state"},
                {"registered", false},
                {"username", "Observer"},
                {"pid", 2},
                {"room", nullptr},
                {"game", nullptr},
                {"queued", false}});
    auto g = position();
    ep.receive(g);
    ep.sent.clear();
    drag(w, "e2e4");
    CHECK(ep.sent.empty());
    button(w, "branch");
    drag(w, "e2e4");
    CHECK(w.model().study && w.model().study->cursor == 1);
    CHECK(ep.sent.empty());
    button(w, "studyUndo");
    CHECK(w.model().study->cursor == 0);
    button(w, "studyRedo");
    auto b = chess::Board{};
    ncc::apply_uci(b, "d2d4");
    g["fen"] = b.getFen();
    g["revision"] = 1;
    ep.receive(g);
    CHECK(w.model().study && w.model().study->cursor == 1);
    CHECK(w.model().board().getFen() != b.getFen());
    button(w, "back");
    CHECK(w.model().board().getFen() == b.getFen());
    for (auto &s : ep.sent)
        CHECK(s["type"] != "make_move");
    ep.receive({{"type", "force_logout"}});
    CHECK(!w.model().state.pid);
    ep.receive({{"type", "guest_login"}, {"success", true}, {"pid", 1}});
    ep.receive(position());
    ep.sent.clear();
    drag(w, "e7e5");
    CHECK(w.model().state.premove);
    CHECK(ep.sent.empty());
    auto board = static_cast<BoardWidget *>(item<QWidget>(w, "chessBoard"));
    QTest::mouseClick(board, Qt::RightButton);
    CHECK(!w.model().state.premove);
    drag(w, "e7e5");
    ep.receive(g);
    CHECK(ep.sent.back()["type"] == "make_move");
    CHECK(ep.sent.back()["revision"] == 1);
    CHECK(ep.sent.back()["uci"] == "e7e5");
    ep.receive(position());
    CHECK(w.model().state.game->revision == 1);
    BoardWidget promoted;
    promoted.resize(480, 480);
    promoted.display(chess::Board("7k/P7/8/8/8/8/8/K7 w - - 0 1"), 0, false, "");
    std::string move;
    promoted.played = [&](std::string s) { move = s; };
    promoted.show();
    QTest::mouseClick(&promoted, Qt::LeftButton, Qt::NoModifier, promoted.squareCenter("a7"));
    QTest::mouseClick(&promoted, Qt::LeftButton, Qt::NoModifier, promoted.squareCenter("a8"));
    auto menu = promoted.findChild<QMenu *>();
    CHECK(menu && menu->actions().size() == 4);
    menu->actions().at(3)->trigger();
    menu->close();
    CHECK(move == "a7a8n");
    std::cout << "PASS mock UI, spectator isolation, variation undo/redo, stale snapshot, premove and "
                 "promotion\n";
}
#ifndef _WIN32
void authenticate(Window &w, QString user, bool guest = false) {
    w.resize(qEnvironmentVariableIsSet("ARENA_COMPACT") ? QSize(960, 650) : QSize(1200, 810));
    w.show();
    QTest::qWait(30);
    item<QLineEdit>(w, "username")->setText(user);
    if (guest)
        button(w, "guest");
    else {
        item<QLineEdit>(w, "password")->setText("only-for-testing");
        button(w, "register");
        WAIT(item<QLabel>(w, "notice")->text().contains("created"));
        item<QLineEdit>(w, "password")->setText("only-for-testing");
        button(w, "login");
    }
    WAIT(w.model().state.pid && item<QPushButton>(w, "match")->isVisible());
}
// Limit the disconnect to the three sockets opened by this test process.
void disconnectPlayers(int port) {
    int closed = 0;
    for (int fd = 3; fd < 1024; ++fd) {
        sockaddr_in peer{};
        socklen_t n = sizeof(peer);
        if (getpeername(fd, reinterpret_cast<sockaddr *>(&peer), &n) == 0 && peer.sin_family == AF_INET &&
            ntohl(peer.sin_addr.s_addr) == INADDR_LOOPBACK && ntohs(peer.sin_port) == port) {
            CHECK(shutdown(fd, SHUT_RDWR) == 0);
            ++closed;
        }
    }
    CHECK(closed == 3);
}
void live(int port) {
    Online a, b, c;
    Window one(a, "127.0.0.1", port), two(b, "127.0.0.1", port), three(c, "127.0.0.1", port);
    authenticate(one, "Lin");
    authenticate(two, "Harper");
    authenticate(three, "River", true);
    auto browse = item<QTabWidget>(one, "browseTabs");
    browse->setCurrentIndex(2);
    item<QLineEdit>(one, "roomName")->setText("Study group");
    item<QCheckBox>(one, "createPrivate")->setChecked(true);
    item<QComboBox>(one, "createMode")->setCurrentText("Manual");
    button(one, "create");
    WAIT(one.model().state.rid);
    auto privateId = one.model().state.rid;
    CHECK(b.post({{"type", "list_rooms"}}));
    auto list = item<QTableWidget>(two, "rooms");
    WAIT(list->rowCount() == 1);
    list->selectRow(0);
    button(two, "join");
    auto tabs = item<QTabWidget>(one, "roomTabs");
    tabs->setCurrentIndex(1);
    auto reqs = item<QTableWidget>(one, "requests");
    WAIT(reqs->rowCount() == 1);
    CHECK(!two.model().state.rid);
    reqs->selectRow(0);
    button(one, "approve");
    WAIT(two.model().state.rid == privateId && item<QComboBox>(one, "first")->count() == 2);
    item<QComboBox>(one, "first")->setCurrentIndex(0);
    item<QComboBox>(one, "second")->setCurrentIndex(1);
    button(one, "assign");
    WAIT(one.model().state.room.at("players").size() == 2);
    button(one, "transfer");
    WAIT(two.model().state.room.at("owner") == *two.model().state.pid);
    WAIT(!tabs->isTabEnabled(1));
    button(one, "leaveRoom");
    button(two, "leaveRoom");
    WAIT(!one.model().state.rid && !two.model().state.rid);
    std::cout << "PASS private room approval, manual seats and owner transfer\n";
    browse->setCurrentIndex(2);
    item<QCheckBox>(one, "createPrivate")->setChecked(false);
    button(one, "match");
    WAIT(one.model().state.in_matchmaking);
    button(one, "match");
    WAIT(!one.model().state.in_matchmaking);
    for (QString mode : {"Rotation", "Arena"}) {
        item<QLineEdit>(one, "roomName")->setText(mode);
        item<QComboBox>(one, "createMode")->setCurrentText(mode);
        button(one, "create");
        WAIT(one.model().state.rid);
        for (auto w : {&two, &three}) {
            CHECK((w == &two ? b : c).post({{"type", "list_rooms"}}));
            auto rooms = item<QTableWidget>(*w, "rooms");
            WAIT(rooms->rowCount() == 1 && rooms->item(0, 0)->text() == mode);
            rooms->selectRow(0);
            button(*w, "join");
            WAIT(w->model().state.rid == one.model().state.rid);
        }
        CHECK(item<QLabel>(one, "arenaInfo")->isVisible() == (mode == "Arena"));
        for (auto w : {&one, &two}) {
            button(*w, "queue");
            WAIT(item<QPushButton>(*w, "ready")->isVisible());
        }
        button(three, "queue");
        WAIT(item<QPushButton>(three, "unqueue")->isVisible());
        WAIT(item<QLabel>(one, "queueInfo")->text().contains("River"));
        button(three, "unqueue");
        WAIT(item<QPushButton>(three, "queue")->isVisible());
        for (auto w : {&three, &two, &one}) {
            button(*w, "leaveRoom");
            WAIT(!w->model().state.rid);
        }
    }
    std::cout << "PASS match cancellation, Rotation and Arena queues\n";
    item<QComboBox>(one, "createMode")->setCurrentText("Casual");
    item<QLineEdit>(one, "roomName")->setText("Campus Open");
    item<QCheckBox>(one, "createRated")->setChecked(true);
    button(one, "create");
    WAIT(one.model().state.rid);
    auto rid = *one.model().state.rid;
    for (auto w : {&two, &three}) {
        CHECK((w == &two ? b : c).post({{"type", "list_rooms"}}));
        WAIT(item<QTableWidget>(*w, "rooms")->rowCount() == 1 &&
             item<QTableWidget>(*w, "rooms")->item(0, 0)->text() == "Campus Open");
        item<QTableWidget>(*w, "rooms")->selectRow(0);
        if (w == &two)
            capture(*w, "lobby");
        button(*w, "join");
        WAIT(w->model().state.rid == rid);
    }
    button(one, "seat");
    button(two, "seat");
    WAIT(item<QPushButton>(one, "ready")->isVisible() && item<QPushButton>(two, "ready")->isVisible());
    item<QTabWidget>(one, "roomTabs")->setCurrentIndex(2);
    item<QLineEdit>(one, "message")->setText("Good luck!");
    button(one, "send");
    WAIT(item<QPlainTextEdit>(two, "chat")->toPlainText().contains("Good luck!"));
    item<QTabWidget>(one, "roomTabs")->setCurrentIndex(0);
    button(one, "ready");
    button(two, "ready");
    WAIT(one.model().running() && two.model().running() && three.model().running());
    auto &white = one.model().state.my_turn() ? one : two;
    auto &black = &white == &one ? two : one;
    drag(white, "e2e4");
    WAIT(black.model().state.my_turn() && three.model().state.game->revision == 1);
    button(three, "branch");
    drag(three, "c7c5");
    CHECK(three.model().study->cursor == 1);
    drag(black, "e7e5");
    WAIT(white.model().state.my_turn() && three.model().state.game->revision == 2);
    CHECK(three.model().study->cursor == 1);
    button(three, "back");
    for (auto move : {"g1f3", "b8c6", "f1b5", "a7a6"}) {
        auto expected = white.model().state.game->revision + 1;
        drag(expected % 2 ? white : black, move);
        WAIT(black.model().state.game->revision == expected &&
             white.model().state.game->revision == expected);
    }
    const auto original = white.model().state.pid;
    disconnectPlayers(port);
    WAIT(item<QLabel>(white, "light")->text().contains("RECONNECTING"));
    for (auto w : {&one, &two, &three}) {
        WAIT(item<QLabel>(*w, "notice")->text().contains("Connected as"));
        WAIT(w->model().running() && w->model().plies.size() == 6 && w->model().state.game->moves_complete);
        CHECK(w->model().state.rid == rid);
        CHECK(w->model().state.game->revision == 6);
    }
    CHECK(white.model().state.pid == original && white.model().state.my_turn());
    std::cout << "PASS three dropped TCP connections, token rotation and restored live positions\n";
    capture(white, "board");
    button(three, "branch");
    CHECK(three.model().study);
    button(white, "offer");
    WAIT(item<QPushButton>(black, "acceptDraw")->isVisible());
    button(black, "acceptDraw");
    WAIT(one.model().finished.is_object() && two.model().finished.is_object());
    WAIT(three.model().reviewing && three.model().record.at("result").is_object());
    CHECK(three.model().record.at("result").at("outcome") == "draw");
    CHECK(three.model().study);
    button(three, "back");
    WAIT(item<QLabel>(one, "details")->text().contains("Saved"));
    button(one, "toRoom");
    capture(one, "room");
    button(one, "leaveRoom");
    WAIT(!one.model().state.rid);
    button(one, "historyNav");
    WAIT(item<QTableWidget>(one, "games")->rowCount() == 1);
    capture(one, "history");
    button(one, "openGame");
    WAIT(one.model().reviewing);
    CHECK(one.model().ply == 6);
    button(one, "prev");
    CHECK(one.model().ply == 5);
    button(one, "analyze");
    WAIT(item<QLabel>(one, "analysisText")->text().contains("PV"));
    capture(one, "replay");
    button(one, "back");
    button(one, "rankNav");
    WAIT(item<QTableWidget>(one, "ranks")->rowCount() == 2);
    button(one, "trainNav");
    button(one, "startAI");
    WAIT(one.model().running());
    button(one, "hint");
    WAIT(item<QLabel>(one, "hintInfo")->text().contains("Best move"));
    capture(one, "training");
    button(one, "resign");
    auto box = one.findChild<QMessageBox *>();
    CHECK(box);
    box->button(QMessageBox::Yes)->click();
    WAIT(!one.model().running());
    button(one, "trainNav");
    item<QComboBox>(one, "aiMode")->setCurrentText("Challenge");
    button(one, "startAI");
    WAIT(one.model().running());
    for (auto n : {"hint", "evaluate", "undo"})
        CHECK(!item<QPushButton>(one, n)->isVisible());
    button(one, "resign");
    auto challenge = one.findChild<QMessageBox *>();
    CHECK(challenge);
    challenge->button(QMessageBox::Yes)->click();
    WAIT(!one.model().running());
    WAIT(item<QLabel>(one, "details")->text().contains("Saved"));
    button(one, "historyNav");
    WAIT(item<QTableWidget>(one, "games")->rowCount() == 3);
    capture(one, "archive");
    button(one, "logout");
    WAIT(!one.model().state.pid);
    std::cout << "PASS three Qt clients, rated room, chat, spectator, draw, history, engine review and "
                 "training\n";
}
#endif // POSIX-only real-server fault-injection test
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    try {
        mock();
        if (argc == 2) {
#ifndef _WIN32
            live(std::stoi(argv[1]));
#else
            throw std::runtime_error("Real-server fault injection runs on Linux; run Windows LAN acceptance separately.");
#endif
        }
    } catch (const std::exception &e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
