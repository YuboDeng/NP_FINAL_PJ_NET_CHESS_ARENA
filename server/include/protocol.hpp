#pragma once

#include <string>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace protocol {
    std::string format_msg(const json &msg);
    json parse_msg(const std::string &msg);
}