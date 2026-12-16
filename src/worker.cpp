#include <algorithm>
#include <chrono>
#include <csignal>
#include <iostream>
#include <poll.h>
#include <sstream>
#include <string>
#include <thread>
#include <ctime>
#include <unistd.h>

namespace {
volatile sig_atomic_t interrupted = 0;
volatile sig_atomic_t timerExpired = 0;

long long monotonicNanoseconds()
{
    timespec now {};
    ::clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<long long>(now.tv_sec) * 1000000000LL + now.tv_nsec;
}

void reportProgress(const std::string &prefix, int durationMs, const std::string &doneMessage)
{
    timerExpired = 0;
    const long long startedAt = monotonicNanoseconds();
    int lastProgress = 0;
    while (!interrupted && !timerExpired) {
        const long long now = monotonicNanoseconds();
        const long long activeNs = std::max(0LL, now - startedAt);
        const int progress = std::min(100, static_cast<int>(
            activeNs * 100 / (static_cast<long long>(durationMs) * 1000000LL)));
        if (progress > lastProgress) {
            lastProgress = progress;
            std::cout << prefix << "progress=" << progress << '\n' << std::flush;
        }
        if (activeNs >= static_cast<long long>(durationMs) * 1000000LL) {
            ::raise(SIGALRM);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!interrupted && timerExpired && !doneMessage.empty())
        std::cout << doneMessage << '\n' << std::flush;
}
