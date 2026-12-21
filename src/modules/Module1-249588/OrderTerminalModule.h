#pragma once

#include "../../domain/Records.h"
#include "../../services/FifoEndpoint.h"
#include <QPair>
#include <QString>
#include <optional>
#include <pthread.h>
#include <semaphore.h>

#include <QQueue>
#include <QHash>
#include <QSet>
#include <functional>
#include <chrono>
#include <atomic>
#include <QByteArray>
#include <QStringList>

class QObject;
class PosixWorkerProcess;

namespace restaurant::modules {

class OrderTerminalModule {
public:
    enum class SchedulingAlgorithm { FCFS, RoundRobin };

    struct OrderSubmission {
        bool accepted = false;
        int number = 0;
        QVector<OrderedDish> dishes;
        QString error;
    };

    OrderTerminalModule();
    ~OrderTerminalModule();

    void setScheduling(SchedulingAlgorithm algorithm);
    SchedulingAlgorithm schedulingAlgorithm() const;
    OrderSubmission createOrder(int table, const QString &dishText, int deliverySeconds,
                                bool ipcAvailable, qint64 acceptedAtMs);
    int activeOrderCount() const;
    OrderList orderRecords() const;
    std::optional<OrderRecord> orderRecord(int number) const;
    std::optional<qint64> acceptedAtMilliseconds(int number) const;
    int deliveryDurationSeconds(int number) const;
    bool setOrderStatus(int number, const QString &status);
    bool markCookingStarted(int number, qint64 startedAtMs);
    std::optional<qint64> acceptKitchenOrder(
        int order, int table, const QVector<OrderedDish> &dishes);
    bool markDishReady(int order);
    std::optional<qint64> completeOrder(int order, qint64 completedAtMs);
    void releaseOrderSlot(int order);
    bool startIpc(QObject *context, std::function<void(int)> statusCallback,
                  std::function<void(const QString &)> errorCallback);
    bool createIpcFifos(std::function<void(const QString &)> errorCallback);
    void removeIpcFifos();
    void configureTerminalWorkers(QObject *owner, const QString &workerPath,
                                  std::function<void(int, const QString &)> errorCallback);
    bool submitTerminalOrder(int order, int table, const QVector<OrderedDish> &dishes);
    void stopTerminalWorkers();
    void stopIpc();
    void writeOrder(int order, int table, const QVector<OrderedDish> &dishes);
    qint64 takeWaitingMilliseconds(int orderNumber);

private:
    bool tryReserveOrder();
    void releaseOrder();

    struct TerminalJob {
        int order;
        int table;
        QVector<OrderedDish> dishes;
        int remainingUnits;
        std::chrono::steady_clock::time_point queuedAt;
    };
    struct TerminalInfo {
        int table = 0;
        QSet<int> pendingOrders;
        QByteArray outputBuffer;
    };
    static void *schedulerMain(void *context);
    void consumeTerminalOutput(PosixWorkerProcess *process);
    void failTerminalOrders(PosixWorkerProcess *process, const QString &reason);
    void reportTerminalError(int order, const QString &reason);

    SchedulingAlgorithm scheduling = SchedulingAlgorithm::FCFS;
    OrderList records;
    QHash<int, qint64> orderAcceptedAtMs;
    QHash<int, int> deliverySecondsByOrder;
    QSet<int> heldOrderSlots;
    int nextOrderNumber = 1;
    sem_t waitingOrderSlots {};
    mutable pthread_mutex_t orderQueueMutex {};
    QVector<TerminalJob> jobs;
    QHash<int, qint64> orderWaitTimes;
    sem_t dispatchAvailable {};
    pthread_t schedulerThread {};
    bool schedulerStarted = false;
    std::atomic_bool stoppingScheduler {false};
    FifoEndpoint fifoEndpoint;
    int fifoLockFd = -1;
    QHash<QString, QPair<quint64, quint64>> ownedFifoIdentity;
    QObject *terminalOwner = nullptr;
    QString workerExecutable;
    std::function<void(int, const QString &)> terminalErrorCallback;
    QHash<int, PosixWorkerProcess *> terminalByTable;
    QHash<PosixWorkerProcess *, TerminalInfo> terminalProcesses;
    bool stoppingTerminals = false;
};

}
