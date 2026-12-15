#include "board.hpp"
#include <QPainterPath>
#include <QMouseEvent>
#include <QMenu>
#include <QPointer>
#include <cmath>

namespace arena {
namespace {
std::string coord(int i) {
    return {char('a' + i % 8), char('1' + i / 8)};
}
int index(const std::string &s) {
    return (s.at(1) - '1') * 8 + (s.at(0) - 'a');
}
bool marked(int sq, const std::string &uci) {
    return uci.size() >= 4 && (coord(sq) == uci.substr(0, 2) || coord(sq) == uci.substr(2, 2));
}
} // namespace
BoardWidget::BoardWidget(QWidget *parent) : QWidget(parent) {
    setMinimumSize(280, 280);
    setObjectName("chessBoard");
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}
int BoardWidget::unit() const {
    return std::max(1, std::min(width(), height()) / 8);
}
QRect BoardWidget::tile(int sq) const {
    int n = unit();
    if (flipped)
        sq = 63 - sq;
    return {(width() - 8 * n) / 2 + sq % 8 * n, (height() - 8 * n) / 2 + (7 - sq / 8) * n, n, n};
}
QPoint BoardWidget::squareCenter(const std::string &s) const {
    return tile(index(s)).center();
}
int BoardWidget::hit(QPoint p) const {
    for (int i = 0; i < 64; ++i)
        if (tile(i).contains(p))
            return i;
    return -1;
}
void BoardWidget::display(const chess::Board &b, int side, bool flip, const std::string &last,
                          const std::string &premove, const std::string &hint) {
    if (b.getFen() != board.getFen() || allowed != side || flipped != flip)
        choose(-1);
    board = b;
    allowed = side;
    flipped = flip;
    previous = last;
    pending = premove;
    tip = hint;
    update();
}
bool BoardWidget::own(int sq) const {
    if (sq < 0 || allowed < 0)
        return false;
    auto piece = board.at(chess::Square(sq));
    auto color = allowed == 2 ? board.sideToMove() : (allowed ? chess::Color::BLACK : chess::Color::WHITE);
    return piece != chess::Piece::NONE && piece.color() == color;
}
void BoardWidget::choose(int sq) {
    selected = sq;
    drag = false;
    choices.clear();
    if (sq >= 0) {
        auto b = board;
        if (allowed != 2 && (b.sideToMove() == chess::Color::WHITE) != (allowed == 0))
            b.makeNullMove();
        for (auto &u : ncc::legal_ucis(b))
            if (u.substr(0, 2) == coord(sq))
                choices.push_back(u);
    }
    update();
}
void BoardWidget::drop(int dst) {
    if (dst < 0 || selected < 0) {
        choose(-1);
        return;
    }
    if (dst == selected) {
        drag = false;
        update();
        return;
    }
    std::string u = coord(selected) + coord(dst);
    auto p = board.at(chess::Square(selected));
    choose(-1);
    if (p.type() == chess::PieceType::PAWN && (dst < 8 || dst >= 56)) {
        auto menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        auto fen = board.getFen();
        auto original = allowed;
        for (auto [name, code] :
             {std::pair{"Queen", 'q'}, {"Rook", 'r'}, {"Bishop", 'b'}, {"Knight", 'n'}}) {
            menu->addAction(name, this, [this, fen, original, u, letter = code] {
                if (board.getFen() == fen && allowed == original && played)
                    played(u + letter);
            });
        }
        menu->popup(mapToGlobal(tile(dst).center()));
        return;
    }
    if (played)
        played(u);
}
void BoardWidget::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::RightButton) {
        choose(-1);
        if (cancel)
            cancel();
        return;
    }
    if (allowed < 0 || e->button() != Qt::LeftButton)
        return;
    origin = mouse = e->pos();
    int sq = hit(mouse);
    if (own(sq))
        choose(sq);
    else if (selected >= 0)
        drop(sq);
}
void BoardWidget::mouseMoveEvent(QMouseEvent *e) {
    mouse = e->pos();
    if ((e->buttons() & Qt::LeftButton) && selected >= 0 && (mouse - origin).manhattanLength() > 4) {
        drag = true;
        update();
    }
    setCursor(own(hit(mouse)) || selected >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
}
void BoardWidget::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && selected >= 0 && hit(e->pos()) != selected)
        drop(hit(e->pos()));
    drag = false;
    update();
}

