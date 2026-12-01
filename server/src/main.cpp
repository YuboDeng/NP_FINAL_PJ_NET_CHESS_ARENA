#include "application.hpp"
#include <iostream>
#include <exception>

int main() {
    try {
        application server(8080);

        std::cout << "Server initialized successfully\n";

        server.run();
    }
    catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }

    return 0;
}