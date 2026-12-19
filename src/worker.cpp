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

void handleInterrupt(int) { interrupted = 1; }

void handleAlarm(int) { timerExpired = 1; }

void installWorkerSignals()
{
    std::signal(SIGINT, handleInterrupt);
    std::signal(SIGALRM, handleAlarm);
}
}

int main(int argc, char **argv)
{
    installWorkerSignals();
    sigset_t reliableDeliverySignals;
    sigemptyset(&reliableDeliverySignals);
    sigaddset(&reliableDeliverySignals, SIGRTMIN);
    sigprocmask(SIG_UNBLOCK, &reliableDeliverySignals, nullptr);

    if (argc < 2) {
        std::cerr << "Usage: restaurant_worker role [arguments...]\n";
        return 2;
    }

    const std::string role = argv[1];
    if (role == "terminal") {
        std::string command;
        while (!interrupted && std::getline(std::cin, command)) {
            if (command == "QUIT")
                break;
            std::cout << "ORDER|" << command << '\n' << std::flush;
        }
        return 0;
    }
// next commit from here
    if (role == "chef") {
        std::string command;
        while (!interrupted && std::getline(std::cin, command)) {
            if (command == "QUIT")
                break;
            if (command.rfind("COOK|", 0) != 0)
                continue;
            const size_t dishStart = command.find("dish=");
            const size_t durationStart = command.find("|milliseconds=");
            if (dishStart == std::string::npos || durationStart == std::string::npos)
                continue;
            const std::string dish = command.substr(dishStart + 5,
                durationStart - (dishStart + 5));
            int durationMs = 0;
            try {
                durationMs = std::max(1, std::stoi(command.substr(durationStart + 14)));
            } catch (...) {
                std::cerr << "Invalid cooking duration command\n";
                return 2;
            }
            timerExpired = 0;
            std::cout << "COOKING|dish=" << dish << "|progress=0\n" << std::flush;
            while (!interrupted && !timerExpired)
                ::poll(nullptr, 0, 50);
            if (interrupted)
                return 130;
            std::cout << "DONE|dish=" << dish << "|milliseconds=" << durationMs << '\n' << std::flush;
        }
        return 0;
    }

    if (role == "rider") {
        const int durationMs = argc > 2 ? std::max(1, std::stoi(argv[2])) : 1000;
        const int order = argc > 3 ? std::stoi(argv[3]) : 0;
        reportProgress("RIDING|order=" + std::to_string(order) + "|", durationMs, {});
        if (interrupted)
            return 130;
        sigval value {};
        value.sival_int = order;
        ::sigqueue(::getppid(), SIGUSR1, value);
        if (::sigqueue(::getppid(), SIGRTMIN, value) != 0)
            std::cout << "SIGNAL_ERROR|order=" << order << '\n' << std::flush;
        std::cout << "DELIVERED|order=" << order << '\n' << std::flush;
        return 0;
    }

    std::cerr << "Unknown worker role: " << role << '\n';
    return 2;
}