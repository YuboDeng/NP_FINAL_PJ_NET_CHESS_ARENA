#include "window.hpp"
#include <QApplication>
#include <QScrollArea>
#include <QHeaderView>
#include <QMessageBox>
#include <QInputDialog>
#include <QDateTime>
#include <QShortcut>
#include <QSignalBlocker>
#include <QScreen>
#include <QStyle>
#include <algorithm>

namespace arena {
namespace {
QString q(const std::string &s) {
    return QString::fromStdString(s);
}
QString str(const json &obj, const char *k, std::string fallback = "") {
    return obj.is_object() && obj.contains(k) && obj[k].is_string() ? q(obj[k].get<std::string>())
                                                                    : q(fallback);
}
QString num(const json &j) {
    return QString::number(j.get<qulonglong>());
}
QString title(QString s) {
    s.replace('_', ' ');
    if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s;
}
QString signedNumber(int n) {
    return (n > 0 ? "+" : "") + QString::number(n);
}
QString score(const json &r) {
    auto s = str(r, "outcome");
    return s == "white_win" ? "1–0" : s == "black_win" ? "0–1" : s == "draw" ? "½–½" : "*";
}
template <class T> T *named(T *w, const char *id) {
    w->setObjectName(id);
    return w;
}
QLabel *label(QString text, const char *id = "", const char *role = "") {
    auto w = named(new QLabel(text), id);
    w->setProperty("tone", role);
    w->setTextFormat(Qt::PlainText);
    w->setWordWrap(true);
    return w;
}
QLineEdit *field(QString placeholder, const char *id) {
    auto w = named(new QLineEdit, id);
    w->setPlaceholderText(placeholder);
    return w;
}
QComboBox *combo(const char *id, QStringList items) {
    auto w = named(new QComboBox, id);
    w->addItems(items);
    return w;
}
QComboBox *times(const char *id, bool unlimited = false) {
    auto w = combo(id, {});
    if (unlimited)
        w->addItem("Unlimited", 0);
    for (int t : {1, 3, 5, 10})
        w->addItem(QString::number(t) + " min", t);
    w->setCurrentIndex(unlimited ? 0 : 2);
    return w;
}
QCheckBox *check(const char *id, QString text) {
    return named(new QCheckBox(text), id);
}
QWidget *row(std::initializer_list<QWidget *> items) {
    auto w = new QWidget;
    auto h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(8);
    for (auto item : items) {
        if (!item) {
            h->addStretch();
            continue;
        }
        auto text = qobject_cast<QLabel *>(item);
        if (text)
            text->setWordWrap(false);
        if (text && (text->objectName() == "notice" || text->objectName().endsWith("Player"))) {
            text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            h->addWidget(item, 1);
        } else
            h->addWidget(item);
    }
    return w;
}
QVBoxLayout *tab(QTabWidget *tabs, QString caption) {
    auto w = new QWidget;
    auto v = new QVBoxLayout(w);
    v->setSpacing(10);
    v->setContentsMargins(0, 14, 0, 0);
    tabs->addTab(w, caption);
    return v;
}
QTableWidget *grid(const char *id, QStringList headers) {
    auto t = named(new QTableWidget(0, headers.size()), id);
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setShowGrid(false);
    t->setWordWrap(false);
    t->verticalHeader()->setDefaultSectionSize(36);
    t->setMinimumHeight(90);
    t->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    t->setAlternatingRowColors(true);
    t->setTextElideMode(Qt::ElideRight);
    return t;
}
void add(QTableWidget *t, QStringList cells, Id id, QString tooltip = "") {
    int n = t->rowCount();
    t->insertRow(n);
    for (int i = 0; i < cells.size(); ++i) {
        auto x = new QTableWidgetItem(cells[i]);
        x->setToolTip(tooltip.isEmpty() ? cells[i] : tooltip);
        x->setData(Qt::UserRole, QVariant::fromValue(qulonglong(id)));
        t->setItem(n, i, x);
    }
}
std::optional<Id> selected(QTableWidget *t) {
    auto x = t->currentItem();
    if (!x || t->isRowHidden(x->row()))
        return std::nullopt;
    return x->data(Qt::UserRole).toULongLong();
}
void restore(QTableWidget *t, std::optional<Id> id) {
    if (id)
        for (int i = 0; i < t->rowCount(); ++i)
            if (t->item(i, 0)->data(Qt::UserRole).toULongLong() == *id) {
                t->selectRow(i);
                return;
            }
}
void filtered(QTableWidget *t, QString s) {
    for (int i = 0; i < t->rowCount(); ++i) {
        QString text;
        for (int j = 0; j < t->columnCount(); ++j)
            text += " " + t->item(i, j)->text();
        t->setRowHidden(i, !text.contains(s, Qt::CaseInsensitive));
    }
}
QStringList modes = {"Casual", "Manual", "Arena", "Rotation"};
QString kindName(QString kind) {
    return kind == "pvp" ? "PvP" : kind == "assisted" ? "Practice" : "Challenge";
}
QString eloLine(const json &r) {
    if (!r.is_object())
        return "";
    QString result;
    for (auto side : {"white", "black"}) {
        auto &v = r.at(side);
        int now = v.at("new_rating");
        result += title(side) + "  " + QString::number(now) + " (" +
                  signedNumber(now - v.at("old_rating").get<int>()) + ")    ";
    }
    return result;
}
const char *theme = R"QSS(
QWidget { color:#eef5ec; font-family:"DejaVu Sans"; font-size:14px; }
QWidget#arena {background:#101e1d;}
QFrame#panel {background:#1a2c2a; border:1px solid #2d423f; border-radius:20px;}
QScrollArea,QScrollArea>QWidget>QWidget {background:transparent;border:none;}
QLabel {background:transparent;}
QLabel[tone="brand"] {font-weight:800; font-size:22px; color:#e2f7ae;}
QLabel[tone="cap"] {font-weight:700; font-size:12px; color:#bbdd8c; letter-spacing:1px;}
QLabel[tone="title"] {font-size:27px; font-weight:700;}
QLabel[tone="lead"] {font-size:16px;font-weight:600;}
QLabel[tone="muted"] {color:#adc2bc;font-size:13px;}
QLabel[tone="banner"] {background:#253e39; padding:12px; color:#dcf4b3;font-weight:600;border-radius:9px;}
QLabel[tone="clock"] {font-family:"DejaVu Sans Mono";font-size:20px;font-weight:bold;padding:5px 13px;border-radius:8px;background:#273936;}
QPushButton {font-weight:600;border-radius:8px;background:#314843;color:#eff4f1;padding:9px 13px;border:1px solid transparent;}
QPushButton:hover {background:#426057;}
QPushButton:pressed {background:#4e695c;}
QPushButton[role="primary"] {background:#c3ed87;color:#183225;}
QPushButton[role="primary"]:hover {background:#daf6a7;}
QPushButton[role="risk"] {color:#ffc0b0;background:#493531;}
QPushButton[role="risk"]:hover {background:#613d36;}
QPushButton[role="nav"] {background:transparent;color:#b7c8c0;padding:9px 11px;}
QPushButton[role="nav"]:hover,QPushButton[role="nav"]:checked {background:#2c443b;color:#cef39c;}
QPushButton:disabled,QCheckBox:disabled,QComboBox:disabled {background:#253431;color:#768983;}
QLineEdit, QSpinBox,QComboBox,QPlainTextEdit {border:1px solid #3b534e;border-radius:8px;background:#132320;padding:9px;color:#f9fcf5;selection-background-color:#497162;}
QLineEdit:focus,QPlainTextEdit:focus,QComboBox:focus {border:1px solid #abd584;}
QComboBox QAbstractItemView,QMenu {background:#203732;color:#eef5ec;selection-background-color:#416652;}
QMenu::item:selected {background:#456553;}
QMenu::item {padding:8px 18px;}
QTableWidget {color:#e5eee8;border:0;background:#162725;alternate-background-color:#1f322f;selection-background-color:#426653;selection-color:#ffffff;outline:0;}
QHeaderView, QTableCornerButton::section {border:0;background:#2a403b;}
QHeaderView::section {padding:7px 6px;border:0;background:#2a403b;font-size:12px;color:#bad0c6;font-weight:bold;}
QTableWidget::item {padding:3px;}
QTabWidget::pane {border:0px;}
QTabBar::tab {background:transparent;padding:10px 14px;color:#a7bdb4;font-weight:600;border-bottom:2px solid #304842;}
QTabBar::tab:selected {color:#d4f395;border-bottom:2px solid #c3ed87;}
QCheckBox {spacing:7px;}
QProgressBar {background:#34493f;border:0;border-radius:3px;max-height:6px;}
QProgressBar::chunk {background:#c6ec8c;}
QSlider::groove:horizontal {height:5px;background:#425a53;}
QSlider::sub-page:horizontal {background:#c3ed87;}
QSlider::handle:horizontal {width:15px;background:#d3f29d;margin:-5px 0;border-radius:7px;}
QScrollBar:vertical {width:9px;background:transparent;}
QScrollBar::handle:vertical {background:#4e6760;min-height:25px;border-radius:4px;}
QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0px;}
QDialog,QMessageBox,QInputDialog {background:#1a2c2a;}
QToolTip {color:#182822;background:#f1fad9;padding:6px;}
)QSS";
} // namespace
QPushButton *Window::action(QString text, const char *id, std::function<void()> fn, const char *role) {
    auto b = named(new QPushButton(text), id);
    b->setProperty("role", role);
    b->setCursor(Qt::PointingHandCursor);
    connect(b, &QPushButton::clicked, this, [fn](bool) { fn(); });
    return b;
}
QVBoxLayout *Window::panel(Page p, QString heading, QString cap) {
    auto sc = new QScrollArea;
    sc->setWidgetResizable(true);
    sc->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto body = new QWidget;
    auto col = new QVBoxLayout(body);
    col->setContentsMargins(16, 14, 16, 14);
    col->setSpacing(10);
    col->addWidget(label(cap, "", "cap"));
    col->addWidget(label(heading, "", "title"));
    sc->setWidget(body);
    panels->insertWidget(p, sc);
    return col;
}
Window::Window(Endpoint &ep, QString host, int port) : client(ep), m(ep) {
    setWindowTitle("NetChess Arena");
    setObjectName("arena");
    setStyleSheet(theme);
    setMinimumSize(940, 640);
    auto geometry = QApplication::primaryScreen()->availableGeometry();
    resize(std::clamp(geometry.width() - 60, 960, 1220), std::clamp(geometry.height() - 80, 650, 840));
    auto root = new QVBoxLayout(this);
    root->setContentsMargins(24, 16, 24, 12);
    root->setSpacing(12);
    auto logo = label("♞  NetChess", "", "brand");
    logo->setWordWrap(false);
    auto badge = label("ARENA", "", "cap");
    badge->setWordWrap(false);
    auto nav = [&](const char *text, const char *id, Page p) {
        auto b = action(text, id, [this, p] { navigate(p); }, "nav");
        b->setCheckable(true);
        return b;
    };
    auto bar = row({nav("Lobby", "lobbyNav", Lobby), nav("Board", "boardNav", Game),
                    nav("Training", "trainNav", Training), nav("Rankings", "rankNav", Ranking),
                    nav("History", "historyNav", History)});
    named(bar, "nav");
    root->addWidget(row({logo, badge, nullptr, bar, nullptr, label("", "identity", "muted"),
                         action("Log out", "logout", [this] { request("logout"); }, "nav")}));
    auto center = new QHBoxLayout;
    center->setSpacing(20);
    auto left = new QVBoxLayout;
    left->setSpacing(7);
    auto player = [&](const char *key, const char *clock) {
        return row({label("", key, "lead"), label("", clock, "clock")});
    };
    left->addWidget(player("topPlayer", "topClock"));
    board = new BoardWidget;
    left->addWidget(board, 1);
    left->addWidget(player("bottomPlayer", "bottomClock"));
    center->addLayout(left, 6);
    auto card = named(new QFrame, "panel");
    auto wrap = new QVBoxLayout(card);
    wrap->setContentsMargins(6, 6, 6, 6);
    panels = new QStackedWidget;
    wrap->addWidget(panels);
    card->setMinimumWidth(462);
    card->setMaximumWidth(535);
    center->addWidget(card, 5);
    root->addLayout(center, 1);
    auto info = label("", "notice", "muted");
    info->setMinimumHeight(21);
    root->addWidget(row({label("●  OFFLINE", "light", "cap"), info,
                         action(
                             "↻  Flip board", "flip",
                             [this] {
                                 flip = !flip;
                                 draw();
                             },
                             "nav")}));
    buildLogin(host, port);
    buildLobby();
    buildTraining();
    buildRoom();
    buildGame();
    buildLists();
    buildReview();
    board->played = [this](std::string u) {
        auto why = m.move(u);
        if (!why.empty())
            notify(q(why), true);
        else if (m.state.premove)
            notify("Premove queued   ·   Right-click to cancel");
        draw();
    };
    board->cancel = [this] {
        m.state.cancel_premove();
        notify("Selection cleared");
        draw();
    };
    client.receive = [this](const json &msg) { onEvent(msg); };
    connect(&pump, &QTimer::timeout, this, [this] {
        try {
            client.poll();
        } catch (const std::exception &) {
            client.reset();
            clearAccount();
            notify("Invalid server response. Sign in again.", true);
        }
    });
    pump.start(16);
    connect(&clockTick, &QTimer::timeout, this, &Window::clocks);
    clockTick.start(100);
    connect(&refresh, &QTimer::timeout, this, [this] {
        if (!m.state.pid || reconnecting)
            return;
        if (page == Lobby)
            refreshLobby();
        if (page == Room && m.state.room.is_object() && m.state.room.at("owner") == *m.state.pid &&
            m.state.room.at("is_private") == true)
            request("get_pending_requests");
    });
    refresh.start(6000);
    navigate(Login);
}
Window::~Window() {
    pump.stop();
    client.receive = {};
}
void Window::buildLogin(QString host, int port) {
    auto v = panel(Login, "Join the arena", "NETCHESS    /    MULTIPLAYER");
    v->addWidget(label("Use your player account to save games and earn ratings.", "", "muted"));
    v->addStretch();
    auto user = field("3–20 letters, numbers or _", "username");
    user->setMaxLength(20);
    auto pw = field("8–256 bytes", "password");
    pw->setEchoMode(QLineEdit::Password);
    pw->setMaxLength(256);
    v->addWidget(label("Username"));
    v->addWidget(user);
    v->addWidget(label("Password"));
    v->addWidget(pw);
    v->addWidget(row({action(
                          "Sign in", "login", [this] { startAuth("login"); }, "primary"),
                      action("Register", "register", [this] { startAuth("register"); })}));
    v->addWidget(action("Play as guest", "guest", [this] { startAuth("guest_login"); }, "nav"));
    auto addr = field("Server address", "host");
    addr->setText(host);
    auto num = named(new QSpinBox, "port");
    num->setRange(1, 65535);
    num->setValue(port);
    v->addStretch();
    v->addWidget(label("SERVER   /   TCP", "", "cap"));
    v->addWidget(row({addr, num}));
    v->addWidget(
        label("Use a test password on a trusted network. TCP traffic is unencrypted.", "", "muted"));
    connect(pw, &QLineEdit::returnPressed, this, [this] { startAuth("login"); });
}
void Window::startAuth(std::string type) {
    if (connecting)
        return;
    auto username = edit("username")->text().trimmed().toStdString();
    auto pw = edit("password")->text().toStdString();
    auto host = edit("host")->text().trimmed().toStdString();
    if (username.empty() || host.empty()) {
        notify("Enter a name and server address.", true);
        return;
    }
    json req = {{"type", type}, {"username", username}};
    if (type != "guest_login") {
        if (username.size() < 3 || username.size() > 20 ||
            username.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") !=
                std::string::npos ||
            pw.size() < 8 || pw.size() > 256) {
            notify("Check the username format and password length.", true);
            return;
        }
        req["password"] = pw;
    }
    edit("password")->clear();
    connecting = true;
    notify("Connecting to " + q(host) + "…");
    draw();
    client.open(host, get<QSpinBox>("port")->value(), req);
}
void Window::buildLobby() {
    auto v = panel(Lobby, "Play online", "LOBBY    /    MULTIPLAYER");
    v->addWidget(label("", "summary", "banner"));
    v->addWidget(row(
        {times("matchTime"), check("matchRated", "Rated"),
         action(
             "Find match", "match",
             [this] {
                 if (m.state.in_matchmaking)
                     request("leave_matchmaking");
                 else
                     request("join_matchmaking",
                             {{"minutes", box("matchTime")->currentData().toInt()},
                              {"mode", get<QCheckBox>("matchRated")->isChecked() ? "rated" : "random"}});
             },
             "primary")}));
    auto tabs = named(new QTabWidget, "browseTabs");
    auto r = tab(tabs, "Rooms");
    auto p = tab(tabs, "Players");
    auto c = tab(tabs, "Create room");
    auto filter = [&](QVBoxLayout *col, const char *id, const char *key, QString title) {
        auto f = field(title, id);
        col->addWidget(row({f, action("Refresh", "", [this] { refreshLobby(); })}));
        connect(f, &QLineEdit::textChanged, this, [this, key](QString t) { filtered(table(key), t); });
    };
    filter(r, "roomQuery", "rooms", "Search rooms");
    r->addWidget(grid("rooms", {"Room", "Mode", "Seats", "Access"}), 1);
    r->addWidget(label("", "emptyRooms", "muted"));
    r->addWidget(action("Join or request access", "join", [this] { selectRoom(); }, "primary"));
    connect(tabs->findChild<QTableWidget *>("rooms"), &QTableWidget::cellDoubleClicked, this,
            [this] { selectRoom(); });
    filter(p, "playerQuery", "players", "Search online players");
    p->addWidget(grid("players", {"Player", "Status", "Watch"}), 1);
    p->addWidget(action(
        "Watch player", "watch",
        [this] {
            auto id = selected(table("players"));
            if (!id)
                return notify("Select a player first.");
            request("spectate_player", {{"pid", *id}});
        },
        "primary"));
    auto nameField = field("Room name", "roomName");
    nameField->setMaxLength(48);
    c->addWidget(nameField);
    c->addWidget(row({combo("createMode", modes), times("createTime")}));
    c->addWidget(row({check("createPrivate", "Private"), check("createRated", "Rated"), nullptr}));
    c->addWidget(label(
        "Casual uses open seats. Manual lets the host assign players. Arena and Rotation use a queue.", "",
        "muted"));
    c->addWidget(action(
        "Create room", "create",
        [this] {
            auto text = edit("roomName")->text().trimmed();
            if (text.isEmpty())
                return notify("Name your room first.");
            request("create_room", {{"name", text.toStdString()},
                                    {"mode", box("createMode")->currentText().toLower().toStdString()},
                                    {"minutes", box("createTime")->currentData().toInt()},
                                    {"rated", get<QCheckBox>("createRated")->isChecked()},
                                    {"is_private", get<QCheckBox>("createPrivate")->isChecked()}});
        },
        "primary"));
    c->addStretch();
    v->addWidget(tabs, 1);
    v->addWidget(action("Cancel private request", "withdraw", [this] {
        if (application)
            request("cancel_join_request", {{"rid", *application}});
    }));
}
void Window::refreshLobby() {
    request("list_rooms");
    request("list_players");
    if (m.registered)
        request("get_profile");
}
void Window::selectRoom() {
    auto id = selected(table("rooms"));
    if (!id)
        return notify("Select a room.");
    for (auto &r : m.state.rooms)
        if (r["rid"] == *id) {
            request(r["is_private"].get<bool>() ? "request_join_room" : "join_room", {{"rid", *id}});
            return;
        }
}
void Window::buildTraining() {
    auto v = panel(Training, "Train with Stockfish", "TRAINING    /    UNRATED");
    v->addWidget(label("Play a challenge without assistance or practice with hints, evaluation and undo.",
                       "", "muted"));
    v->addStretch();
    v->addWidget(label("Training mode"));
    v->addWidget(combo("aiMode", {"Assisted practice", "Challenge"}));
    v->addWidget(label("Your color and clock"));
    v->addWidget(row({combo("aiColor", {"White", "Black", "Random"}), times("aiTime", true)}));
    auto level = named(new QSlider(Qt::Horizontal), "difficulty");
    level->setRange(0, 20);
    level->setValue(5);
    v->addWidget(label("Stockfish level   5 / 20", "level"));
    v->addWidget(level);
    connect(level, &QSlider::valueChanged, this,
            [this](int i) { lab("level")->setText(QString("Stockfish level   %1 / 20").arg(i)); });
    v->addStretch();
    v->addWidget(action(
        "Start training", "startAI",
        [this] {
            request("create_training_game",
                    {{"mode", box("aiMode")->currentIndex() == 0 ? "assisted" : "challenge"},
                     {"color", box("aiColor")->currentText().toLower().toStdString()},
                     {"minutes", box("aiTime")->currentData().toInt()},
                     {"difficulty", get<QSlider>("difficulty")->value()}});
        },
        "primary"));
}
void Window::buildRoom() {
    auto v = panel(Room, "Room", "MULTIPLAYER    /    ROOM");
    auto heading = qobject_cast<QLabel *>(v->itemAt(1)->widget());
    heading->setObjectName("roomTitle");
    v->addWidget(label("", "roomInfo", "muted"));
    auto tabs = named(new QTabWidget, "roomTabs");
    auto seats = tab(tabs, "Members");
    auto admin = tab(tabs, "Host");
    auto chat = tab(tabs, "Chat");
    seats->addWidget(grid("members", {"Member", "Position", "Status"}), 1);
    seats->addWidget(label("", "arenaInfo", "muted"));
    seats->addWidget(label("", "queueInfo", "muted"));
    seats->addWidget(row({action("Take seat", "seat", [this] { request("take_seat"); }),
                          action("Leave seat", "stand", [this] { leave("leave_seat"); }),
                          action("Join queue", "queue", [this] { request("join_queue"); }),
                          action("Leave queue", "unqueue", [this] { request("leave_queue"); }),
                          action(
                              "Ready", "ready",
                              [this] {
                                  bool ready = btn("ready")->property("ready").toBool();
                                  request("set_ready", {{"ready", !ready}});
                              },
                              "primary")}));
    seats->addWidget(action("Review last game", "roomReview", [this] { showRecord(m.finished); }));
    admin->addWidget(
        row({combo("ownerMode", modes), action("Change mode", "setMode", [this] {
                 auto mode = box("ownerMode")->currentText().toLower().toStdString();
                 auto change = [this, mode] { request("change_room_mode", {{"mode", mode}}); };
                 if (mode == "arena")
                     confirm("Arena locks the mode and clock settings for this room. Continue?", change);
                 else
                     change();
             })}));
    admin->addWidget(
        row({times("ownerTime"), check("ownerRated", "Rated"), action("Apply settings", "settings", [this] {
                 request("change_game_settings", {{"minutes", box("ownerTime")->currentData().toInt()},
                                                  {"rated", get<QCheckBox>("ownerRated")->isChecked()}});
             })}));
    admin->addWidget(row({combo("nextOwner", {}), action("Transfer host", "transfer", [this] {
                              if (box("nextOwner")->currentIndex() < 0)
                                  return notify("No other players in this room.");
                              request("transfer_owner",
                                      {{"pid", box("nextOwner")->currentData().toULongLong()}});
                          })}));
    auto assign = row({combo("first", {}), combo("second", {}), action("Assign seats", "assign", [this] {
                           if (box("second")->currentIndex() < 0 || box("first")->currentIndex() < 0)
                               return;
                           request("assign_players", {{"p1", box("first")->currentData().toULongLong()},
                                                      {"p2", box("second")->currentData().toULongLong()}});
                       })});
    admin->addWidget(named(assign, "assignment"));
    auto requests = grid("requests", {"Join requests", "Online"});
    admin->addWidget(requests, 1);
    auto decide = [this](bool accept) {
        auto id = selected(table("requests"));
        if (!id)
            return notify("Select a request.");
        request(accept ? "approve_join_request" : "reject_join_request", {{"pid", *id}});
    };
    admin->addWidget(
        named(row({action("Refresh", "refreshRequests", [this] { request("get_pending_requests"); }),
                   action("Decline", "decline", [decide] { decide(false); }),
                   action(
                       "Approve", "approve", [decide] { decide(true); }, "primary")}),
              "approval"));
    admin->addStretch();
    auto log = named(new QPlainTextEdit, "chat");
    log->setReadOnly(true);
    log->setMaximumBlockCount(300);
    chat->addWidget(log, 1);
    auto msg = field("Room message", "message");
    msg->setMaxLength(1024);
    auto send = [this, msg] {
        auto text = msg->text().trimmed().toStdString();
        if (text.empty() || text.size() > 1024)
            return notify("Message must be 1–1024 UTF-8 bytes.", true);
        request("room_chat", {{"message", text}});
        msg->clear();
    };
    connect(msg, &QLineEdit::returnPressed, this, send);
    chat->addWidget(row({msg, action("Send", "send", send, "primary")}));
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs](int i) {
        if (i == 2) {
            unread = 0;
            tabs->setTabText(2, "Chat");
        }
        if (i == 1 && m.state.rid && m.state.room.is_object() && m.state.room["is_private"] == true &&
            m.state.room["owner"] == *m.state.pid)
            request("get_pending_requests");
    });
    v->addWidget(tabs, 1);
    v->addWidget(row({action(
                          "Leave room", "leaveRoom", [this] { leave("leave_room"); }, "risk"),
                      action("Back to game", "roomLive", [this] { navigate(Game); }, "primary")}));
}
void Window::buildGame() {
    auto v = panel(Game, "Live board", "PLAY    /    BOARD");
    v->itemAt(1)->widget()->setObjectName("gameTitle");
    v->addWidget(label("", "turn", "banner"));
    v->addWidget(label("", "details", "muted"));
    auto moves = grid("moves", {"White", "Black"});
    moves->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    moves->verticalHeader()->show();
    v->addWidget(moves, 1);
    v->addWidget(label("", "moveStatus", "muted"));
    v->addWidget(action("Clear premove", "cancelPre", [this] {
        m.state.cancel_premove();
        draw();
    }));
    auto assistance = row({action("Hint", "hint", [this] { gameAction("request_hint"); }),
                           action("Evaluate", "evaluate", [this] { gameAction("request_evaluation"); }),
                           action("Undo", "undo", [this] { gameAction("undo_move"); })});
    v->addWidget(named(assistance, "trainingActions"));
    auto search = named(new QProgressBar, "search");
    search->setRange(0, 0);
    v->addWidget(search);
    v->addWidget(label("", "hintInfo", "muted"));
    v->addWidget(action("Cancel search", "stopAI", [this] { cancelSearch(); }));
    auto drawActions =
        row({action("Offer draw", "offer", [this] { gameAction("offer_draw"); }),
             action("Claim draw", "claim", [this] {
                 auto d = new QInputDialog(this);
                 d->setAttribute(Qt::WA_DeleteOnClose);
                 d->setWindowTitle("Claim a draw");
                 d->setLabelText("Intended UCI move, or leave blank to claim now");
                 auto gid = m.state.game->gid, rev = m.state.game->revision;
                 connect(d, &QInputDialog::textValueSelected, this, [this, gid, rev](QString t) {
                     if (!m.livePlayer() || gid != m.state.game->gid || rev != m.state.game->revision)
                         return;
                     json args = json::object();
                     if (!t.trimmed().isEmpty())
                         args["uci"] = t.trimmed().toLower().toStdString();
                     gameAction("claim_draw", args);
                 });
                 d->open();
             })});
    v->addWidget(named(drawActions, "drawActions"));
    v->addWidget(named(
        row({action(
                 "Accept draw", "acceptDraw", [this] { gameAction("respond_draw", {{"accept", true}}); },
                 "primary"),
             action("Decline", "rejectDraw", [this] { gameAction("respond_draw", {{"accept", false}}); })}),
        "answerDraw"));
    v->addWidget(named(row({action(
                                "Accept rematch", "yesAgain",
                                [this] {
                                    if (rematch)
                                        request("respond_rematch", {{"accept", true}, {"gid", *rematch}});
                                },
                                "primary"),
                            action("Decline", "noAgain",
                                   [this] {
                                       if (rematch)
                                           request("respond_rematch",
                                                   {{"accept", false}, {"gid", *rematch}});
                                   })}),
                       "answerRematch"));
    v->addWidget(
        row({action(
                 "Resign", "resign", [this] { leave("resign"); }, "risk"),
             action(
                 "Rematch", "again",
                 [this] {
                     if (!m.state.game)
                         return;
                     auto &g = *m.state.game;
                     if (!g.training.is_null()) {
                         request("create_training_game",
                                 {{"mode", g.training["mode"]},
                                  {"difficulty", g.training["difficulty"]},
                                  {"minutes", g.minutes},
                                  {"color", m.state.my_role() == ncc::Role::WHITE ? "white" : "black"}});
                     } else
                         gameAction("request_rematch");
                 },
                 "primary"),
             action("Review", "review", [this] { showRecord(m.finished); }),
             action(
                 "Analyze a copy", "branch",
                 [this] {
                     m.branch();
                     navigate(Review);
                 },
                 "primary")}));
    v->addWidget(row({action("Room", "toRoom", [this] { navigate(Room); }),
                      action("Chat", "toChat",
                             [this] {
                                 navigate(Room);
                                 get<QTabWidget>("roomTabs")->setCurrentIndex(2);
                             }),
                      action("Lobby", "toLobby", [this] { navigate(Lobby); })}));
}
void Window::buildLists() {
    for (auto dest : {Ranking, History}) {
        bool rank = dest == Ranking;
        auto v = panel(dest, rank ? "Leaderboard" : "Game history",
                       rank ? "RATINGS    /    GLOBAL" : "ARCHIVE    /    PERSONAL");
        if (!rank)
            v->addWidget(label("", "statistics", "muted"));
        auto f = rank ? combo("category", {"Bullet", "Blitz", "Rapid"})
                      : combo("kind", {"All games", "PvP", "Challenge", "Practice"});
        if (rank)
            f->setCurrentIndex(1);
        connect(f, &QComboBox::currentIndexChanged, this, [this](int) { loadPage(0); });
        v->addWidget(
            row({f, action("Refresh", rank ? "rankRefresh" : "histRefresh", [this] { loadPage(0); })}));
        auto t = rank ? grid("ranks", {"Player", "Elo", "Games"})
                      : grid("games", {"Opponent", "Mode", "Score", "Elo"});
        v->addWidget(t, 1);
        auto turn = [this, rank](int dir) {
            auto &list = rank ? leaderboard : history;
            if (list.is_object())
                loadPage(std::max(0, list.value("offset", 0) + dir * 15));
        };
        v->addWidget(row({action("Previous", rank ? "rankPrev" : "histPrev", [turn] { turn(-1); }), nullptr,
                          label("", rank ? "rankPage" : "histPage", "muted"), nullptr,
                          action("Next", rank ? "rankNext" : "histNext", [turn] { turn(1); })}));
        if (!rank) {
            auto open = [this] {
                auto id = selected(table("games"));
                if (!id)
                    return notify("Select a game.");
                loading = nullptr;
                request("get_record", {{"record_id", *id}});
            };
            v->addWidget(label("", "selectedGame", "muted"));
            connect(t, &QTableWidget::itemSelectionChanged, this, [this] {
                auto id = selected(table("games"));
                if (id && history.is_object())
                    for (const auto &item : history["rows"])
                        if (item["record_id"] == *id) {
                            auto date = QDateTime::fromMSecsSinceEpoch(item["ended_ms"].get<qint64>())
                                            .toLocalTime();
                            lab("selectedGame")
                                ->setText(date.toString("yyyy-MM-dd  HH:mm") + "   ·   " +
                                          str(item, "white") + " vs " + str(item, "black") + "\n" +
                                          title(str(item, "reason")) + "   ·   " +
                                          (item["as_white"].get<bool>() ? "You played White"
                                                                        : "You played Black"));
                        }
            });
            v->addWidget(action("Open replay", "openGame", open, "primary"));
            v->addWidget(action("Retry pending save", "retry", [this] { request("retry_storage"); }));
            connect(t, &QTableWidget::cellDoubleClicked, this, open);
        }
    }
}
void Window::buildReview() {
    auto v = panel(Review, "Game review", "REVIEW    /    LOCAL BOARD");
    v->addWidget(label("", "replayTitle", "banner"));
    v->addWidget(label("", "replayMeta", "muted"));
    v->addWidget(label("", "stepText", "lead"));
    auto slider = named(new QSlider(Qt::Horizontal), "ply");
    v->addWidget(slider);
    connect(slider, &QSlider::valueChanged, this, [this](int n) {
        if (!m.reviewing)
            return;
        if (waitingEngine)
            cancelSearch();
        analysisText.clear();
        m.seek(n);
        draw();
    });
    auto prev = [slider] { slider->setValue(slider->value() - 1); };
    auto next = [slider] { slider->setValue(slider->value() + 1); };
    v->addWidget(row({action("|◀", "firstMove", [slider] { slider->setValue(0); }),
                      action("◀  Prev", "prev", prev), action("Next  ▶", "next", next),
                      action("▶|", "lastMove", [slider] { slider->setValue(slider->maximum()); })}));
    for (auto [key, change] : {std::pair{Qt::Key_Left, -1}, {Qt::Key_Right, 1}}) {
        auto hotkey = new QShortcut(QKeySequence(key), this);
        connect(hotkey, &QShortcut::activated, this, [this, slider, d = change] {
            if (page == Review)
                slider->setValue(slider->value() + d);
        });
    }
    v->addWidget(row({action("Try a line", "variation",
                             [this] {
                                 if (m.study)
                                     m.seek(m.ply);
                                 else
                                     m.branch();
                                 draw();
                             }),
                      action("Undo", "studyUndo",
                             [this] {
                                 if (m.study)
                                     m.study->undo();
                                 draw();
                             }),
                      action("Redo", "studyRedo", [this] {
                          if (m.study)
                              m.study->redo();
                          draw();
                      })}));
    v->addWidget(label("", "variationText", "muted"));
    v->addStretch();
    auto progress = named(new QProgressBar, "analysisProgress");
    progress->setRange(0, 0);
    v->addWidget(progress);
    v->addWidget(label("", "analysisText", "muted"));
    v->addWidget(action("Evaluate this position", "analyze", [this] { analyze(); }, "primary"));
    v->addWidget(action("Cancel analysis", "cancelAnalysis", [this] { cancelSearch(); }));
    v->addWidget(action("Return to live", "back", [this] {
        auto next = m.record.contains("record_id") ? History : m.state.rid && !m.running() ? Room : Game;
        m.back();
        navigate(next);
    }));
}
void Window::notify(QString text, bool problem) {
    lab("notice")->setStyleSheet(problem ? "color:#ffb19c;" : "color:#b1c8bc;");
    lab("notice")->setToolTip(text);
    lab("notice")->setText("   " + text.left(110));
}
void Window::request(std::string type, json payload) {
    if (reconnecting) {
        notify("Reconnecting…");
        return;
    }
    payload["type"] = type;
    if (!client.post(std::move(payload)))
        notify("Could not send request. Check your connection.", true);
}
void Window::gameAction(std::string type, json payload) {
    if (!m.state.game || m.browsing())
        return;
    payload["gid"] = m.state.game->gid;
    if (type == "claim_draw" || type == "undo_move" || type == "request_hint" ||
        type == "request_evaluation")
        payload["revision"] = m.state.game->revision;
    if (type == "request_evaluation" || type == "request_hint") {
        if (waitingEngine)
            return;
        postGame = false;
        waitingEngine = true;
        jobGame = m.state.game->gid;
        hint.clear();
        analysisText.clear();
    }
    request(type, payload);
    draw();
}
void Window::confirm(QString text, std::function<void()> fn) {
    auto confirm = new QMessageBox(QMessageBox::Question, "NetChess Arena", text,
                                   QMessageBox::Yes | QMessageBox::Cancel, this);
    confirm->setAttribute(Qt::WA_DeleteOnClose);
    confirm->setDefaultButton(QMessageBox::Cancel);
    auto pid = m.state.pid, rid = m.state.rid;
    auto gid = m.running() ? std::optional<Id>(m.state.game->gid) : std::nullopt;
    connect(confirm, &QDialog::finished, this, [this, fn, pid, rid, gid](int answer) {
        if (answer != QMessageBox::Yes)
            return;
        if (pid != m.state.pid || rid != m.state.rid ||
            gid != (m.running() ? std::optional<Id>(m.state.game->gid) : std::nullopt))
            return notify("State changed. Please check the board.");
        fn();
    });
    confirm->open();
}
void Window::leave(std::string type) {
    auto send = [this, type] {
        if (type == "resign")
            gameAction(type);
        else
            request(type);
    };
    if (m.livePlayer())
        confirm(type == "resign" ? "Resign this game?" : "Leaving counts as resignation. Continue?", send);
    else
        send();
}
QString Window::name(const json &pid) const {
    if (!pid.is_number_integer())
        return "Stockfish";
    if (m.state.pid && pid == *m.state.pid)
        return q(m.state.username) + "  ·  You";
    if (m.state.room.is_object())
        for (auto &u : m.state.room.at("members"))
            if (u.at("pid") == pid)
                return str(u, "username");
    for (auto &u : m.players)
        if (u.at("pid") == pid)
            return str(u, "username");
    return "Player #" + num(pid);
}
void Window::navigate(Page dest) {
    if (dest != Login && !m.state.pid)
        return;
    if (dest != Review && m.reviewing) {
        if (waitingEngine)
            cancelSearch();
        m.back();
        analysisText.clear();
    }
    if (dest == Game && !m.state.game && m.state.rid)
        dest = Room;
    if (dest == Lobby && (m.state.rid || m.running()))
        dest = m.state.rid ? Room : Game;
    page = dest;
    panels->setCurrentIndex(page);
    if (page == Lobby)
        refreshLobby();
    if (page == Room && m.state.rid && m.state.room.is_object() && m.state.room["is_private"] == true &&
        m.state.room["owner"] == *m.state.pid)
        request("get_pending_requests");
    if (page == History || page == Ranking)
        loadPage(0);
    draw();
}
void Window::loadPage(int offset) {
    if (page == Ranking)
        request("get_leaderboard", {{"offset", offset},
                                    {"limit", 15},
                                    {"category", box("category")->currentText().toLower().toStdString()}});
    if (page == History) {
        static const std::string filter[] = {"", "pvp", "challenge", "assisted"};
        request("get_history",
                {{"offset", offset}, {"limit", 15}, {"kind", filter[box("kind")->currentIndex()]}});
        request("get_profile");
    }
}
void Window::clearAccount() {
    m.clear();
    connecting = reconnecting = flip = false;
    resetSearch();
    saveStatus.clear();
    application.reset();
    rematch.reset();
    history = leaderboard = loading = nullptr;
    applicants = json::array();
    unread = 0;
    for (auto id : {"ranks", "games", "requests", "members", "players", "rooms", "moves"})
        table(id)->setRowCount(0);
    get<QPlainTextEdit>("chat")->clear();
    for (auto id : {"roomQuery", "playerQuery", "message", "roomName", "password"})
        edit(id)->clear();
    for (auto id : {"summary", "selectedGame", "statistics"})
        lab(id)->clear();
    for (auto id : {"matchRated", "createRated", "ownerRated"})
        get<QCheckBox>(id)->setChecked(false);
    get<QTabWidget>("browseTabs")->setCurrentIndex(0);
    navigate(Login);
}
void Window::showRecord(json record) {
    if (!record.is_object() || m.livePlayer())
        return;
    resetSearch();
    m.review(std::move(record));
    navigate(Review);
}
void Window::resetSearch() {
    hint.clear();
    job.reset();
    jobGame.reset();
    waitingEngine = postGame = false;
    analysisText.clear();
}
void Window::analyze() {
    if (waitingEngine || !m.reviewing || m.study || m.running())
        return;
    bool saved = m.record.contains("record_id");
    if (!saved && !m.record.contains("gid"))
        return;
    waitingEngine = postGame = true;
    jobPly = m.ply;
    analysisText.clear();
    jobGame = m.record.at(saved ? "record_id" : "gid").get<Id>();
    if (saved)
        request("analyze_record", {{"record_id", *jobGame}, {"ply", m.ply}});
    else
        request("request_post_game_analysis", {{"gid", *jobGame}, {"ply", m.ply}});
    draw();
}
void Window::cancelSearch() {
    if (job)
        request(postGame ? "cancel_post_game_analysis" : "cancel_assistance", {{"job_id", *job}});
    resetSearch();
    notify("Search cancelled.");
    draw();
}
void Window::engineResult(const json &msg) {
    auto type = str(msg, "type");
    if (!job || msg.at("job_id") != *job || !jobGame || msg.at("gid") != *jobGame)
        return;
    const bool analysis = postGame;
    resetSearch();
    if (analysis && (!m.reviewing || m.ply != jobPly || m.study))
        return;
    if (!analysis && (!m.running() || msg.at("revision") != m.state.game->revision))
        return;
    if (!msg.value("success", false)) {
        notify(title(str(msg, "error", "Search failed")), true);
        return;
    }
    auto best = str(msg, "bestmove");
    if (type == "hint_result")
        hint = best.toStdString();
    if (!best.isEmpty())
        analysisText = "Best move   " + best;
    if (msg.contains("info") && msg["info"].is_object()) {
        auto &info = msg["info"];
        auto &sc = info.at("score");
        if (sc.is_object()) {
            QString value = str(sc, "type") == "mate"
                                ? "M" + QString::number(sc["value"].get<int>())
                                : QString::number(sc["value"].get<double>() / 100, 'f', 2);
            auto bound = str(sc, "bound");
            if (bound != "exact")
                value = (bound == "lowerbound" ? "≥ " : "≤ ") + value;
            analysisText += "    White   " + value + "    Depth " + num(info.at("depth"));
        }
        if (info.contains("pv") && info["pv"].is_array()) {
            analysisText += "\nPV   ";
            int count = 0;
            for (auto &mv : info["pv"]) {
                if (count++ == 8)
                    break;
                analysisText += q(mv.get<std::string>()) + "  ";
            }
        }
    }
    notify("Stockfish search complete.");
}
void Window::onEvent(const json &msg) {
    auto type = str(msg, "type");
    if (type == "offline" || type == "force_logout" || (type == "logout" && msg.value("success", false))) {
        clearAccount();
        if (type == "logout")
            notify("Signed out.");
        else
            notify(type == "offline" ? "Connection lost. Check the address and port, then sign in."
                                     : "Signed out because this account was opened elsewhere.",
                   true);
        return;
    }
    if (type == "reconnecting") {
        m.apply(msg);
        resetSearch();
        reconnecting = true;
        notify("Reconnecting   ·   Attempt " + num(msg["attempt"]));
        draw();
        return;
    }
    bool auth = type == "guest_login" || type == "login" || type == "register" || type == "resume";
    if (auth || type == "error")
        connecting = false;
    if (type == "evaluation_result" || type == "post_game_analysis_result" || type == "hint_result") {
        engineResult(msg);
        draw();
        return;
    }
    if (type == "game_storage") {
        auto update = title(str(msg, "status"));
        if (m.state.game && m.state.game->gid == msg.at("gid"))
            saveStatus = update;
        notify("Game #" + num(msg["gid"]) + "   ·   " + update, !msg.value("success", false));
        if (m.registered) {
            if (page == History)
                loadPage(0);
            else
                request("get_profile");
        }
        draw();
        return;
    }
    const auto oldRoom = m.state.rid;
    const bool hadRoom = m.state.room.is_object();
    auto oldRevision = m.state.game ? m.state.game->revision : 0;
    bool wasPlaying = bool(m.state.game);
    Id oldGame = wasPlaying ? m.state.game->gid : 0;
    m.apply(msg);
    if (!msg.value("success", true)) {
        if (type == "request_hint" || type == "request_evaluation" || type == "analyze_record" ||
            type == "request_post_game_analysis")
            resetSearch();
        auto err = str(msg, "error", "Request failed");
        if (err == "invalid_or_taken")
            err = "Check the account format or choose another username.";
        else if (err == "invalid_credentials")
            err = "Incorrect username or password.";
        else if (err == "game_not_accessible" && type.startsWith("get_game") && !m.running())
            return;
        notify(title(err), true);
        draw();
        return;
    }
    if (type == "register") {
        notify("Account created. Enter your password to sign in.");
        edit("password")->setFocus();
        draw();
        return;
    }
    if (auth) {
        reconnecting = false;
        if (type == "guest_login")
            m.state.username = edit("username")->text().trimmed().toStdString();
        notify(type == "resume" ? "Reconnected. Syncing the board…" : "Signed in. Loading your session…");
        draw();
        return;
    }
    if (type == "get_session_state") {
        if (m.running())
            flip = m.state.my_role() == ncc::Role::BLACK;
        if (m.state.rid)
            refreshMembers();
        if (m.running())
            request("list_players");
        navigate(m.running() ? Game : m.state.rid ? Room : Lobby);
        notify("Connected as " + q(m.state.username));
        return;
    }
    if (type == "list_rooms" || type == "list_players" || type == "get_profile") {
        if (page == Lobby)
            drawLobby();
        if (page == History)
            drawLists();
        if (type == "list_players")
            clocks();
        return;
    }
    if (type == "get_leaderboard" || type == "get_history") {
        if (type == "get_leaderboard")
            leaderboard = msg;
        else
            history = msg;
        if (page == Ranking || page == History)
            drawLists();
        return;
    }
    if (type == "get_record") {
        if (page != History)
            return;
        if (msg.at("from_ply") == 0)
            loading = msg;
        else {
            if (!loading.is_object() || msg["record_id"] != loading["record_id"] ||
                msg["from_ply"] != loading["history"].size())
                return;
            for (auto &x : msg["history"])
                loading["history"].push_back(x);
        }
        if (loading["history"].size() < loading["ply"].get<size_t>()) {
            request("get_record",
                    {{"record_id", loading.at("record_id")}, {"from_ply", loading["history"].size()}});
        } else {
            showRecord(loading);
            loading = nullptr;
        }
        return;
    }
    if (type == "room_state" || type == "get_room_state") {
        if (!m.state.pid || reconnecting)
            return;
        if (!hadRoom || m.state.rid != oldRoom) {
            application.reset();
            unread = 0;
            applicants = json::array();
            get<QPlainTextEdit>("chat")->clear();
            get<QTabWidget>("roomTabs")->setCurrentIndex(0);
            box("ownerMode")->setCurrentText(title(str(msg, "mode")));
            box("ownerTime")
                ->setCurrentIndex(box("ownerTime")->findData(msg.at("settings").at("minutes").get<int>()));
            get<QCheckBox>("ownerRated")->setChecked(msg.at("settings").at("rated").get<bool>());
            navigate(Room);
        }
        refreshMembers();
    }
    if (type == "get_pending_requests" && m.state.rid && msg.at("rid") == *m.state.rid)
        applicants = msg.at("requests");
    if (type == "join_request" || type == "join_request_cancelled" || type == "approve_join_request" ||
        type == "reject_join_request") {
        request("get_pending_requests");
        if (type == "join_request")
            notify("Join request from " + str(msg, "username") + "   ·   Open Host to review.");
    }
    if (type == "request_join_room" || (type == "spectate_player" && msg.value("pending", false))) {
        const auto &t = msg.at("rid");
        application = t.get<Id>();
        notify("Waiting for room approval.");
    }
    if (type == "cancel_join_request" || type == "join_request_rejected" ||
        type == "join_request_approved") {
        application.reset();
        notify(title(type));
    }
    if (type == "leave_room") {
        unread = 0;
        application.reset();
        navigate(Lobby);
        return;
    }
    if (type == "chat_message") {
        get<QPlainTextEdit>("chat")->appendPlainText(str(msg, "username") + "   ·   " +
                                                     str(msg, "message"));
        if (page != Room || get<QTabWidget>("roomTabs")->currentIndex() != 2)
            ++unread;
    }
    if (type == "game_started") {
        rematch.reset();
        application.reset();
        saveStatus.clear();
        resetSearch();
        notify("Game started.");
    }
    if (type == "game_state" || type == "get_game_state" || type == "game_finished") {
        if (m.state.game && (!wasPlaying || m.state.game->gid != oldGame)) {
            flip = m.state.my_role() == ncc::Role::BLACK;
            request("list_players");
            navigate(Game);
        }
        if (m.state.game && oldRevision != m.state.game->revision && !postGame)
            resetSearch();
    }
    if (type == "move_made" && !postGame)
        resetSearch();
    if (type == "game_finished") {
        if (!m.reviewing)
            resetSearch();
        saveStatus = m.registered && m.participant() ? title(str(msg, "storage")) : "";
        notify(score(msg.at("result")) + "   ·   " + title(str(msg.at("result"), "reason")));
        if (!m.reviewing)
            navigate(Game);
    }
    if (type == "request_hint" || type == "request_evaluation" || type == "request_post_game_analysis" ||
        type == "analyze_record") {
        if (waitingEngine)
            job = msg.at("job_id").get<Id>();
        else
            request(type == "request_hint" || type == "request_evaluation" ? "cancel_assistance"
                                                                           : "cancel_post_game_analysis",
                    {{"job_id", msg["job_id"]}});
    }
    if (type == "join_matchmaking") {
        application.reset();
        if (!m.running())
            notify("Waiting for an opponent…");
    }
    if (type == "leave_matchmaking" || type == "matchmaking_failed")
        notify(title(type));
    if (type == "request_rematch")
        notify("Rematch invitation sent.");
    if (type == "rematch_request") {
        rematch = msg.at("gid").get<Id>();
        notify(str(msg, "username") + " invited you to play again.");
        navigate(Game);
    }
    if (type == "rematch_rejected" || type == "rematch_cancelled" || type == "respond_rematch") {
        rematch.reset();
        notify(title(type));
    }
    if (type == "daily_arena_result")
        notify("Daily arena result   ·   " + name(msg.at("champion")));
    draw();
}
void Window::draw() {
    bool signedIn = bool(m.state.pid);
    bool busy = m.running() || m.state.rid || m.state.in_matchmaking;
    lab("light")->setText(reconnecting ? "●  RECONNECTING"
                          : connecting ? "●  CONNECTING"
                          : signedIn   ? "●  ONLINE"
                                       : "●  OFFLINE");
    get<QWidget>("nav")->setVisible(signedIn);
    btn("logout")->setVisible(signedIn);
    btn("logout")->setEnabled(!busy && !reconnecting);
    lab("identity")->setText(signedIn ? q(m.state.username) + (m.registered ? "" : "  ·  guest") : "");
    for (auto id : {"login", "register", "guest"})
        btn(id)->setEnabled(!connecting);
    for (auto id : {"username", "password", "host", "port"})
        get<QWidget>(id)->setEnabled(!connecting);
    panels->setEnabled(!reconnecting);
    get<QWidget>("nav")->setEnabled(!reconnecting);
    btn("boardNav")->setEnabled(bool(m.state.rid) || bool(m.state.game));
    btn("lobbyNav")->setEnabled(!m.running() && !m.state.rid);
    btn("historyNav")->setEnabled(!busy && m.registered);
    btn("trainNav")->setEnabled(!busy);
    btn("rankNav")->setEnabled(!busy);
    btn("lobbyNav")->setChecked(page == Lobby);
    btn("trainNav")->setChecked(page == Training);
    btn("boardNav")->setChecked(page == Room || page == Game || page == Review);
    btn("rankNav")->setChecked(page == Ranking);
    btn("historyNav")->setChecked(page == History);
    if (page == Lobby)
        drawLobby();
    if (page == Room)
        drawRoom();
    if (page == Game)
        drawGame();
    if (page == History || page == Ranking)
        drawLists();
    if (page == Review)
        drawReview();
    bool show = page == Game || page == Review || (page == Room && m.running());
    int which = -1;
    if (show && !reconnecting) {
        if (m.study)
            which = 2;
        else if (m.livePlayer() && !m.browsing())
            which = m.state.my_role() == ncc::Role::WHITE ? 0 : 1;
    }
    if (show)
        board->display(m.board(), which, flip, m.lastMove(), m.state.premove.value_or(""),
                       m.reviewing ? "" : hint);
    else {
        chess::Board preview;
        for (auto u : {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6"})
            ncc::apply_uci(preview, u);
        board->display(preview, -1, flip, "a7a6");
    }
    clocks();
}
void Window::clocks() {
    bool active =
        (page == Game || page == Review || (page == Room && m.running())) && (m.state.game || m.reviewing);
    bool turn = m.reviewing ? m.board().sideToMove() == chess::Color::WHITE
                            : (m.state.game && m.state.game->white_turn());
    for (int i = 0; i < 2; ++i) {
        bool white = i != 0, top = white == flip;
        auto clock = lab(top ? "topClock" : "bottomClock");
        auto who = lab(top ? "topPlayer" : "bottomPlayer");
        if (!active) {
            clock->hide();
            who->setText(top ? "OPENING STUDY    /    01" : "Ruy Lopez   ·   Morphy Defense");
            if (page == Room) {
                auto &r = m.state.room;
                who->setText(top ? "Waiting for players" : str(r, "name"));
            }
            continue;
        }
        QString player;
        if (m.reviewing && m.record.contains("white_player"))
            player = str(m.record.at(white ? "white_player" : "black_player"), "name");
        else if (m.state.game) {
            auto pid = white ? m.state.game->white : m.state.game->black;
            player = pid ? name(*pid) : "Stockfish";
        }
        who->setText((white ? "○  White    " : "●  Black    ") + player.left(26));
        clock->show();
        bool unlimited =
            m.reviewing ? m.record.at("settings").value("minutes", 0) == 0 : m.state.game->minutes == 0;
        clock->setText(unlimited ? "∞" : q(ncc::format_ms(m.remaining(white))));
        bool focus = white == turn && (m.reviewing || m.running());
        QString current = focus ? "background:#d4edac;color:#193426;" : "background:#273936;color:#e4edea;";
        if (clock->styleSheet() != current)
            clock->setStyleSheet(current);
    }
}
void Window::drawLobby() {
    if (!m.state.pid)
        return;
    auto t = table("rooms");
    auto prev = selected(t);
    t->setRowCount(0);
    for (auto &r : m.state.rooms) {
        add(t,
            {str(r, "name"), title(str(r, "mode")), num(r.at("player_count")) + "/2",
             r["is_private"] == true ? "Private" : "Open"},
            r.at("rid"), "Room #" + num(r.at("rid")) + "   ·   " + num(r.at("member_count")) + " inside");
    }
    restore(t, prev);
    filtered(t, edit("roomQuery")->text());
    lab("emptyRooms")->setVisible(!t->rowCount());
    lab("emptyRooms")->setText("No rooms yet. Create one or find a match.");
    t = table("players");
    prev = selected(t);
    t->setRowCount(0);
    for (auto &p : m.players) {
        add(t,
            {str(p, "username") + (p.at("pid") == *m.state.pid ? " (you)" : ""), title(str(p, "status")),
             p.at("spectatable") == true ? (p.at("requires_approval") == true ? "Request" : "Live") : "—"},
            p.at("pid"));
    }
    restore(t, prev);
    filtered(t, edit("playerQuery")->text());
    auto queued = m.state.in_matchmaking;
    btn("match")->setText(queued ? "Cancel search" : "Find match");
    box("matchTime")->setEnabled(!queued);
    get<QTabWidget>("browseTabs")->setEnabled(!queued);
    btn("withdraw")->setVisible(bool(application));
    get<QCheckBox>("matchRated")->setEnabled(!queued && m.registered);
    get<QCheckBox>("createRated")->setEnabled(m.registered);
    QString summary = "Guest session   ·   Unrated play";
    if (m.registered) {
        summary = "";
        if (m.profile.is_object())
            for (auto cat : {"bullet", "blitz", "rapid"}) {
                auto &r = m.profile.at("ratings").at(cat);
                summary += title(cat) + "  " + num(r.at("rating")) + "     ";
            }
        if (m.profile.is_object() && m.profile.value("pending", false))
            summary += "   Saving…";
    }
    lab("summary")->setText(queued ? "Searching for an opponent…" : summary.trimmed());
}
void Window::refreshMembers() {
    auto &r = m.state.room;
    if (!r.is_object())
        return;
    for (auto key : {"nextOwner", "first", "second"}) {
        auto c = box(key);
        auto prev = c->currentData();
        c->clear();
        for (auto &u : r.at("members")) {
            if (key == std::string("nextOwner") && u["pid"] == r["owner"])
                continue;
            c->addItem(str(u, "username"), QVariant::fromValue(u["pid"].get<qulonglong>()));
        }
        int idx = c->findData(prev);
        if (idx >= 0)
            c->setCurrentIndex(idx);
        else if (key == std::string("second") && c->count() > 1)
            c->setCurrentIndex(1);
    }
}
void Window::drawRoom() {
    auto &r = m.state.room;
    if (!r.is_object() || !m.state.pid)
        return;
    auto pid = *m.state.pid;
    bool owner = r.at("owner") == pid;
    if (!owner)
        applicants = json::array();
    QString mode = str(r, "mode");
    auto tabs = get<QTabWidget>("roomTabs");
    tabs->setTabEnabled(1, owner);
    if (!owner && tabs->currentIndex() == 1)
        tabs->setCurrentIndex(0);
    tabs->setTabText(1, applicants.empty() ? "Host" : "Host (" + QString::number(applicants.size()) + ")");
    tabs->setTabText(2, unread ? "Chat (" + QString::number(unread) + ")" : "Chat");
    lab("roomTitle")->setText(str(r, "name").left(40));
    auto &settings = r.at("settings");
    bool rated = settings["rated"].get<bool>();
    lab("roomInfo")
        ->setText(title(mode) + "   ·   " + num(settings.at("minutes")) + " min   ·   " +
                  (rated ? "Rated" : "Unrated") + "   ·   " +
                  (r["is_private"] == true ? "Private" : "Public") + "   ·   #" + num(r["rid"]));
    auto t = table("members");
    t->setRowCount(0);
    bool seated = false, ready = false, queued = false;
    for (auto &u : r.at("members")) {
        auto id = u.at("pid");
        QString role = "Spectator", state = u["online"] == true ? "Online" : "Offline";
        for (auto &p : r.at("players"))
            if (p["pid"] == id) {
                role = "Player";
                if (u["online"] == true)
                    state = m.running() ? "Playing" : p["ready"] == true ? "Ready" : "Waiting";
                if (id == pid) {
                    seated = true;
                    ready = p["ready"].get<bool>();
                }
            }
        if (id == r["owner"])
            role += "  ·  Host";
        add(t, {name(id), role, state}, id);
    }
    QStringList line;
    for (auto &id : r.at("waiting_queue")) {
        line << name(id);
        if (id == pid)
            queued = true;
    }
    bool queueMode = mode == "arena" || mode == "rotation";
    lab("queueInfo")->setVisible(queueMode || (rated && !m.registered));
    lab("queueInfo")
        ->setText(rated && !m.registered ? "Guests can watch this rated game."
                                         : "Queue   ·   " + (line.empty() ? "Empty" : line.join("  →  ")));
    lab("arenaInfo")->setVisible(r.at("arena").is_object());
    if (r["arena"].is_object()) {
        auto &a = r["arena"];
        auto member = [&](const char *key) { return a[key].is_null() ? QString("—") : name(a[key]); };
        lab("arenaInfo")
            ->setText("Champion   " + member("champion") + "   ·   Streak " + num(a.at("win_streak")) +
                      "   ·   Defenses " + num(a.at("total_defenses")) + "\nDaily best   " +
                      member("daily_champion") + "  " + num(a.at("daily_highest_streak")) +
                      "   ·   Record   " + member("record_holder") + "  " +
                      num(a.at("highest_win_streak")));
    }
    btn("seat")->setVisible(!seated && mode == "casual" && !m.running());
    btn("seat")->setEnabled(!rated || m.registered);
    btn("stand")->setVisible(seated);
    btn("queue")->setVisible(queueMode && !seated && !queued);
    btn("queue")->setEnabled(!rated || m.registered);
    btn("unqueue")->setVisible(queueMode && queued);
    btn("ready")->setVisible(seated && !m.running());
    btn("ready")->setEnabled(!rated || m.registered);
    btn("ready")->setProperty("ready", ready);
    btn("ready")->setText(ready ? "Cancel ready" : "Ready");
    btn("roomLive")->setVisible(m.running());
    btn("roomReview")->setVisible(!m.running() && m.finished.is_object());
    get<QWidget>("assignment")->setVisible(mode == "manual" && owner && !m.running());
    for (auto key : {"ownerMode", "ownerTime", "ownerRated", "setMode", "settings"})
        get<QWidget>(key)->setEnabled(mode != "arena" && !m.running());
    get<QWidget>("approval")->setVisible(r["is_private"] == true);
    t = table("requests");
    auto prev = selected(t);
    t->setRowCount(0);
    t->setVisible(r["is_private"] == true);
    for (auto &u : applicants)
        add(t, {str(u, "username"), u["online"] == true ? "Yes" : "No"}, u.at("pid"));
    restore(t, prev);
}
void Window::drawGame() {
    if (!m.state.game)
        return;
    auto &g = *m.state.game;
    bool done = g.finished();
    bool active = m.livePlayer();
    bool train = g.training.is_object();
    bool assisted = str(g.training, "mode") == "assisted";
    QString heading = train             ? assisted ? "Assisted practice" : "AI challenge"
                      : m.participant() ? g.rated ? "Rated match" : "Casual match"
                                        : "Spectating";
    lab("gameTitle")->setText(heading);
    QString turn = g.white_turn() ? "White to move" : "Black to move";
    if (done)
        turn = score(g.result) + "    " + title(str(g.result, "reason"));
    else if (active)
        turn += m.state.my_turn() ? "    ·    Your turn" : "    ·    Opponent’s turn";
    else
        turn += "    ·    Read only";
    lab("turn")->setText(turn);
    QString detail = QString("Game #%1    ·    ").arg(g.gid) +
                     (g.minutes ? QString::number(g.minutes) + " min" : "Unlimited");
    if (train)
        detail += "    ·    Level " + num(g.training.at("difficulty"));
    if (done && !saveStatus.isEmpty())
        detail += "    ·    " + saveStatus;
    if (m.finished.is_object() && done && m.finished["rating"].is_object())
        detail += "\n" + eloLine(m.finished["rating"]);
    lab("details")->setText(detail);
    auto t = table("moves");
    t->setRowCount(0);
    chess::Board pos;
    for (size_t i = 0; i < g.moves.size(); ++i) {
        auto san = ncc::to_san(pos, g.moves[i]);
        ncc::apply_uci(pos, g.moves[i]);
        if (i % 2 == 0)
            t->insertRow(t->rowCount());
        t->setItem(int(i / 2), int(i % 2), new QTableWidgetItem(q(san)));
    }
    t->scrollToBottom();
    auto offer = !g.draw_offer.is_null() && m.state.pid;
    bool incoming = offer && g.draw_offer != *m.state.pid;
    lab("moveStatus")
        ->setText(offer                       ? (incoming ? "Opponent offers a draw." : "Draw offered.")
                  : m.state.premove           ? "Premove   " + q(*m.state.premove)
                  : m.state.pending_move      ? "Waiting for confirmation…"
                  : !m.participant() && !done ? "Analyze a copy while the live game continues."
                                              : QString::number(g.moves.size()) + " half-moves");
    btn("cancelPre")->setVisible(bool(m.state.premove));
    get<QWidget>("trainingActions")->setVisible(active && assisted);
    btn("hint")->setEnabled(!waitingEngine && m.state.my_turn());
    btn("evaluate")->setEnabled(!waitingEngine && m.state.my_turn());
    btn("undo")->setEnabled(!g.moves.empty());
    get<QWidget>("search")->setVisible(waitingEngine);
    btn("stopAI")->setVisible(waitingEngine);
    lab("hintInfo")->setVisible(!analysisText.isEmpty() && !done && assisted);
    lab("hintInfo")->setText(analysisText);
    get<QWidget>("drawActions")->setVisible(active && !train && !incoming);
    btn("offer")->setEnabled(!offer);
    get<QWidget>("answerDraw")->setVisible(active && !train && incoming);
    get<QWidget>("answerRematch")->setVisible(done && bool(rematch));
    btn("again")->setVisible(done && m.participant() && !m.state.rid && !rematch);
    btn("resign")->setVisible(active);
    btn("branch")->setVisible(!done && !m.participant() && g.moves_complete);
    btn("review")->setVisible(done && m.finished.is_object());
    btn("toRoom")->setVisible(bool(m.state.rid));
    btn("toChat")->setVisible(bool(m.state.rid));
    btn("toChat")->setText(unread ? "Chat (" + QString::number(unread) + ")" : "Chat");
    btn("toLobby")->setVisible(done && !m.state.rid);
}
void Window::drawLists() {
    bool rank = page == Ranking;
    auto &list = rank ? leaderboard : history;
    auto t = table(rank ? "ranks" : "games");
    if (!rank) {
        QStringList stats;
        if (m.profile.is_object() && m.profile.contains("stats")) {
            for (auto &[k, s] : m.profile.at("stats").items())
                stats << kindName(q(k)) + "   " + num(s["wins"]) + "W  " + num(s["draws"]) + "D  " +
                             num(s["losses"]) + "L";
        }
        lab("statistics")->setText(stats.isEmpty() ? "No completed games yet." : stats.join("    ·    "));
        btn("retry")->setVisible(m.profile.is_object() && m.profile.value("pending", false));
    }
    if (!list.is_object())
        return;
    auto prev = selected(t);
    t->setRowCount(0);
    if (!rank)
        lab("selectedGame")->clear();
    for (auto &r : list.at("rows")) {
        if (rank)
            add(t,
                {num(r.at("rank")) + "    " + str(r, "username"), num(r.at("rating")), num(r.at("games"))},
                r.at("rank"));
        else
            add(t,
                {str(r, r["as_white"] == true ? "black" : "white"), kindName(str(r, "kind")), score(r),
                 r["rated"] == true ? signedNumber(r.at("delta")) : "—"},
                r.at("record_id"));
    }
    restore(t, prev);
    if (!rank && !selected(t) && t->rowCount())
        t->selectRow(0);
    int offset = list.at("offset");
    btn(rank ? "rankPrev" : "histPrev")->setEnabled(offset > 0);
    btn(rank ? "rankNext" : "histNext")->setEnabled(list.value("more", false));
    lab(rank ? "rankPage" : "histPage")
        ->setText(t->rowCount() ? QString("Page %1").arg(offset / 15 + 1) : "No results");
    if (!rank)
        btn("openGame")->setEnabled(t->rowCount() > 0);
}
void Window::drawReview() {
    if (!m.reviewing)
        return;
    auto &r = m.record;
    bool saved = r.contains("record_id");
    bool spectator = !saved && !m.participant();
    bool trial = bool(m.study);
    lab("replayTitle")
        ->setText(trial         ? "Local variation   ·   No moves sent"
                  : m.running() ? "Spectator copy   ·   Live play continues"
                                : score(r["result"]) + "   ·   " + title(str(r["result"], "reason")));
    QString info;
    if (saved) {
        info = kindName(str(r, "kind")) + "    ·    " + str(r.at("white_player"), "name") + " vs " +
               str(r.at("black_player"), "name");
        if (str(r, "kind") == "assisted")
            info += "\nUndo " + num(r["undos"]) + "   ·   Hints " + num(r["hints"]) +
                    "   ·   Evaluations " + num(r["evaluations"]);
        if (r["rating"].is_object())
            info += "\n" + eloLine(r["rating"]);
    } else
        info = trial ? "Undo or redo your line. Return to the live board at any time."
                     : "Use the slider or arrow keys to visit a position.";
    lab("replayMeta")->setText(info);
    auto slider = get<QSlider>("ply");
    QSignalBlocker block(slider);
    slider->setRange(0, int(m.count()));
    slider->setValue(int(m.ply));
    auto u = m.ply ? str(r["history"][m.ply - 1], "uci") : "Starting position";
    lab("stepText")->setText(QString("Ply %1 / %2     ·     ").arg(m.ply).arg(m.count()) + u);
    for (auto id : {"prev", "firstMove"})
        btn(id)->setEnabled(m.ply > 0);
    for (auto id : {"next", "lastMove"})
        btn(id)->setEnabled(m.ply < m.count());
    btn("variation")->setText(trial ? "Reset line" : "Try a line");
    btn("variation")->setEnabled(!waitingEngine);
    btn("studyUndo")->setVisible(trial);
    btn("studyRedo")->setVisible(trial);
    btn("studyUndo")->setEnabled(trial && m.study->cursor);
    btn("studyRedo")->setEnabled(trial && m.study->cursor < m.study->line.size());
    QString text;
    if (trial)
        for (size_t i = 0; i < m.study->cursor; ++i)
            text += q(m.study->line[i]) + "  ";
    lab("variationText")->setText(text.right(120));
    lab("analysisText")->setText(trial ? "" : analysisText);
    btn("analyze")->setVisible(!trial && !waitingEngine && !m.running() && !spectator);
    get<QWidget>("analysisProgress")->setVisible(waitingEngine);
    btn("cancelAnalysis")->setVisible(waitingEngine);
    btn("back")->setText(saved         ? "Back to history"
                         : m.running() ? "Return to live"
                         : m.state.rid ? "Back to room"
                                       : "Back to result");
}
} // namespace arena
