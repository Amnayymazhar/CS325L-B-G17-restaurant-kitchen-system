#pragma once

#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>

#include <sys/types.h>
#include <pthread.h>

// A small POSIX process adapter that keeps child output asynchronous for Qt.
class PosixWorkerProcess final : public QObject
{
    Q_OBJECT

public:
    explicit PosixWorkerProcess(QObject *parent = nullptr);
    ~PosixWorkerProcess() override;

    bool start(const QString &executable, const QStringList &arguments, pid_t processGroup = 0);
    bool writeToStandardInput(const QByteArray &data);
    QByteArray readAllStandardOutput();
    qint64 processId() const;
    QProcess::ProcessState state() const;
    void terminate();
    void kill();
    bool waitForFinished(int timeoutMs);

signals:
    void started();
    void readyReadStandardOutput();
    void finished(int exitCode, QProcess::ExitStatus exitStatus);
    void errorOccurred(QProcess::ProcessError error);

private slots:
    void readAvailable();
    void reapIfFinished();

private:
    void closeDescriptors();
    static void *outputReaderMain(void *context);

    pid_t pid = -1;
    int outputFd = -1;
    int inputFd = -1;
    int waitStatus = 0;
    QByteArray outputBuffer;
    pthread_mutex_t outputBufferMutex {};
    pthread_t outputReaderThread {};
    bool outputReaderStarted = false;
    bool stopOutputReader = false;
    QTimer reapTimer;
    bool running = false;
    bool finishedEmitted = false;
};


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