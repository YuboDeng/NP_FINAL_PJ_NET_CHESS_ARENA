#include "application.hpp"
#include <iostream>
#include <exception>
#include <signal.h>
#include <system_error>
#include <cerrno>

int main() {
    try {
        // ignore sigpipe
        struct sigaction sa{};

        sa.sa_handler = SIG_IGN;

        sigemptyset(&sa.sa_mask);

        sa.sa_flags = 0;

        if (sigaction(SIGPIPE, &sa, nullptr) == -1) {
            throw std::system_error(
                errno,
                std::generic_category(),
                "sigaction SIGPIPE"
            );
        }

        application server(8080);

        std::cout << "Server initialized successfully\n";

        server.run();
    }
    catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }

    return 0;
}