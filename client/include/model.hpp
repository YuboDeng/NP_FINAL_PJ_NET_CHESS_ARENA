#pragma once
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
namespace netchess::client {
using Json=nlohmann::json;
using Id=std::uint64_t;
using Clock=std::chrono::steady_clock;
std::optional<Id> id(const Json&,const char*);
bool is_event(const std::string&);
struct Model{
    std::optional<Id> pid,gid,history_rev;
    bool queued=false;
    Json room=nullptr,game=nullptr,history=Json::array(),rooms=Json::array(),requests=Json::array();
    std::deque<Json> completed,notices;
    std::map<Id,Json> jobs,results;
    Clock::time_point clock_at=Clock::now();
    void reset();
    void begin(Id,bool initial);
    void clear_game();
    void event(const Json&);
    void ack(const Json&);
    bool playing()const;
    bool my_turn()const;
    bool assisted()const;
    bool synced()const;
    std::int64_t remaining(bool white,Clock::time_point now=Clock::now())const;
    const Json* finished(Id)const;
private:
    void note(const Json&);
    void apply_room(Json);
    void apply_game(Json);
};
}
