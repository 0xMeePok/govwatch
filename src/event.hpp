#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

namespace gw {

struct ProposalEvent {
  std::string source;  // config name
  std::string coin;
  std::string id;
  std::string title;
  std::string body;  // plain text
  std::string url;
  std::string author;
  std::string via;          // "messagebus" | "poll"
  int64_t created_ms = 0;   // as reported by the source
  int64_t detected_ms = 0;  // when we saw it
  std::chrono::steady_clock::time_point detected_at;
};

template <typename T>
class BlockingQueue {
 public:
  void push(T v) {
    {
      std::lock_guard lk(mu_);
      q_.push_back(std::move(v));
    }
    cv_.notify_one();
  }

  std::optional<T> pop_for(std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu_);
    if (!cv_.wait_for(lk, timeout, [&] { return !q_.empty(); })) return std::nullopt;
    T v = std::move(q_.front());
    q_.pop_front();
    return v;
  }

  bool empty() {
    std::lock_guard lk(mu_);
    return q_.empty();
  }

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<T> q_;
};

}  // namespace gw
