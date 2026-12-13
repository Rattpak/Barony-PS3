#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

#ifdef BARONY_PS3
#include "platform/ps3/tasks.hpp"
#else
namespace barony_tasks {
template<class T> using Result = std::future<T>;
using Mutex = std::mutex;
using Guard = std::lock_guard<Mutex>;
using std::this_thread::sleep_for;
inline unsigned concurrency() { return std::max(1u, std::thread::hardware_concurrency()); }
template<class F, class... A>
auto start(F&& fn, A&&... args) {
    return std::async(std::launch::async, std::forward<F>(fn), std::forward<A>(args)...);
}
}
#endif
