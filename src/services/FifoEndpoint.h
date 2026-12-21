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
    enum class WriterThreadMode { Joinable, Detached };

    FifoEndpoint() = default;
    FifoEndpoint(const FifoEndpoint &) = delete;
    FifoEndpoint &operator=(const FifoEndpoint &) = delete;

    ~FifoEndpoint() { stop(); }

    bool start(QString endpointName, QString readPath, QString writePath,
               MessageHandler onMessage, ErrorHandler onError,
               WriterThreadMode writerThreadMode = WriterThreadMode::Joinable)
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
        writerDetached = writerThreadMode == WriterThreadMode::Detached;
        writerExited = false;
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
        pthread_attr_t writerAttributes {};
        pthread_attr_t *attributes = nullptr;
        if (writerDetached) {
            if (pthread_attr_init(&writerAttributes) != 0) {
                stoppingReader = true;
                pthread_join(readerThread, nullptr);
                readerStarted = false;
                destroySync();
                return false;
            }
            if (pthread_attr_setdetachstate(
                    &writerAttributes, PTHREAD_CREATE_DETACHED) != 0) {
                pthread_attr_destroy(&writerAttributes);
                stoppingReader = true;
                pthread_join(readerThread, nullptr);
                readerStarted = false;
                destroySync();
                return false;
            }
            attributes = &writerAttributes;
        }
        const int writerCreateResult =
            pthread_create(&writerThread, attributes, writerMain, this);
        if (writerDetached)
            pthread_attr_destroy(&writerAttributes);
        if (writerCreateResult != 0) {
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
            if (writerDetached) {
                while (!writerExited)
                    pthread_cond_wait(&queueChanged, &queueMutex);
                pthread_mutex_unlock(&queueMutex);
            } else {
                pthread_mutex_unlock(&queueMutex);
                pthread_join(writerThread, nullptr);
            }
            writerStarted = false;
            writerDetached = false;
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
    bool writerDetached = false;
    bool writerExited = false;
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
 //next commit from here
    bool sendFrame(const QByteArray &frame)
    {
        const QByteArray path = outputPath.toLocal8Bit();
        const auto retryDelay = std::chrono::milliseconds(100);
        int descriptor = -1;
        while (!stoppingWriter) {
            descriptor = ::open(path.constData(), O_WRONLY | O_NONBLOCK);
            if (descriptor >= 0)
                break;
            if (errno != ENXIO && errno != EINTR && errno != ENOENT)
                return false;
            std::this_thread::sleep_for(retryDelay);
        }
        if (descriptor < 0)
            return false;

        ssize_t result;
        do {
            result = ::write(descriptor, frame.constData(), static_cast<size_t>(frame.size()));
        } while (result < 0 && errno == EINTR && !stoppingWriter);
        const int writeError = errno;
        ::close(descriptor);
        if (result == frame.size())
            return true;
        if (result < 0 && (writeError == EAGAIN || writeError == EWOULDBLOCK))
            return false;
        return false;
    }

    static void *readerMain(void *context)
    {
        auto *endpoint = static_cast<FifoEndpoint *>(context);
        const QByteArray path = endpoint->inputPath.toLocal8Bit();
        int descriptor = -1;
        QByteArray buffer;
        while (!endpoint->stoppingReader) {
            if (descriptor < 0)
                descriptor = ::open(path.constData(), O_RDONLY | O_NONBLOCK);
            if (descriptor < 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            pollfd watched {descriptor, POLLIN, 0};
            const int ready = ::poll(&watched, 1, 100);
            if (ready <= 0)
                continue;
            if (!(watched.revents & POLLIN)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            char bytes[2048];
            for (;;) {
                const ssize_t count = ::read(descriptor, bytes, sizeof(bytes));
                if (count > 0) {
                    buffer.append(bytes, static_cast<int>(count));
                    continue;
                }
                if (count < 0 && errno == EINTR)
                    continue;
                break;
            }
            int newline = -1;
            while ((newline = buffer.indexOf('\n')) >= 0) {
                const QByteArray line = buffer.left(newline).trimmed();
                buffer.remove(0, newline + 1);
                if (!line.isEmpty())
                    endpoint->receiveLine(line);
            }
        }
        if (descriptor >= 0)
            ::close(descriptor);
        return nullptr;
    }

    static void *writerMain(void *context)
    {
        auto *endpoint = static_cast<FifoEndpoint *>(context);
        const auto retryDelay = std::chrono::milliseconds(250);
        for (;;) {
            Outbound message;
            QList<QByteArray> failures;
            pthread_mutex_lock(&endpoint->queueMutex);
            for (;;) {
                if (endpoint->stoppingWriter) {
                    for (auto it = endpoint->pendingMessages.cbegin();
                         it != endpoint->pendingMessages.cend(); ++it)
                        failures.append(it->payload);
                    endpoint->pendingMessages.clear();
                    endpoint->outbound.clear();
                    pthread_mutex_unlock(&endpoint->queueMutex);
                    for (const QByteArray &payload : failures)
                        endpoint->reportError(payload, "FIFO delivery stopped before acknowledgement.");
                    pthread_mutex_lock(&endpoint->queueMutex);
                    endpoint->writerExited = true;
                    pthread_cond_broadcast(&endpoint->queueChanged);
                    pthread_mutex_unlock(&endpoint->queueMutex);
                    return nullptr;
                }
                if (!endpoint->outbound.isEmpty()) {
                    message = endpoint->outbound.dequeue();
                    break;
                }

                const auto now = std::chrono::steady_clock::now();
                auto due = endpoint->pendingMessages.end();
                for (auto it = endpoint->pendingMessages.begin();
                     it != endpoint->pendingMessages.end(); ++it) {
                    if (it->nextAttempt <= now) {
                        due = it;
                        break;
                    }
                }
                if (due != endpoint->pendingMessages.end()) {
                    message = {due->frame, due.key(), true};
                    break;
                }
                timespec deadline {};
                clock_gettime(CLOCK_REALTIME, &deadline);
                deadline.tv_nsec += 250000000;
                if (deadline.tv_nsec >= 1000000000) {
                    ++deadline.tv_sec;
                    deadline.tv_nsec -= 1000000000;
                }
                pthread_cond_timedwait(&endpoint->queueChanged, &endpoint->queueMutex, &deadline);
            }
            if (message.tracked && endpoint->pendingMessages.contains(message.id))
                endpoint->pendingMessages[message.id].nextAttempt =
                    std::chrono::steady_clock::now() + retryDelay;
            pthread_mutex_unlock(&endpoint->queueMutex);

            if (!endpoint->sendFrame(message.frame) && !message.tracked) {
                pthread_mutex_lock(&endpoint->queueMutex);
                endpoint->outbound.enqueue(message);
                pthread_cond_signal(&endpoint->queueChanged);
                pthread_mutex_unlock(&endpoint->queueMutex);
            }
        }
    }
};