// Original vector pieces. Sizes are in an 80-unit square.
void BoardWidget::paintPiece(QPainter &p, QRectF r, int type, bool white) {
    p.save();
    p.translate(r.topLeft());
    p.scale(r.width() / 80., r.height() / 80.);
    const QColor ink("#142725"), body = white ? QColor("#fffdf0") : QColor("#1a302d");
    const QColor trim = white ? ink : QColor("#a5c5b3");
    QPen outline(ink, 2.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(outline);
    p.setBrush(body);
    auto stripe = [&](double x, double y, double x2, double y2) {
        p.save();
        p.setPen(QPen(trim, 2.1, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x, y), QPointF(x2, y2));
        p.restore();
    };
    auto base = [&](int left) {
        QPainterPath q;
        q.moveTo(left + 4, 58);
        q.lineTo(76 - left, 58);
        q.lineTo(80 - left, 65);
        q.quadTo(81 - left, 68, 78 - left, 68);
        q.lineTo(left + 2, 68);
        q.quadTo(left - 1, 68, left, 65);
        q.closeSubpath();
        p.drawPath(q);
        stripe(left + 5, 59, 75 - left, 59);
    };
    QPainterPath q;
    switch (type) {
    case 0:
        q.moveTo(24, 59);
        q.cubicTo(24, 48, 33, 47, 33, 37);
        q.lineTo(47, 37);
        q.cubicTo(47, 47, 56, 48, 56, 59);
        q.closeSubpath();
        p.drawPath(q);
        p.drawEllipse(QRectF(28, 16, 24, 24));
        stripe(31, 40, 49, 40);
        base(20);
        break;
    case 1:
        q.moveTo(22, 60);
        q.cubicTo(24, 50, 42, 47, 39, 35);
        q.lineTo(21, 44);
        q.lineTo(15, 38);
        q.lineTo(28, 21);
        q.lineTo(32, 20);
        q.lineTo(33, 11);
        q.lineTo(42, 17);
        q.cubicTo(59, 18, 65, 36, 59, 60);
        q.closeSubpath();
        p.drawPath(q);
        p.setBrush(trim);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(32, 27), 2.3, 2.3);
        p.setPen(outline);
        p.setBrush(body);
        stripe(19, 37, 22, 36);
        stripe(48, 25, 53, 34);
        stripe(53, 34, 54, 45);
        base(16);
        break;
    case 2:
        p.drawEllipse(QRectF(35, 8, 10, 10));
        q.moveTo(40, 16);
        q.cubicTo(29, 24, 21, 33, 32, 45);
        q.lineTo(25, 58);
        q.lineTo(55, 58);
        q.lineTo(48, 45);
        q.cubicTo(59, 33, 51, 24, 40, 16);
        p.drawPath(q);
        stripe(47, 23, 38, 35);
        stripe(30, 45, 50, 45);
        base(16);
        break;
    case 3:
        q.moveTo(20, 16);
        for (auto a : QVector<QPointF>{{30, 16},
                                       {30, 24},
                                       {36, 24},
                                       {36, 16},
                                       {44, 16},
                                       {44, 24},
                                       {50, 24},
                                       {50, 16},
                                       {60, 16},
                                       {60, 30},
                                       {53, 36},
                                       {53, 52},
                                       {58, 59},
                                       {22, 59},
                                       {27, 52},
                                       {27, 36},
                                       {20, 30}})
            q.lineTo(a);
        q.closeSubpath();
        p.drawPath(q);
        stripe(26, 34, 54, 34);
        stripe(27, 52, 53, 52);
        base(16);
        break;
    case 4:
        q.moveTo(15, 24);
        q.lineTo(30, 37);
        q.lineTo(27, 18);
        q.lineTo(36, 34);
        q.lineTo(40, 14);
        q.lineTo(44, 34);
        q.lineTo(53, 18);
        q.lineTo(50, 37);
        q.lineTo(65, 24);
        q.lineTo(54, 48);
        q.lineTo(58, 59);
        q.lineTo(22, 59);
        q.lineTo(26, 48);
        q.closeSubpath();
        p.drawPath(q);
        for (auto a : QVector<QPointF>{{15, 24}, {27, 18}, {40, 14}, {53, 18}, {65, 24}})
            p.drawEllipse(a, 3.5, 3.5);
        stripe(26, 47, 54, 47);
        stripe(25, 52, 55, 52);
        base(15);
        break;
    case 5:
        p.setPen(QPen(ink, 4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(40, 9, 40, 26);
        p.drawLine(34, 15, 46, 15);
        p.setPen(outline);
        q.moveTo(40, 29);
        q.cubicTo(24, 16, 9, 33, 25, 48);
        q.lineTo(23, 59);
        q.lineTo(57, 59);
        q.lineTo(55, 48);
        q.cubicTo(71, 33, 56, 16, 40, 29);
        p.drawPath(q);
        stripe(40, 30, 40, 43);
        stripe(25, 47, 55, 47);
        stripe(25, 52, 55, 52);
        base(15);
        break;
    }
    p.restore();
}
void BoardWidget::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    QFont f("DejaVu Sans");
    f.setPixelSize(std::clamp(unit() / 6, 9, 14));
    f.setBold(true);
    p.setFont(f);
    const QColor light("#e6e7ce"), dark("#72a18c");
    auto piece = [&](int sq, QRectF rect) {
        auto v = board.at(chess::Square(sq));
        if (v == chess::Piece::NONE)
            return;
        paintPiece(p, rect, int(v.type()), v.color() == chess::Color::WHITE);
    };
    for (int i = 0; i < 64; ++i) {
        QRect r = tile(i);
        bool pale = (i % 8 + i / 8) % 2;
        QColor color = pale ? light : dark;
        if (marked(i, previous))
            color = pale ? QColor("#eff3a6") : QColor("#b0ca6b");
        if (marked(i, tip))
            color = QColor("#8bdcea");
        if (marked(i, pending))
            color = QColor("#e59c7d");
        if (i == selected)
            color = QColor("#d2e887");
        auto v = board.at(chess::Square(i));
        if (v.type() == chess::PieceType::KING && v.color() == board.sideToMove() && board.inCheck())
            color = QColor("#ed8173");
        p.fillRect(r, color);
        p.setPen(pale ? QColor("#497961") : QColor("#f6fae2"));
        if (i % 8 == (flipped ? 7 : 0))
            p.drawText(r.adjusted(3, 1, -1, 0), Qt::AlignLeft | Qt::AlignTop, QString::number(i / 8 + 1));
        if (i / 8 == (flipped ? 7 : 0))
            p.drawText(r.adjusted(0, 0, -3, -1), Qt::AlignRight | Qt::AlignBottom,
                       QString(QChar('a' + i % 8)));
        if (!drag || i != selected)
            piece(i, r);
        if (std::any_of(choices.begin(), choices.end(),
                        [i](const auto &u) { return u.substr(2, 2) == coord(i); })) {
            p.save();
            QColor c(18, 52, 42, 100);
            if (v == chess::Piece::NONE) {
                p.setPen(Qt::NoPen);
                p.setBrush(c);
                p.drawEllipse(r.center(), unit() / 7, unit() / 7);
            } else {
                p.setPen(QPen(c, 4));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(r.adjusted(4, 4, -4, -4));
            }
            p.restore();
        }
    }
    if (drag && selected >= 0)
        piece(selected, QRect(mouse - QPoint(unit() / 2, unit() / 2), QSize(unit(), unit())));
}
} // namespace arena
