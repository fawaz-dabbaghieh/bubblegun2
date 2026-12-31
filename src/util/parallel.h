#ifndef BUBBLEGUN_CPP_UTIL_PARALLEL_H
#define BUBBLEGUN_CPP_UTIL_PARALLEL_H

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bubblegun::util {

// Runs `work` on this many threads, the caller's included. The first exception
// is thrown again once all have ended.
template <typename Work>
void run_on_threads(unsigned threads, Work&& work) {
    std::exception_ptr error;
    std::mutex error_mutex;
    const auto guarded = [&] {
        try {
            work();
        } catch (...) {
            const std::lock_guard<std::mutex> lock(error_mutex);
            if (!error) {
                error = std::current_exception();
            }
        }
    };
    std::vector<std::thread> others;
    for (unsigned i = 1; i < threads; ++i) {
        others.emplace_back(guarded);
    }
    guarded();
    for (std::thread& other : others) {
        other.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
}

// Calls make(i, text) for all i below `count`, on several threads, and passes
// the texts to `write` in order of i, one at a time.
template <typename Make, typename Write>
void write_in_order(unsigned threads, std::size_t count, Make&& make, Write&& write) {
    threads = static_cast<unsigned>(std::min<std::size_t>(std::max(threads, 1U), std::max<std::size_t>(count, 1)));
    struct Slot {
        std::string text;
        bool ready = false;
    };
    std::vector<Slot> slots(threads == 1 ? 1 : std::size_t{2} * threads);
    std::mutex mutex;
    std::condition_variable room;
    std::size_t next = 0;
    std::size_t written = 0;
    bool writing = false;
    bool failed = false;

    run_on_threads(threads, [&] {
        std::unique_lock<std::mutex> lock(mutex);
        try {
            while (true) {
                room.wait(lock, [&] { return failed || next == count || next < written + slots.size(); });
                if (failed || next == count) {
                    return;
                }
                const std::size_t i = next++;
                lock.unlock();
                Slot& slot = slots[i % slots.size()];
                slot.text.clear();
                make(i, slot.text);
                lock.lock();
                slot.ready = true;
                // Whoever makes the text that is due writes it, and those after it.
                while (!writing && !failed && written < next && slots[written % slots.size()].ready) {
                    writing = true;
                    Slot& due = slots[written % slots.size()];
                    lock.unlock();
                    write(due.text);
                    lock.lock();
                    due.ready = false;
                    writing = false;
                    ++written;
                    room.notify_all();
                }
            }
        } catch (...) {
            if (!lock.owns_lock()) {
                lock.lock();
            }
            failed = true;
            room.notify_all();
            throw;
        }
    });
}

}  // namespace bubblegun::util

#endif  // BUBBLEGUN_CPP_UTIL_PARALLEL_H
