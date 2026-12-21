#include "OrderTerminalModule.h"
#include "../../services/PosixWorkerProcess.h"

#include <QMetaObject>
#include <QObject>
#include <QProcess>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
namespace restaurant::modules {

OrderTerminalModule::OrderTerminalModule()
{
    sem_init(&waitingOrderSlots, 0, 10);
    pthread_mutex_init(&orderQueueMutex, nullptr);
    sem_init(&dispatchAvailable, 0, 0);
}

OrderTerminalModule::~OrderTerminalModule()
{
    stopTerminalWorkers();
    stopIpc();
    removeIpcFifos();
    sem_destroy(&dispatchAvailable);
    pthread_mutex_destroy(&orderQueueMutex);
    sem_destroy(&waitingOrderSlots);
}

void OrderTerminalModule::configureTerminalWorkers(
    QObject *owner, const QString &path,
    std::function<void(int, const QString &)> errorCallback)
{
    terminalOwner = owner;
    workerExecutable = path;
    terminalErrorCallback = std::move(errorCallback);
}

bool OrderTerminalModule::submitTerminalOrder(
    int order, int table, const QVector<OrderedDish> &dishes)
{
    if (!terminalOwner || workerExecutable.isEmpty() || dishes.isEmpty()) {
        if (terminalErrorCallback)
            terminalErrorCallback(order, "Terminal worker is not configured or order has no dishes.");
        return false;
    }

    PosixWorkerProcess *process = terminalByTable.value(table, nullptr);
    if (!process || process->state() != QProcess::Running) {
        process = new PosixWorkerProcess(terminalOwner);
        terminalByTable.insert(table, process);
        terminalProcesses.insert(process, TerminalInfo{table, {}, {}});
        QObject::connect(process, &PosixWorkerProcess::readyReadStandardOutput, terminalOwner,
            [this, process] { consumeTerminalOutput(process); });
        QObject::connect(process, &PosixWorkerProcess::finished, terminalOwner,
            [this, process](int, QProcess::ExitStatus) {
                if (!stoppingTerminals && terminalProcesses.contains(process))
                    failTerminalOrders(process, "Terminal worker exited before acknowledging its orders.");
                terminalProcesses.remove(process);
                for (auto it = terminalByTable.begin(); it != terminalByTable.end();) {
                    if (it.value() == process)
                        it = terminalByTable.erase(it);
                    else
                        ++it;
                }
                process->deleteLater();
            });
        QObject::connect(process, &PosixWorkerProcess::errorOccurred, terminalOwner,
            [this, process](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart && terminalProcesses.contains(process))
                    failTerminalOrders(process, "Terminal worker could not be started.");
            });
        terminalProcesses[process].pendingOrders.insert(order);
        if (!process->start(workerExecutable, {"terminal"})) {
            failTerminalOrders(process, "Terminal worker could not be started.");
            terminalProcesses.remove(process);
            terminalByTable.remove(table);
            process->deleteLater();
            return false;
        }
    }

    terminalProcesses[process].pendingOrders.insert(order);
    QStringList encodedDishes;
    for (const OrderedDish &dish : dishes)
        encodedDishes.append(QString("%1@%2").arg(dish.name).arg(dish.cookSeconds));
    const QByteArray command = QString("order=%1|table=%2|dishes=%3\n")
        .arg(order).arg(table).arg(encodedDishes.join(',')).toUtf8();
    if (!process->writeToStandardInput(command)) {
        terminalProcesses[process].pendingOrders.remove(order);
        if (terminalErrorCallback)
            terminalErrorCallback(order, "Terminal worker did not accept the order on its stdin pipe.");
        return false;
    }
    return true;
}

void OrderTerminalModule::consumeTerminalOutput(PosixWorkerProcess *process)
{
    if (!terminalProcesses.contains(process))
        return;
    TerminalInfo &info = terminalProcesses[process];
    info.outputBuffer += process->readAllStandardOutput();
    int newline = -1;
    while ((newline = info.outputBuffer.indexOf('\n')) >= 0) {
        const QByteArray line = info.outputBuffer.left(newline).trimmed();
        info.outputBuffer.remove(0, newline + 1);
        if (!line.startsWith("ORDER|"))
            continue;

        int order = 0;
        int table = info.table;
        QVector<OrderedDish> dishes;
        const QStringList fields = QString::fromUtf8(line).split('|');
        for (const QString &field : fields) {
            if (field.startsWith("order="))
                order = field.mid(6).toInt();
            else if (field.startsWith("table="))
                table = field.mid(6).toInt();
            else if (field.startsWith("dishes=")) {
                for (const QString &encoded : field.mid(7).split(',', QString::SkipEmptyParts)) {
                    const int separator = encoded.lastIndexOf('@');
                    bool validDuration = false;
                    const int duration = separator >= 0
                        ? encoded.mid(separator + 1).toInt(&validDuration) : 0;
                    const QString name = separator >= 0 ? encoded.left(separator).trimmed() : QString();
                    if (!name.isEmpty() && validDuration && duration > 0)
                        dishes.append({name, duration});
                }
            }
        }
        if (order <= 0 || dishes.isEmpty() || !info.pendingOrders.remove(order)) {
            failTerminalOrders(process, "Terminal worker returned a malformed or unrequested order.");
            continue;
        }
        writeOrder(order, table, dishes);
    }
}

void OrderTerminalModule::failTerminalOrders(PosixWorkerProcess *process, const QString &reason)
{
    auto it = terminalProcesses.find(process);
    if (it == terminalProcesses.end())
        return;
    const QSet<int> pending = it->pendingOrders;
    it->pendingOrders.clear();
    if (terminalErrorCallback) {
        for (int order : pending)
            terminalErrorCallback(order, reason);
    }
}

void OrderTerminalModule::stopTerminalWorkers()
{
    stoppingTerminals = true;
    const auto processes = terminalProcesses.keys();
    for (PosixWorkerProcess *process : processes) {
        if (!process || process->state() != QProcess::Running)
            continue;
        process->writeToStandardInput("QUIT\n");
        if (!process->waitForFinished(300)) {
            process->terminate();
            if (!process->waitForFinished(300)) {
                process->kill();
                process->waitForFinished(300);
            }
        }
        process->disconnect();
        process->deleteLater();
    }
    terminalProcesses.clear();
    terminalByTable.clear();
    stoppingTerminals = false;
}

void OrderTerminalModule::setScheduling(SchedulingAlgorithm algorithm)
{
    pthread_mutex_lock(&orderQueueMutex);
    scheduling = algorithm;
    pthread_mutex_unlock(&orderQueueMutex);
}

bool OrderTerminalModule::tryReserveOrder()
{
    return sem_trywait(&waitingOrderSlots) == 0;
}

void OrderTerminalModule::releaseOrder()
{
    sem_post(&waitingOrderSlots);
}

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
        [context, errorCallback](const QByteArray &line, const QString &error) {
            const int order = line.left(line.indexOf('|')).toInt();
            const QString message = QString("Orders FIFO 1 write failed for order=%1: %2")
                .arg(order).arg(error);
            QMetaObject::invokeMethod(context, [errorCallback, message] {
                if (errorCallback)
                    errorCallback(message);
            }, Qt::QueuedConnection);
        }))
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
