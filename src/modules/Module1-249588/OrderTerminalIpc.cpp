#include "OrderTerminalModule.h"

#include <QMetaObject>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace restaurant::modules {

bool OrderTerminalModule::createIpcFifos(
    std::function<void(const QString &)> errorCallback)
{
    fifoLockFd = ::open("/tmp/restaurant_system.instance.lock",
                        O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fifoLockFd < 0 || ::flock(fifoLockFd, LOCK_EX | LOCK_NB) != 0) {
        if (fifoLockFd >= 0) {
            ::close(fifoLockFd);
            fifoLockFd = -1;
        }
        if (errorCallback)
            errorCallback("Cannot acquire the restaurant FIFO instance lock.");
        return false;
    }

    const QStringList fifoPaths {
        "/tmp/orders_fifo", "/tmp/ready_fifo", "/tmp/status_fifo"
    };
    for (const QString &path : fifoPaths) {
        const QByteArray nativePath = path.toLocal8Bit();
        const bool created = ::mkfifo(nativePath.constData(), 0600) == 0;
        if (!created && errno != EEXIST) {
            if (errorCallback)
                errorCallback(QString("Cannot create FIFO %1: %2")
                    .arg(path, QString::fromLocal8Bit(strerror(errno))));
            return false;
        }
        struct stat details {};
        if (::lstat(nativePath.constData(), &details) != 0 || !S_ISFIFO(details.st_mode)) {
            if (errorCallback)
                errorCallback(QString("IPC path exists but is not a FIFO: %1").arg(path));
            return false;
        }
        if (created)
            ownedFifoIdentity.insert(path, qMakePair(
                static_cast<quint64>(details.st_dev), static_cast<quint64>(details.st_ino)));
    }
    return true;
}

void OrderTerminalModule::removeIpcFifos()
{
    for (auto it = ownedFifoIdentity.cbegin(); it != ownedFifoIdentity.cend(); ++it) {
        const QByteArray path = it.key().toLocal8Bit();
        struct stat details {};
        if (::lstat(path.constData(), &details) == 0 && S_ISFIFO(details.st_mode) &&
            static_cast<quint64>(details.st_dev) == it.value().first &&
            static_cast<quint64>(details.st_ino) == it.value().second)
            ::unlink(path.constData());
    }
    ownedFifoIdentity.clear();
    if (fifoLockFd >= 0) {
        ::flock(fifoLockFd, LOCK_UN);
        ::close(fifoLockFd);
        fifoLockFd = -1;
    }
}

bool OrderTerminalModule::startIpc(QObject *context, std::function<void(int)> statusCallback,
                                   std::function<void(const QString &)> errorCallback)
{
    if (!fifoEndpoint.start("orders", "/tmp/status_fifo", "/tmp/orders_fifo",
        [context, statusCallback](const QByteArray &line) {
            const QList<QByteArray> fields = line.split('|');
            bool validOrder = false;
            const int order = fields.value(0).toInt(&validOrder);
            if (!validOrder || fields.size() < 3 ||
                fields.value(1) != "PAID" || fields.value(2) != "DELIVERED")
                return false;
            return QMetaObject::invokeMethod(context, [statusCallback, order] {
                if (statusCallback)
                    statusCallback(order);
            }, Qt::QueuedConnection);
        },
        [this, context, errorCallback](const QByteArray &line, const QString &error) {
            bool validOrder = false;
            const int order = line.left(line.indexOf('|')).toInt(&validOrder);
            const QString message = QString("Orders FIFO 1 write failed for order=%1: %2")
                .arg(order).arg(error);
            QMetaObject::invokeMethod(context, [this, errorCallback, message, order, validOrder] {
                if (validOrder) {
                    setOrderStatus(order, "Kitchen communication failed");
                    releaseOrderSlot(order);
                }
                if (errorCallback)
                    errorCallback(message);
            }, Qt::QueuedConnection);
        }, FifoEndpoint::WriterThreadMode::Detached))
        return false;
    stoppingScheduler = false;
    schedulerStarted = pthread_create(&schedulerThread, nullptr, schedulerMain, this) == 0;
    if (!schedulerStarted) {
        fifoEndpoint.stop();
        return false;
    }
    return true;
}

void OrderTerminalModule::stopIpc()
{
    if (schedulerStarted) {
        stoppingScheduler = true;
        sem_post(&dispatchAvailable);
        pthread_join(schedulerThread, nullptr);
        schedulerStarted = false;
    }
    fifoEndpoint.stop();
}

void OrderTerminalModule::writeOrder(int order, int table, const QVector<OrderedDish> &dishes)
{
    pthread_mutex_lock(&orderQueueMutex);
    jobs.append({order, table, dishes, qMax(1, dishes.size()), std::chrono::steady_clock::now()});
    pthread_mutex_unlock(&orderQueueMutex);
    sem_post(&dispatchAvailable);
}

void *OrderTerminalModule::schedulerMain(void *context)
{
    auto *module = static_cast<OrderTerminalModule *>(context);
    for (;;) {
        while (sem_wait(&module->dispatchAvailable) != 0 && errno == EINTR) {}
        pthread_mutex_lock(&module->orderQueueMutex);
        if (module->stoppingScheduler && module->jobs.isEmpty()) {
            pthread_mutex_unlock(&module->orderQueueMutex);
            break;
        }
        if (module->jobs.isEmpty()) {
            pthread_mutex_unlock(&module->orderQueueMutex);
            continue;
        }
        TerminalJob job = module->jobs.takeFirst();
        const bool roundRobin =
            module->scheduling == SchedulingAlgorithm::RoundRobin;
        if (roundRobin && --job.remainingUnits > 0) {
            module->jobs.append(job);
            pthread_mutex_unlock(&module->orderQueueMutex);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            sem_post(&module->dispatchAvailable);
            continue;
        }
        const qint64 waited = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - job.queuedAt).count();
        module->orderWaitTimes.insert(job.order, waited);
        pthread_mutex_unlock(&module->orderQueueMutex);
        QStringList encodedDishes;
        for (const OrderedDish &dish : job.dishes)
            encodedDishes.append(QString("%1@%2").arg(dish.name).arg(dish.cookSeconds));
        module->fifoEndpoint.enqueueWrite(QString("%1|%2|%3").arg(job.order)
            .arg(job.table).arg(encodedDishes.join(',')).toUtf8());
    }
    return nullptr;
}

qint64 OrderTerminalModule::takeWaitingMilliseconds(int orderNumber)
{
    pthread_mutex_lock(&orderQueueMutex);
    const qint64 wait = orderWaitTimes.take(orderNumber);
    pthread_mutex_unlock(&orderQueueMutex);
    return wait;
}

}
