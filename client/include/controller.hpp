#pragma once
#include "transport.hpp"
#include "chess_view.hpp"
namespace netchess::client{
class Controller{
    Transport transport_;
    Model model_;
    struct Pending{std::string type;Clock::time_point deadline;};
    struct Premove{Id gid;std::string uci;};
    std::optional<Pending> pending_;
    std::optional<Premove> premove_;
    Clock::time_point deadline_{},next_sync_{};
    Json ack_=nullptr;
    std::string status_;
    void reset();
    void fail(const std::string&);
    void process(const Json&);
    void sync();
public:
    bool connect(const std::string&,std::uint16_t);
    void disconnect();
    void tick();
    bool request(Json);
    bool move(const std::string&,bool allow_premove=true);
    void cancel_premove(){premove_.reset();}
    const Model& model()const{return model_;}
    Transport::State state()const{return transport_.state();}
    const std::string& status()const{return status_;}
    bool busy()const{return pending_.has_value();}
    const Json& ack()const{return ack_;}
    std::string premove()const{return premove_?premove_->uci:"";}
};
}
