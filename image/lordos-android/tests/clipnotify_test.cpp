/* clipnotify_test.cpp — TEST — host test of the composer's push of a new host selection to ClipboardService
 * (ClipboardNotify.h, added by patches/lineage-24.0/hardware/waydroid/0030; clipnotify-test.sh takes the header out
 * of that patch, so the shipped code is what runs). LordOS QA Round 13 E-2: the paste key must come after Android
 * took the new clip, and the wait for it must stay bounded. */
#include "ClipboardNotify.h"
#include <stdio.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main() {
    {   /* no receiver (an older framework): nothing waits */
        clipnotify::Notifier n;
        int64_t t = now_ms();
        CHECK(n.notify("a", 500) == clipnotify::Result::NoReceiver);
        CHECK(now_ms() - t < 50);
    }
    {   /* three picks in a row: each one is taken, in order, before notify returns (the key comes after) */
        clipnotify::Notifier n;
        std::mutex m;
        std::vector<std::string> got;
        n.set_receiver([&](const std::string &s) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));   /* a binder call into system_server */
            std::lock_guard<std::mutex> l(m);
            got.push_back(s);
            return true;
        });
        const char *picks[] = { "\xF0\x9F\x98\xBA", "\xF0\x9F\xA5\xAE", "zeta7" };
        for (const char *p : picks) {
            CHECK(n.notify(p, 500) == clipnotify::Result::Taken);
            std::lock_guard<std::mutex> l(m);
            CHECK(!got.empty() && got.back() == p);   /* taken before notify returned */
        }
        std::lock_guard<std::mutex> l(m);
        CHECK(got.size() == 3);
    }
    {   /* a receiver held up (ClipboardService's lock waiting on the composer): the wait ends at the deadline and
         * the text is still delivered afterwards */
        clipnotify::Notifier n;
        std::mutex m;
        std::condition_variable cv;
        bool release = false;
        std::atomic<int> delivered{0};
        n.set_receiver([&](const std::string &) {
            std::unique_lock<std::mutex> l(m);
            cv.wait(l, [&] { return release; });
            delivered++;
            return true;
        });
        int64_t t = now_ms();
        CHECK(n.notify("held", 200) == clipnotify::Result::Timeout);
        int64_t took = now_ms() - t;
        CHECK(took >= 190 && took < 1000);
        CHECK(delivered == 0);
        /* a newer selection while the old one is still in the call: it waits behind it, then is taken */
        std::thread later([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            std::lock_guard<std::mutex> l(m);
            release = true;
            cv.notify_all();
        });
        CHECK(n.notify("newer", 1000) == clipnotify::Result::Taken);
        later.join();
        CHECK(delivered == 2);
    }
    {   /* only the newest of the texts queued behind a call in progress is sent */
        clipnotify::Notifier n;
        std::mutex m;
        std::vector<std::string> got;
        std::atomic<bool> first{true};
        n.set_receiver([&](const std::string &s) {
            if (first.exchange(false))
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
            std::lock_guard<std::mutex> l(m);
            got.push_back(s);
            return true;
        });
        CHECK(n.notify("one", 10) == clipnotify::Result::Timeout);       /* in the slow call */
        CHECK(n.notify("two", 10) == clipnotify::Result::Timeout);       /* queued */
        CHECK(n.notify("three", 1000) == clipnotify::Result::Taken);     /* replaces "two" */
        std::lock_guard<std::mutex> l(m);
        CHECK(got.size() == 2 && got[0] == "one" && got[1] == "three");
    }
    {   /* a receiver that died is forgotten: the next notify does not wait; a new receiver works */
        clipnotify::Notifier n;
        n.set_receiver([](const std::string &) { return false; });
        CHECK(n.notify("x", 500) == clipnotify::Result::NoReceiver);
        CHECK(!n.has_receiver());
        int64_t t = now_ms();
        CHECK(n.notify("y", 500) == clipnotify::Result::NoReceiver);
        CHECK(now_ms() - t < 50);
        std::string last;
        n.set_receiver([&](const std::string &s) { last = s; return true; });
        CHECK(n.notify("z", 500) == clipnotify::Result::Taken && last == "z");
        n.clear_receiver();
        CHECK(n.notify("w", 500) == clipnotify::Result::NoReceiver && last == "z");
    }
    if (fails) { fprintf(stderr, "clipnotify test: %d failure(s)\n", fails); return 1; }
    printf("clipnotify test: ok\n");
    return 0;
}
