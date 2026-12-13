#pragma once
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/systime.h>
#include <cstdlib>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>

// The PS3DEV C++ runtime has no gthreads. Keep one bounded worker and run
// nested or excess work on the calling thread. Join before destroying captures.
namespace barony_tasks {
class Mutex {
    sys_mutex_t id;
public:
    Mutex() {
        sys_mutex_attr_t attr{};
        sysMutexAttrInitialize(attr);
        if (sysMutexCreate(&id, &attr)) std::abort();
    }
    ~Mutex() { sysMutexDestroy(id); }
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;
    void lock() { if (sysMutexLock(id, 0)) std::abort(); }
    void unlock() { if (sysMutexUnlock(id)) std::abort(); }
};
using Guard = std::lock_guard<Mutex>;
inline unsigned concurrency() { return 1; }
template<class Rep, class Period>
void sleep_for(std::chrono::duration<Rep,Period> delay) {
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(delay).count();
    while (us > 0) {
        const auto chunk = us > 1000000 ? 1000000 : us;
        sysUsleep(static_cast<u32>(chunk));
        us -= chunk;
    }
}

inline std::atomic_flag occupied = ATOMIC_FLAG_INIT;
template<typename T> class Result {
    using Value = std::conditional_t<std::is_void_v<T>, bool, T>;
    struct Job {
        std::function<T()> invoke;
        std::optional<Value> value;
        std::exception_ptr error;
        sys_ppu_thread_t id{};
        bool launched = false;
        void run() noexcept {
            try {
                if constexpr (std::is_void_v<T>) {
                    invoke();
                    value.emplace(true);
                } else value.emplace(invoke());
            } catch (...) { error = std::current_exception(); }
        }
        static void worker(void* arg) {
            static_cast<Job*>(arg)->run();
            sysThreadExit(0);
        }
        void join() {
            if (!launched) return;
            u64 code = 0;
            if (sysThreadJoin(id, &code) || code) std::abort();
            launched = false;
            occupied.clear(std::memory_order_release);
        }
        ~Job() { join(); }
    };
    std::unique_ptr<Job> job;
public:
    explicit Result(std::function<T()> fn) : job(new Job()) {
        job->invoke = std::move(fn);
        if (!occupied.test_and_set(std::memory_order_acquire)) {
            char name[] = "BaronyWorker";
            if (sysThreadCreate(&job->id, Job::worker, job.get(), 1002, 0x100000, THREAD_JOINABLE, name) == 0) {
                job->launched = true;
                return;
            }
            occupied.clear(std::memory_order_release);
        }
        job->run();
    }
    bool valid() const { return bool(job); }
    T get() {
        auto current = std::move(job);
        if (!current) std::abort();
        current->join();
        if (current->error) std::rethrow_exception(current->error);
        if constexpr (!std::is_void_v<T>) return std::move(current->value.value());
    }
};

template<class F, class... A>
auto start(F&& fn, A&&... args) {
    using T = std::invoke_result_t<std::decay_t<F>,std::decay_t<A>...>;
    return Result<T>([call = std::forward<F>(fn),
                      values = std::make_tuple(std::forward<A>(args)...)]() mutable -> T {
        return std::apply(std::move(call), std::move(values));
    });
}
}
