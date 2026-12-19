#pragma once

#include "../../domain/Records.h"
#include "../../services/FifoEndpoint.h"
#include <pthread.h>
#include <semaphore.h>

#include <QVector>
#include <QQueue>
#include <QHash>

#include <functional>
#include <atomic>

class QObject;

namespace restaurant::modules {

class BillingDeliveryModule {
public:
    enum class MemoryAlgorithm { FirstFit, BestFit };
    struct BillCalculation {
        bool allocated = false;
        double total = 0.0;
        int fragmentationBytes = 0;
        int requestedBytes = 0;
        QString error;
    };

    BillingDeliveryModule();
    ~BillingDeliveryModule();

    void setMemoryAlgorithm(MemoryAlgorithm value);
    BillCalculation calculateBill(int order, const QStringList &dishes);
    void releaseBillBlock(int order);
    int maxRiders() const;
    bool tryAcquireRider();
    void releaseRider();
    int lastFragmentationBytes() const;
    int totalFragmentationBytes() const;
    void lockBills();
    void unlockBills();
    using BillCompletion = std::function<void(int, const BillCalculation &)>;
    void startBillingThread(QObject *context);
    void enqueueBill(int order, const QStringList &dishes, BillCompletion completion);
    void startDetachedDeliveryTracker(QObject *context, std::function<void()> callback);
    void notifyDeliveryAvailable();
    void stopThreads();
    bool startIpc(QObject *context,
                  std::function<void(int, const QString &, int)> readyCallback,
                  std::function<void(const QString &)> errorCallback);
    void stopIpc();
    void writeDeliveryStatus(int order);

private:
    struct BillingTask {
        int order;
        QStringList dishes;
        BillCompletion completion;
    };

    static void *billingThreadMain(void *context);
    static void *deliveryTrackerMain(void *context);

    MemoryAlgorithm algorithm = MemoryAlgorithm::FirstFit;
    sem_t availableRiders {};
    mutable pthread_mutex_t billsMutex {};
    QVector<int> memoryBlocks {256, 128, 384, 96, 512, 64, 768, 192, 1024, 1536};
    QVector<bool> allocatedBlocks;
    int lastFragmentation = 0;
    int accumulatedFragmentation = 0;
    QHash<int, int> orderBlocks;
    QHash<int, int> orderFragmentation;
    pthread_mutex_t billingQueueMutex {};
    sem_t billingTasksAvailable {};
    QQueue<BillingTask> billingTasks;
    pthread_t billingThread {};
    bool billingThreadStarted = false;
    bool stoppingBillingThread = false;
    QObject *billingContext = nullptr;
    pthread_t deliveryTrackerThread {};
    bool deliveryTrackerStarted = false;
    sem_t deliveryNotifications {};
    sem_t deliveryTrackerStopped {};
    std::atomic_bool stoppingDeliveryTracker {false};
    QObject *deliveryContext = nullptr;
    std::function<void()> deliveryCallback;
    FifoEndpoint fifoEndpoint;
};

}
