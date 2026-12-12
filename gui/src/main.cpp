#include "window.hpp"
#include <QApplication>
#include <QStyleFactory>
#include <iostream>
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setStyle(QStyleFactory::create("Fusion"));
    QString host = "127.0.0.1";
    int port = 8080;
    for (int i = 1; i < argc; ++i) {
        auto arg = QString::fromLocal8Bit(argv[i]);
        if (arg == "--host" && i + 1 < argc)
            host = QString::fromLocal8Bit(argv[++i]);
        else if (arg == "--port" && i + 1 < argc)
            port = QString::fromLocal8Bit(argv[++i]).toInt();
        else {
            std::cout << "Usage: arena [--host IP] [--port 8080]\n";
            return arg == "--help" ? 0 : 1;
        }
    }
    if (port < 1 || port > 65535)
        return 1;
    arena::Online link;
    arena::Window window(link, host, port);
    window.show();
    return app.exec();
}
