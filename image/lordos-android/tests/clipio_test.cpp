/* clipio_test.cpp — TEST — host test of the hwcomposer's clipboard pipe transfers (ClipboardIO.h, added by
 * patches/lineage-23.2/hardware/waydroid/0021; clipio-test.sh takes the header out of that patch, so the shipped code
 * is what runs). The three peers of the security review (2026-12-14): a paste target that closes at once (no
 * SIGPIPE death), one that never reads (bounded by the time limit), and a source that trickles one byte at a time
 * (bounded in all, not per piece); plus the size cap and a plain transfer. */
#include "ClipboardIO.h"
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <vector>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main() {
    signal(SIGPIPE, SIG_DFL);   /* as an Android HAL may run: a stray SIGPIPE kills the process */
    {   /* a target that closes its end at once */
        int p[2]; CHECK(pipe(p) == 0); close(p[0]);
        size_t sent = 1;
        clipio::Result r = clipio::write_all(p[1], "hello", 5, 2000, &sent);
        CHECK(r == clipio::Result::PeerClosed && sent == 0);
        sigset_t pend; sigpending(&pend); CHECK(!sigismember(&pend, SIGPIPE));
        close(p[1]);
    }
    {   /* a target that never reads: 1 MiB into a 64 KiB pipe, within the 300 ms limit (and not much over it) */
        int p[2]; CHECK(pipe(p) == 0);
        std::vector<char> big(1 << 20, 'x');
        size_t sent = 0;
        int64_t t = clipio::now_ms();
        clipio::Result r = clipio::write_all(p[1], big.data(), big.size(), 300, &sent);
        int64_t took = clipio::now_ms() - t;
        CHECK(r == clipio::Result::Timeout && sent < big.size() && took >= 290 && took < 1000);
        close(p[0]); close(p[1]);
    }
    {   /* a plain paste */
        int p[2]; CHECK(pipe(p) == 0);
        size_t sent = 0;
        CHECK(clipio::write_all(p[1], "abc", 3, 1000, &sent) == clipio::Result::Done && sent == 3);
        close(p[1]);
        std::string got;
        CHECK(clipio::read_all(p[0], 100, 1000, &got) == clipio::Result::Done && got == "abc");
        close(p[0]);
    }
    {   /* a source that trickles one byte every 100 ms for ever: the whole read ends at the 400 ms limit */
        int p[2]; CHECK(pipe(p) == 0);
        pid_t c = fork();
        if (c == 0) {
            close(p[0]);
            for (int i = 0; i < 100; i++) { if (write(p[1], "x", 1) != 1) _exit(0); usleep(100000); }
            _exit(0);
        }
        close(p[1]);
        std::string got = "stale";
        int64_t t = clipio::now_ms();
        clipio::Result r = clipio::read_all(p[0], 1 << 20, 400, &got);
        int64_t took = clipio::now_ms() - t;
        CHECK(r == clipio::Result::Timeout && got.empty() && took >= 390 && took < 1000);
        close(p[0]);
        kill(c, SIGKILL); waitpid(c, nullptr, 0);
    }
    {   /* over the size cap */
        int p[2]; CHECK(pipe(p) == 0);
        char b[200]; memset(b, 'y', sizeof b);
        CHECK(write(p[1], b, sizeof b) == (ssize_t)sizeof b);
        close(p[1]);
        std::string got;
        CHECK(clipio::read_all(p[0], 100, 1000, &got) == clipio::Result::TooBig && got.empty());
        close(p[0]);
    }
    printf("clipio test: %d failed\n", fails);
    return fails ? 1 : 0;
}
