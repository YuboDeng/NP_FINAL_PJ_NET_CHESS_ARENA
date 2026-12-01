#include "protocol.hpp"

std::string protocol::format_msg(const json &msg) {
    return msg.dump() + "\n";
}

json protocol::parse_msg(const std::string &msg) {
    return json::parse(msg);
}