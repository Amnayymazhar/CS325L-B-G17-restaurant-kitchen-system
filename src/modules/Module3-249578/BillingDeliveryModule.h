#pragma once

#include "../../domain/Records.h"
#include "../../services/FifoEndpoint.h"

#include <QObject>
#include <QByteArray>
#include <QHash>
#include <QQueue>
#include <QSet>
#include <QTimer>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <pthread.h>
#include <semaphore.h>

class PosixWorkerProcess;

namespace restaurant::modules {

class BillingDeliveryModule : public QObject {
public:
    enum class MemoryAlgorithm { FirstFit, BestFit };
    struct Callbacks {
        std::function<void(const BillList &, double)> billsChanged;
        std::function<void(int, const QString &)> orderStatus;
        std::function<void(const QString &)> statusMessage;
        std::function<void(MemoryAlgorithm, int)> fragmentationMeasured;
    };

    explicit BillingDeliveryModule(QObject *parent = nullptr);
    ~BillingDeliveryModule();

    void setCallbacks(Callbacks callbacks);
    void setMemoryAlgorithm(MemoryAlgorithm value);
    void configureRiders(const QString &executablePath,
                         std::function<int(int)> deliveryDurationSeconds);
    void startThreads();
    void notifyDishReady(int order, const QString &dish, const QStringList &orderDishes);
    bool isDelivered(int order) const;
    void recordBillingFailure(int order, const QString &billStatus,
                              const QString &orderStatus);
    void markDeliveryStatusFailed(int order);
    void stopThreads();
    bool startIpc(QObject *context,
                  std::function<void(int, const QString &, int)> readyCallback,
                  std::function<void(const QString &)> errorCallback);
    void stopIpc();

private:
    struct BillCalculation {
        bool allocated = false;
        double total = 0.0;
        int fragmentationBytes = 0;
        int requestedBytes = 0;
        QString error;
        MemoryAlgorithm algorithm = MemoryAlgorithm::FirstFit;
    };
    struct BillingTask { int order; QStringList dishes; };
    struct RiderInfo { int order = 0; };

    static void *billingThreadMain(void *context);
    static void *deliveryTrackerMain(void *context);
    void enqueueBill(int order, const QStringList &dishes);
    BillCalculation calculateBill(int order, const QStringList &dishes);
    void completeBilling(const BillingTask &task, const BillCalculation &calculation);
    void dispatchRiders();
    void launchRider(int order, int seconds);
    void consumeRiderOutput(PosixWorkerProcess *process);
    void handleRiderLine(PosixWorkerProcess *process, const QByteArray &line);
    void handleRiderFailure(const RiderInfo &info);
    void completeRiderDelivery(int order);
    void pollDeliverySignals();
    void releaseBillBlock(int order);
    void writeDeliveryStatus(int order);
    bool tryAcquireRider();
    void releaseRider();
    void notifyDeliveryAvailable();
    void setupSignalHandling();
    void publishBills();
    int billIndex(int order) const;
    void stopRiderWorkers();

    Callbacks callbacks;
    MemoryAlgorithm algorithm = MemoryAlgorithm::FirstFit;
    QString workerExecutable;
    std::function<int(int)> deliveryDuration;
    mutable pthread_mutex_t billsMutex {};
    BillList billRecords;
    double salesTotal = 0.0;
    QVector<int> memoryBlocks {256, 128, 384, 96, 512, 64, 768, 192, 1024, 1536};
    QVector<bool> allocatedBlocks;
    QHash<int, int> orderBlocks;
    QSet<int> queuedBills;
    QHash<int, QStringList> readyDishesByOrder;
    pthread_mutex_t billingQueueMutex {};
    sem_t billingTasksAvailable {};
    QQueue<BillingTask> billingTasks;
    pthread_t billingThread {};
    bool billingThreadStarted = false;
    bool stoppingBillingThread = false;
    pthread_t deliveryTrackerThread {};
    bool deliveryTrackerStarted = false;
    sem_t availableRiders {};
    sem_t deliveryNotifications {};
    sem_t deliveryTrackerStopped {};
    std::atomic_bool stoppingDeliveryTracker {false};
    QQueue<int> waitingDeliveries;
    QSet<int> completedRiderOrders;
    QSet<int> riderOutputCompleted;
    QHash<qint64, int> riderOrderByPid;
    QHash<PosixWorkerProcess *, RiderInfo> riderWorkers;
    QHash<PosixWorkerProcess *, QByteArray> outputBuffers;
    int activeRiders = 0;
    QTimer signalPollTimer;
    bool stoppingRiderWorkers = false;
    bool signalHandlersReady = false;
    bool ownsIpcEndpoints = false;
    FifoEndpoint fifoEndpoint;
};

}
