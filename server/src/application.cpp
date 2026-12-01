#include "application.hpp"

application::application(std::uint16_t port) : tcp_serv(port) {}


void application::handle_msg(connid id, const std::string &msg) {
    json response;

    try {
        json request = protocol::parse_msg(msg);
        std::string type = request.at("type").get<std::string>();

        if (type == "guest_login") response = handle_guest_login(id, request);
        else if (type == "logout") response = handle_logout(id);
        else {
            response = {
                {"type", "error"},
                {"success", false},
                {"error", "unknown_request"}
            };
        }
    }
    catch (const json::exception &) {
        response = {
            {"type", "error"},
            {"success", false},
            {"error", "invalid_request"}
        };
    }

    prepare_msg(id, protocol::format_msg(response));
}


void application::handle_disconnect(connid id) {
    sessions.disconnect(id);
}

void application::handle_tick() {
    sessions.expire_sessions();
}

json application::handle_guest_login(connid id, const json &request) {
    std::string username = request.at("username").get<std::string>();

    auto pid = sessions.guest_login(id, username);

    if (pid.has_value()) {
        return {
            {"type", "guest_login"},
            {"success", true},
            {"pid", pid.value()}
        };
    }
    else {
        return {
            {"type", "guest_login"},
            {"success", false},
            {"error", "guest_login_failed"}
        };
    }
}

json application::handle_logout(connid id) {
    auto pid = sessions.logout(id);

    if (pid.has_value()) {
        return {
            {"type", "logout"},
            {"success", true}
        };
    }
    else {
        return {
            {"type", "logout"},
            {"success", false},
            {"error", "not_logged_in"}
        };
    }
}