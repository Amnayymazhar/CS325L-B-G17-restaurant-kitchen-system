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
