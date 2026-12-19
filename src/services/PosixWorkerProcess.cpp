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
//next commit from here
PosixWorkerProcess::PosixWorkerProcess(QObject *parent) : QObject(parent)
{
    installChildSignalHandler();
    pthread_mutex_init(&outputBufferMutex, nullptr);
    reapTimer.setInterval(25);
    connect(&reapTimer, &QTimer::timeout, this, &PosixWorkerProcess::reapIfFinished);
}

PosixWorkerProcess::~PosixWorkerProcess()
{
    if (running) {
        ::kill(pid, SIGTERM);
        if (!waitForFinished(300)) {
            ::kill(pid, SIGKILL);
            waitForFinished(300);
        }
    }
    closeDescriptors();
    pthread_mutex_destroy(&outputBufferMutex);
}

bool PosixWorkerProcess::start(const QString &executable, const QStringList &arguments, pid_t processGroup)
{
    if (running || executable.isEmpty())
        return false;

    int outputDescriptors[2] {-1, -1};
    int inputDescriptors[2] {-1, -1};
    if (::pipe2(outputDescriptors, O_CLOEXEC) != 0 || ::pipe2(inputDescriptors, O_CLOEXEC) != 0) {
        if (outputDescriptors[0] >= 0) {
            ::close(outputDescriptors[0]);
            ::close(outputDescriptors[1]);
        }
        if (inputDescriptors[0] >= 0) {
            ::close(inputDescriptors[0]);
            ::close(inputDescriptors[1]);
        }
        emit errorOccurred(QProcess::FailedToStart);
        return false;
    }

    const QByteArray executableBytes = executable.toLocal8Bit();
    std::vector<QByteArray> argumentBytes;
    argumentBytes.reserve(static_cast<size_t>(arguments.size()) + 1);
    argumentBytes.push_back(executableBytes);
    for (const QString &argument : arguments)
        argumentBytes.push_back(argument.toLocal8Bit());

    std::vector<char *> argv;
    argv.reserve(argumentBytes.size() + 1);
    for (QByteArray &argument : argumentBytes)
        argv.push_back(argument.data());
    argv.push_back(nullptr);

    const pid_t child = ::fork();
    if (child < 0) {
        ::close(outputDescriptors[0]);
        ::close(outputDescriptors[1]);
        ::close(inputDescriptors[0]);
        ::close(inputDescriptors[1]);
        emit errorOccurred(QProcess::FailedToStart);
        return false;
    }

    if (child == 0) {
        const pid_t group = processGroup == 0 ? 0 : processGroup;
        if (::setpgid(0, group) != 0)
            _exit(126);
        if (::dup2(inputDescriptors[0], STDIN_FILENO) < 0 ||
            ::dup2(outputDescriptors[1], STDOUT_FILENO) < 0)
            _exit(126);
        ::close(outputDescriptors[0]);
        ::close(outputDescriptors[1]);
        ::close(inputDescriptors[0]);
        ::close(inputDescriptors[1]);
        ::execv(argv[0], argv.data());
        _exit(errno == ENOENT ? 127 : 126);
    }

    ::close(outputDescriptors[1]);
    ::close(inputDescriptors[0]);
    pid = child;
    outputFd = outputDescriptors[0];
    inputFd = inputDescriptors[1];
    running = true;
    finishedEmitted = false;
    waitStatus = 0;
    stopOutputReader = false;
    pthread_mutex_lock(&outputBufferMutex);
    outputBuffer.clear();
    pthread_mutex_unlock(&outputBufferMutex);
    outputReaderStarted = pthread_create(&outputReaderThread, nullptr,
        outputReaderMain, this) == 0;
    reapTimer.start();
    ::setpgid(child, processGroup == 0 ? child : processGroup);
    emit started();
    return true;
}

QByteArray PosixWorkerProcess::readAllStandardOutput()
{
    QByteArray result;
    pthread_mutex_lock(&outputBufferMutex);
    result.swap(outputBuffer);
    pthread_mutex_unlock(&outputBufferMutex);
    return result;
}
//khalil comit next
bool PosixWorkerProcess::writeToStandardInput(const QByteArray &data)
{
    if (!running || inputFd < 0)
        return false;
    ssize_t written = 0;
    while (written < data.size()) {
        const ssize_t count = ::write(inputFd, data.constData() + written,
                                      static_cast<size_t>(data.size() - written));
        if (count > 0) {
            written += count;
            continue;
        }
        if (count < 0 && errno == EINTR)
            continue;
        return false;
    }
    return true;
}

qint64 PosixWorkerProcess::processId() const
{
    return static_cast<qint64>(pid);
}

QProcess::ProcessState PosixWorkerProcess::state() const
{
    return running ? QProcess::Running : QProcess::NotRunning;
}

void PosixWorkerProcess::terminate()
{
    if (running)
        ::kill(pid, SIGTERM);
}

void PosixWorkerProcess::kill()
{
    if (running)
        ::kill(pid, SIGKILL);
}

bool PosixWorkerProcess::waitForFinished(int timeoutMs)
{
    if (!running)
        return true;

    QElapsedTimer elapsed;
    elapsed.start();
    while (running && elapsed.elapsed() < timeoutMs) {
        reapIfFinished();
        if (running)
            usleep(1000);
    }
    return !running;
}

void PosixWorkerProcess::readAvailable()
{
    pthread_mutex_lock(&outputBufferMutex);
    const bool received = !outputBuffer.isEmpty();
    pthread_mutex_unlock(&outputBufferMutex);
    if (received)
        emit readyReadStandardOutput();
}

void PosixWorkerProcess::reapIfFinished()
{
    readAvailable();
    if (!running)
        return;

    int status = 0;
    pid_t result = -1;
    if (takeChildStatus(pid, &status)) {
        result = pid;
    } else {
        result = ::waitpid(pid, &status, WNOHANG);
        if (result == 0)
            return;
        if (result < 0 && errno == EINTR)
            return;
    }

    waitStatus = status;
    running = false;
    reapTimer.stop();
    readAvailable();
    closeDescriptors();

    if (finishedEmitted)
        return;
    finishedEmitted = true;
    const bool exitedNormally = result == pid && WIFEXITED(waitStatus);
    const int exitCode = exitedNormally ? WEXITSTATUS(waitStatus) : -1;
    emit finished(exitCode, exitedNormally ? QProcess::NormalExit : QProcess::CrashExit);
}

void PosixWorkerProcess::closeDescriptors()
{
    if (outputReaderStarted) {
        stopOutputReader = true;
        pthread_join(outputReaderThread, nullptr);
        outputReaderStarted = false;
    }
    if (outputFd >= 0) {
        ::close(outputFd);
        outputFd = -1;
    }
    if (inputFd >= 0) {
        ::close(inputFd);
        inputFd = -1;
    }
}

void *PosixWorkerProcess::outputReaderMain(void *context)
{
    auto *process = static_cast<PosixWorkerProcess *>(context);
    char buffer[4096];
    while (!process->stopOutputReader) {
        pollfd descriptor {process->outputFd, POLLIN, 0};
        const int ready = ::poll(&descriptor, 1, 25);
        if (ready <= 0)
            continue;
        for (;;) {
            const ssize_t count = ::read(process->outputFd, buffer, sizeof(buffer));
            if (count > 0) {
                pthread_mutex_lock(&process->outputBufferMutex);
                process->outputBuffer.append(buffer, static_cast<int>(count));
                pthread_mutex_unlock(&process->outputBufferMutex);
                continue;
            }
            if (count < 0 && errno == EINTR)
                continue;
            break;
        }
    }
    return nullptr;
}
