#include "PosixWorkerProcess.h"

#include <QElapsedTimer>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int kChildExitCapacity = 512;
struct ChildExitEvent {
    volatile sig_atomic_t pid;
    volatile sig_atomic_t status;
};
ChildExitEvent childExitEvents[kChildExitCapacity] {};
volatile sig_atomic_t childExitHead = 0;
volatile sig_atomic_t childExitTail = 0;

void childSignalHandler(int)
{
    for (;;) {
        const sig_atomic_t next = (childExitHead + 1) % kChildExitCapacity;
        if (next == childExitTail)
            break;
        int status = 0;
        const pid_t child = ::waitpid(-1, &status, WNOHANG);
        if (child <= 0)
            break;
        childExitEvents[childExitHead].pid = static_cast<sig_atomic_t>(child);
        childExitEvents[childExitHead].status = static_cast<sig_atomic_t>(status);
        childExitHead = next;
    }
}

void installChildSignalHandler()
{
    static bool installed = false;
    if (installed)
        return;

    struct sigaction action {};
    action.sa_handler = childSignalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &action, nullptr);
    installed = true;
}

bool takeChildStatus(pid_t pid, int *status)
{
    sig_atomic_t index = childExitTail;
    while (index != childExitHead) {
        if (childExitEvents[index].pid == pid) {
            *status = childExitEvents[index].status;
            childExitEvents[index].pid = 0;
            while (childExitTail != childExitHead &&
                   childExitEvents[childExitTail].pid == 0) {
                childExitTail = (childExitTail + 1) % kChildExitCapacity;
            }
            return true;
        }
        index = (index + 1) % kChildExitCapacity;
    }
    return false;
}
}
