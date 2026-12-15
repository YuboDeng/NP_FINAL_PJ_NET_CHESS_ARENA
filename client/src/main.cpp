// NetChess Arena text client.
// One select() loop over: stdin (commands), the server socket, and the Stockfish pipe.
// Works without a server for local AI games, replay and analysis.

#include <chrono>
#include <iostream>
#include <unistd.h>

#include "app.hpp"

using namespace ncc;
using std::string;

namespace {

void usage(const char *argv0) {
    std::cerr << "usage: " << argv0
              << " [--host H] [--port P] [--name NAME] [--engine PATH] [--no-engine] [--offline]\n"
                 "        [--json] [--no-reconnect] [--stay] [--no-board]\n";
}

}  // namespace

int main(int argc, char **argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        string a = argv[i];
        auto next = [&]() -> string {
            if (i + 1 >= argc) { usage(argv[0]); std::exit(2); }
            return argv[++i];
        };
        if (a == "--host") o.host = next();
        else if (a == "--port") o.port = static_cast<std::uint16_t>(std::stoi(next()));
        else if (a == "--name") o.name = next();
        else if (a == "--engine") o.engine_path = next();
        else if (a == "--no-engine") o.use_engine = false;
        else if (a == "--offline") o.offline = true;
        else if (a == "--json") o.print_json = true;
        else if (a == "--no-reconnect") o.reconnect = false;
        else if (a == "--stay") o.exit_on_eof = false;
        else if (a == "--no-board") o.show_board = false;
        else { usage(argv[0]); return 2; }
    }

    App app(o);  // --name logs in automatically after connecting
    app.start();

    bool stdin_open = true;
    string stdin_buf;
    while (true) {
        // After stdin ends (piped script), linger briefly so the last replies are printed.
        if (!stdin_open && app.idle() && app.opt.exit_on_eof && !app.busy_engine() &&
            Clock::now() - app.last_cmd > std::chrono::milliseconds(500))
            break;

        bool ready = false;
        if (!app.step(100, stdin_open ? STDIN_FILENO : -1, &ready)) break;
        if (!ready) continue;

        char buf[4096];
        ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
        if (n <= 0) stdin_open = false;
        else {
            stdin_buf.append(buf, static_cast<std::size_t>(n));
            std::size_t nl;
            while ((nl = stdin_buf.find('\n')) != string::npos) {
                app.submit(stdin_buf.substr(0, nl));
                stdin_buf.erase(0, nl + 1);
            }
        }
        if (!stdin_open && !stdin_buf.empty()) { app.submit(stdin_buf); stdin_buf.clear(); }
    }
    app.shutdown();
    return 0;
}
