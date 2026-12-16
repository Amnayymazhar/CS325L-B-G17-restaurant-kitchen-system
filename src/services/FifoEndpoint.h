#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QUuid>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <functional>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

class FifoEndpoint final
{
public:
    using MessageHandler = std::function<bool(const QByteArray &)>;
    using ErrorHandler = std::function<void(const QByteArray &, const QString &)>;

    FifoEndpoint() = default;
    FifoEndpoint(const FifoEndpoint &) = delete;
    FifoEndpoint &operator=(const FifoEndpoint &) = delete;

    ~FifoEndpoint() { stop(); }

    bool start(QString endpointName, QString readPath, QString writePath,
               MessageHandler onMessage, ErrorHandler onError)
    {
        if (readerStarted || writerStarted || endpointName.isEmpty())
            return false;
        this->endpointName = std::move(endpointName);
        sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        inputPath = std::move(readPath);
        outputPath = std::move(writePath);
        messageHandler = std::move(onMessage);
        errorHandler = std::move(onError);
        stoppingReader = false;
        stoppingWriter = false;
        if (pthread_mutex_init(&queueMutex, nullptr) != 0)
            return false;
        if (pthread_cond_init(&queueChanged, nullptr) != 0) {
            pthread_mutex_destroy(&queueMutex);
            return false;
        }
        syncInitialized = true;

        if (pthread_create(&readerThread, nullptr, readerMain, this) != 0) {
            destroySync();
            return false;
        }
        readerStarted = true;
        if (pthread_create(&writerThread, nullptr, writerMain, this) != 0) {
            stoppingReader = true;
            pthread_join(readerThread, nullptr);
            readerStarted = false;
            destroySync();
            return false;
        }
        writerStarted = true;
        return true;
    }