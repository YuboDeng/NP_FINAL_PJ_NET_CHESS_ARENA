#pragma once
#include "arena_client.hpp"
#include <QWidget>
#include <QPainter>

namespace arena {
class BoardWidget final : public QWidget {
  public:
    explicit BoardWidget(QWidget *parent = nullptr);
    std::function<void(std::string)> played;
    std::function<void()> cancel;
    void display(const chess::Board &, int side, bool flip, const std::string &last,
                 const std::string &premove = "", const std::string &hint = "");
    QPoint squareCenter(const std::string &) const;
    QSize sizeHint() const override {
        return {600, 600};
    }
    static void paintPiece(QPainter &, QRectF, int type, bool white);

  protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

  private:
    chess::Board board;
    int allowed = -1; // -1 read only, 0 white, 1 black, 2 local study
    bool flipped = false, drag = false;
    std::string previous, pending, tip;
    int selected = -1;
    QPoint origin, mouse;
    std::vector<std::string> choices;
    int unit() const;
    QRect tile(int square) const;
    int hit(QPoint) const;
    bool own(int square) const;
    void choose(int square);
    void drop(int);
};
} // namespace arena
