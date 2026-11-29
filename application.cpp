#include "application.hpp"

application::application(std::uint16_t port) : tcp_serv(port) {}

void application::handle_msg(connid id, const std::string &msg) {
    prepare_msg(id, msg);
}