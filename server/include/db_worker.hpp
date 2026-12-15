#pragma once
#include "database.hpp"
#include "protocol.hpp"
#include <condition_variable>
#include <functional>
#include <deque>
#include <thread>
#include <mutex>

// Only the worker touches SQLite once the event loop starts.
// Completions run on the select thread, never in the worker.
class DbWorker {
  public:
    using Task = std::function<json(netchess::db::Database &)>;
    using Callback = std::function<void(json)>;
    DbWorker();
    ~DbWorker();
    int fd() const {
        return event;
    }
    bool submit(Task, Callback);
    void dispatch();
    void flush();

  private:
    struct Job {
        Task work;
        Callback callback;
    };
    struct Result {
        Callback callback;
        json value;
    };
    void run();
    netchess::db::Database store;
    int event;
    std::mutex lock;
    std::condition_variable changed;
    std::deque<Job> jobs;
    std::deque<Result> results;
    // Includes completed callbacks, so both queues are bounded.
    unsigned outstanding = 0;
    bool stopping = false;
    std::thread worker;
};
