#pragma once

#include "tcp_serv.hpp"

class application : public tcp_serv {
protected:
    void handle_msg(connid id, const std::string &msg) override;

public:
    application(std::uint16_t port);
};