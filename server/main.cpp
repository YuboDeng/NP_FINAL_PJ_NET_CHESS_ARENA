#include "tcp_serv.hpp"
#include <iostream>
#include <exception>

int main() {
    try {
        tcp_serv server(8080);

        std::cout << "Server initialized successfully\n";

        server.run();
    }
    catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }

    return 0;
}