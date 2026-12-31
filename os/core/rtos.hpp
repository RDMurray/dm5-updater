#ifndef OS_CORE_RTOS_HPP
#define OS_CORE_RTOS_HPP

#include <cstddef>
#include <cstdint>
#include "tx_api.h"

/* Thin C++20 RAII wrappers over Eclipse ThreadX.
 * Keeps ThreadX macros and C boilerplate completely out of OS/app code.
 */
namespace rtos {

class Mutex {
public:
    Mutex() = default;
    ~Mutex() {
        if (created_) {
            tx_mutex_delete(&mtx_);
        }
    }
    Mutex(const Mutex &) = delete;
    Mutex &operator=(const Mutex &) = delete;

    bool init(const char *name, bool inherit = true) {
        if (created_) return true;
        UINT rc = tx_mutex_create(&mtx_, const_cast<CHAR *>(name),
                                  inherit ? TX_INHERIT : TX_NO_INHERIT);
        created_ = (rc == TX_SUCCESS);
        return created_;
    }

    bool lock(ULONG wait_ticks = TX_WAIT_FOREVER) {
        if (!created_) return false;
        return tx_mutex_get(&mtx_, wait_ticks) == TX_SUCCESS;
    }

    void unlock() {
        if (created_) {
            tx_mutex_put(&mtx_);
        }
    }

    TX_MUTEX *raw() { return &mtx_; }

private:
    TX_MUTEX mtx_{};
    bool     created_ = false;
};

class ScopedLock {
public:
    explicit ScopedLock(Mutex &m) : mtx_(m), locked_(m.lock()) {}
    ~ScopedLock() {
        if (locked_) mtx_.unlock();
    }
    ScopedLock(const ScopedLock &) = delete;
    ScopedLock &operator=(const ScopedLock &) = delete;
    bool locked() const { return locked_; }

private:
    Mutex &mtx_;
    bool   locked_;
};

class Semaphore {
public:
    Semaphore() = default;
    ~Semaphore() {
        if (created_) tx_semaphore_delete(&sem_);
    }
    Semaphore(const Semaphore &) = delete;
    Semaphore &operator=(const Semaphore &) = delete;

    bool init(const char *name, ULONG initial = 0) {
        if (created_) return true;
        created_ = (tx_semaphore_create(&sem_, const_cast<CHAR *>(name), initial) == TX_SUCCESS);
        return created_;
    }

    bool get(ULONG wait_ticks = TX_WAIT_FOREVER) {
        return created_ && tx_semaphore_get(&sem_, wait_ticks) == TX_SUCCESS;
    }

    bool put() {
        return created_ && tx_semaphore_put(&sem_) == TX_SUCCESS;
    }

private:
    TX_SEMAPHORE sem_{};
    bool         created_ = false;
};

class EventFlags {
public:
    EventFlags() = default;
    ~EventFlags() {
        if (created_) tx_event_flags_delete(&flg_);
    }
    EventFlags(const EventFlags &) = delete;
    EventFlags &operator=(const EventFlags &) = delete;

    bool init(const char *name) {
        if (created_) return true;
        created_ = (tx_event_flags_create(&flg_, const_cast<CHAR *>(name)) == TX_SUCCESS);
        return created_;
    }

    bool set(ULONG bits) {
        return created_ && tx_event_flags_set(&flg_, bits, TX_OR) == TX_SUCCESS;
    }

    bool wait_any(ULONG bits, ULONG &actual, ULONG wait_ticks = TX_WAIT_FOREVER) {
        return created_ && tx_event_flags_get(&flg_, bits, TX_OR_CLEAR, &actual, wait_ticks) == TX_SUCCESS;
    }

private:
    TX_EVENT_FLAGS_GROUP flg_{};
    bool                 created_ = false;
};

template <size_t StackBytes>
class StaticThread {
public:
    using Entry = void (*)(ULONG);

    StaticThread() = default;
    StaticThread(const StaticThread &) = delete;
    StaticThread &operator=(const StaticThread &) = delete;

    bool start(const char *name, Entry entry, ULONG arg, UINT prio, ULONG slice = TX_NO_TIME_SLICE) {
        if (started_) return false;
        UINT rc = tx_thread_create(&thread_, const_cast<CHAR *>(name), entry, arg,
                                   stack_, StackBytes, prio, prio, slice, TX_AUTO_START);
        started_ = (rc == TX_SUCCESS);
        return started_;
    }

    TX_THREAD *raw() { return &thread_; }

private:
    TX_THREAD               thread_{};
    alignas(8) UCHAR        stack_[StackBytes]{};
    bool                    started_ = false;
};

inline void sleep_ms(uint32_t ms) {
    ULONG ticks = (static_cast<uint64_t>(ms) * TX_TIMER_TICKS_PER_SECOND) / 1000ULL;
    if (ticks == 0 && ms > 0) ticks = 1;
    tx_thread_sleep(ticks);
}

inline uint32_t tick_ms() {
    return static_cast<uint32_t>((static_cast<uint64_t>(tx_time_get()) * 1000ULL) / TX_TIMER_TICKS_PER_SECOND);
}

} // namespace rtos

#endif /* OS_CORE_RTOS_HPP */
