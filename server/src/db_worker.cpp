#include "db_worker.hpp"
#include <sys/eventfd.h>
#include <sys/select.h>
#include <unistd.h>
#include <iostream>
#include <cstdlib>
#include <cerrno>

namespace {
std::string filename() {
    const char *path = std::getenv("NETCHESS_DB");
    return path && *path ? path : "netchess.sqlite3";
}
} // namespace
DbWorker::DbWorker() : store(filename()), event(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {
    if (event < 0 || event >= FD_SETSIZE) {
        if (event >= 0)
            close(event);
        throw std::runtime_error("Cannot monitor DB eventfd");
    }
    try {
        worker = std::thread(&DbWorker::run, this);
    } catch (...) {
        close(event);
        throw;
    }
}
DbWorker::~DbWorker() {
    {
        std::lock_guard<std::mutex> g(lock);
        stopping = true;
    }
    changed.notify_one();
    worker.join();
    close(event);
}
bool DbWorker::submit(Task task, Callback callback) {
    std::lock_guard<std::mutex> g(lock);
    if (stopping || outstanding >= 128)
        return false;
    jobs.push_back({std::move(task), std::move(callback)});
    ++outstanding;
    changed.notify_one();
    return true;
}
void DbWorker::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> g(lock);
            changed.wait(g, [&] { return stopping || !jobs.empty(); });
            if (jobs.empty())
                return;
            job = std::move(jobs.front());
            jobs.pop_front();
        }
        json result;
        try {
            result = job.work(store);
        } catch (const std::exception &e) {
            std::cerr << "DB operation failed: " << e.what() << '\n';
            result = {{"success", false}, {"error", "storage_error"}};
        }
        {
            std::lock_guard<std::mutex> g(lock);
            results.push_back({std::move(job.callback), std::move(result)});
        }
        changed.notify_all();
        while (eventfd_write(event, 1) < 0 && errno == EINTR) {
        }
    }
}
void DbWorker::dispatch() {
    eventfd_t n;
    while (eventfd_read(event, &n) < 0 && errno == EINTR) {
    }
    std::deque<Result> ready;
    {
        std::lock_guard<std::mutex> g(lock);
        ready.swap(results);
        outstanding -= ready.size();
    }
    for (auto &r : ready)
        r.callback(std::move(r.value));
}
void DbWorker::flush() {
    for (;;) {
        {
            std::unique_lock<std::mutex> g(lock);
            if (!outstanding)
                return;
            changed.wait(g, [&] { return !results.empty(); });
        }
        dispatch();
    }
}
