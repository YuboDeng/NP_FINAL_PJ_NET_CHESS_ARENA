#pragma once

#include "tcp_serv.hpp"
#include "session.hpp"
#include "protocol.hpp"

class application : public tcp_serv {
    session_manager sessions;

    json handle_guest_login(connid id, const json &request);
    json handle_logout(connid id);
    
protected:
    void handle_msg(connid id, const std::string &msg) override;
    void handle_disconnect(connid id) override;
    void handle_tick() override;

public:
    application(std::uint16_t port);
};