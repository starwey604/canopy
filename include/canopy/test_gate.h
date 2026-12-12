#pragma once
#include <condition_variable>
#include <memory>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
namespace canopy {
class TestGate {
    struct Event {
        bool hit{}, released{};
    };
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<std::string, std::shared_ptr<Event>> events_;

public:
    void arm(const std::string& name) {
        std::lock_guard lock(mutex_);
        auto& e = events_[name];
        if (e)
            e->released = true;
        e = std::make_shared<Event>();
        cv_.notify_all();
    }
    bool wait_until_hit(const std::string& name, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        auto e = events_.at(name);
        cv_.wait_for(lock, timeout, [&] { return e->hit || e->released; });
        return e->hit;
    }
    void hit(const std::string& name) {
        std::unique_lock lock(mutex_);
        auto it = events_.find(name);
        if (it == events_.end())
            return;
        auto e = it->second;
        e->hit = true;
        cv_.notify_all();
        cv_.wait(lock, [&] { return e->released; });
    }
    void release(const std::string& name) {
        std::lock_guard lock(mutex_);
        if (auto it = events_.find(name); it != events_.end())
            it->second->released = true;
        cv_.notify_all();
    }
    void release_all() {
        std::lock_guard lock(mutex_);
        for (auto& [_, e] : events_)
            e->released = true;
        cv_.notify_all();
    }
};
} // namespace canopy
