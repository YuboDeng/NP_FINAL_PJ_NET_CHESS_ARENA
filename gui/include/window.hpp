#pragma once
#include "board.hpp"
#include <QWidget>
#include <QLabel>
#include <QVBoxLayout>
#include <QStackedWidget>
#include <QPushButton>
#include <QLineEdit>
#include <QComboBox>
#include <QTabWidget>
#include <QCheckBox>
#include <QTableWidget>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QSlider>
#include <QTimer>
#include <QProgressBar>

namespace arena {
class Window : public QWidget {
  public:
    explicit Window(Endpoint &endpoint, QString host = "127.0.0.1", int port = 8080);
    ~Window() override;
    const Model &model() const {
        return m;
    }

  private:
    enum Page { Login, Lobby, Training, Room, Game, Ranking, History, Review };
    Endpoint &client;
    Model m;
    Page page = Login;
    QStackedWidget *panels;
    BoardWidget *board;
    QVBoxLayout *panel(Page page, QString title, QString caption);
    void buildLogin(QString, int);
    void buildLobby();
    void buildRoom();
    void buildGame();
    void buildTraining();
    void buildLists();
    void buildReview();
    void navigate(Page p);
    void onEvent(const json &);
    void draw();
    void clocks();
    void drawRoom();
    void drawGame();
    void drawLists();
    void drawLobby();
    void drawReview();
    void startAuth(std::string action);
    void request(std::string type, json payload = json::object());
    void gameAction(std::string type, json payload = json::object());
    void confirm(QString text, std::function<void()> callback);
    void leave(std::string type);
    void loadPage(int offset);
    void notify(QString text, bool problem = false);
    QString name(const json &pid) const;
    void analyze();
    void engineResult(const json &);
    void cancelSearch();
    void resetSearch();
    void showRecord(json);
    void refreshLobby();
    void selectRoom();
    void refreshMembers();
    void clearAccount();
    bool flip = false, connecting = false, reconnecting = false, waitingEngine = false, postGame = false;
    json applicants = json::array(), leaderboard = nullptr, history = nullptr, loading = nullptr;
    std::optional<Id> application, rematch, job, jobGame;
    size_t jobPly = 0;
    std::string hint;
    QString analysisText, saveStatus;
    int unread = 0;
    QTimer pump, clockTick, refresh;
    template <typename T> T *get(const char *id) const {
        return findChild<T *>(QString::fromLatin1(id));
    }
    QPushButton *btn(const char *id) const {
        return get<QPushButton>(id);
    }
    QLabel *lab(const char *id) const {
        return get<QLabel>(id);
    }
    QComboBox *box(const char *id) const {
        return get<QComboBox>(id);
    }
    QLineEdit *edit(const char *id) const {
        return get<QLineEdit>(id);
    }
    QTableWidget *table(const char *id) const {
        return get<QTableWidget>(id);
    }
    QPushButton *action(QString, const char *, std::function<void()>, const char *style = "");
};
} // namespace arena
