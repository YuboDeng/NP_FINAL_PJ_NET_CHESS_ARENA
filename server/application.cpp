#include "application.hpp"

application::application(std::uint16_t port) : tcp_serv(port) {}

void application::handle_msg(connid id, const std::string &msg) {
    prepare_msg(id, msg);
}

void application::handle_disconnect(connid id) {
    sessions.disconnect(id);
}

void application::handle_tick() {
    sessions.expire_sessions();
}