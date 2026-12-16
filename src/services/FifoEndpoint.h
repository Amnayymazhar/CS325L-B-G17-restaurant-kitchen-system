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
     QString enqueueWrite(QByteArray payload)
    {
        while (payload.endsWith('\n') || payload.endsWith('\r'))
            payload.chop(1);
        if (payload.isEmpty() || payload.contains('\n') || payload.size() > 3500) {
            reportError(payload, "FIFO message is empty, contains a newline, or exceeds the safe frame size.");
            return {};
        }

        pthread_mutex_lock(&queueMutex);
        const QString id = QString("%1:%2:%3")
            .arg(endpointName)
            .arg(static_cast<qlonglong>(::getpid()))
            .arg(sessionId + ":" + QString::number(++nextMessageId));
        const QByteArray frame = "DATA|" + id.toUtf8() + "|" + payload + '\n';
        pendingMessages.insert(id, PendingMessage{frame, payload, {}});
        outbound.enqueue({frame, id, true});
        pthread_cond_signal(&queueChanged);
        pthread_mutex_unlock(&queueMutex);
        return id;
    }

    int pendingCount()
    {
        pthread_mutex_lock(&queueMutex);
        const int count = pendingMessages.size();
        pthread_mutex_unlock(&queueMutex);
        return count;
    }

    void stop()
    {
        if (!readerStarted && !writerStarted)
            return;
        stoppingReader = true;
        if (readerStarted) {
            pthread_join(readerThread, nullptr);
            readerStarted = false;
        }
        if (writerStarted) {
            stoppingWriter = true;
            pthread_mutex_lock(&queueMutex);
            pthread_cond_broadcast(&queueChanged);
            pthread_mutex_unlock(&queueMutex);
            pthread_join(writerThread, nullptr);
            writerStarted = false;
        }
        destroySync();
    }

private:
    struct Outbound {
        QByteArray frame;
        QString id;
        bool tracked = false;
    };

    struct PendingMessage {
        QByteArray frame;
        QByteArray payload;
        std::chrono::steady_clock::time_point nextAttempt;
    };

    QString endpointName;
    QString sessionId;
    QString inputPath;
    QString outputPath;
    MessageHandler messageHandler;
    ErrorHandler errorHandler;
    QQueue<Outbound> outbound;
    QHash<QString, PendingMessage> pendingMessages;
    QSet<QString> seenMessages;
    pthread_t readerThread {};
    pthread_t writerThread {};
    pthread_mutex_t queueMutex {};
    pthread_cond_t queueChanged {};
    std::atomic_bool stoppingReader {false};
    std::atomic_bool stoppingWriter {false};
    bool readerStarted = false;
    bool writerStarted = false;
    bool syncInitialized = false;
    quint64 nextMessageId = 0;

    void destroySync()
    {
        if (!syncInitialized)
            return;
        pthread_cond_destroy(&queueChanged);
        pthread_mutex_destroy(&queueMutex);
        syncInitialized = false;
    }

    void reportError(const QByteArray &payload, const QString &message)
    {
        if (errorHandler)
            errorHandler(payload, message);
    }

    void enqueueControl(const QByteArray &frame)
    {
        pthread_mutex_lock(&queueMutex);
        outbound.enqueue({frame, {}, false});
        pthread_cond_signal(&queueChanged);
        pthread_mutex_unlock(&queueMutex);
    }

    void receiveLine(const QByteArray &line)
    {
        if (line.startsWith("ACK|")) {
            const int targetEnd = line.indexOf('|', 4);
            if (targetEnd < 0)
                return;
            const QString target = QString::fromUtf8(line.mid(4, targetEnd - 4));
            const QString id = QString::fromUtf8(line.mid(targetEnd + 1));
            if (target == endpointName) {
                pthread_mutex_lock(&queueMutex);
                pendingMessages.remove(id);
                pthread_cond_broadcast(&queueChanged);
                pthread_mutex_unlock(&queueMutex);
            } else if (target == "orders" || target == "kitchen" || target == "billing") {
                enqueueControl(line + '\n');
            }
            return;
        }

        if (!line.startsWith("DATA|"))
            return;
        const int idEnd = line.indexOf('|', 5);
        if (idEnd < 0)
            return;
        const QByteArray idBytes = line.mid(5, idEnd - 5);
        const QByteArray payload = line.mid(idEnd + 1);
        const QString id = QString::fromUtf8(idBytes);
        const int sourceEnd = id.indexOf(':');
        if (sourceEnd < 1)
            return;
        const QString source = id.left(sourceEnd);
        if (source != "orders" && source != "kitchen" && source != "billing")
            return;

        pthread_mutex_lock(&queueMutex);
        const bool alreadyDelivered = seenMessages.contains(id);
        pthread_mutex_unlock(&queueMutex);

        if (!alreadyDelivered) {
            if (!messageHandler || !messageHandler(payload)) {
                reportError(payload, "FIFO receiver rejected message; sender will retry.");
                return;
            }
            pthread_mutex_lock(&queueMutex);
            seenMessages.insert(id);
            pthread_mutex_unlock(&queueMutex);
        }
        enqueueControl("ACK|" + source.toUtf8() + "|" + idBytes + "\n");
    }
