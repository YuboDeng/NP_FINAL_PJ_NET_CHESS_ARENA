#include "application.hpp"
#include <iostream>
#include <exception>
#include <signal.h>
#include <system_error>
#include <cerrno>
#include <sys/stat.h>

int main(int argc, char **argv){
    try {
        int port = 8080;
        
        if (argc > 2) {
            std::cerr << "Usage: " << argv[0] << " [port]\n";
            return 1;
        }

        if (argc == 2) {
            std::size_t pos = 0;
            std::string arg = argv[1];

            port = std::stoi(arg, &pos);

            if (pos != arg.size() || port < 1 || port > 65535) {
                throw std::invalid_argument("Invalid port");
            }
        }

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

        umask(0077);
        application server(port);

        std::cout << "Server initialized successfully on port " << port << '\n';

        server.run();
    }
    catch (const std::exception &e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }

    return 0;
}