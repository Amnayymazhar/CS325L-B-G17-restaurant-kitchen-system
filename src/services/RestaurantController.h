#pragma once

#include "../domain/Records.h"
#include "../modules/Module1-249588/OrderTerminalModule.h"
#include "../modules/Module2-249575/KitchenModule.h"
#include "../modules/Module3-249578/BillingDeliveryModule.h"
#include "PosixWorkerProcess.h"

#include <QObject>
#include <QQueue>
#include <QSet>
#include <QHash>
#include <QElapsedTimer>
#include <QTimer>
#include <atomic>
#include <memory>
#include <sys/types.h>

class RestaurantController : public QObject
{
    Q_OBJECT

public:
    explicit RestaurantController(QObject *parent = nullptr);
    ~RestaurantController() override;

    void placeOrder(int table, const QString &dishText, int deliverySeconds);
    void setDishScheduling(const QString &algorithm);
    void setTerminalScheduling(const QString &algorithm);
    void setMemoryScheduling(const QString &algorithm);
    void setKitchenPaused(bool paused);
    int activeOrderCount() const;

signals:
    void orderAccepted(int order);
    void ordersChanged(const OrderList &orders);
    void kitchenChanged(const DishList &dishes);
    void billsChanged(const BillList &bills, double totalSales);
    void experimentsChanged(const ExperimentSnapshot &snapshot);
    void statusMessage(const QString &message);
    void orderRejected(const QString &message);

private:
    enum class WorkerRole { Chef, Rider };

    struct PendingDish { int order; QString name; int seconds; int priority; };
    struct WorkerInfo { WorkerRole role; int order; QString dish; int seconds; int stoveNumber = 0; };

    QString workerPath;
    QString schedulingAlgorithm = "SJF";
    QString terminalSchedulingAlgorithm = "FCFS";
    QString memorySchedulingAlgorithm = "First Fit";
    OrderList orders;
    DishList kitchenDishes;
    BillList bills;
    QQueue<PendingDish> waitingDishes;
    QQueue<int> waitingDeliveries;
    QHash<PosixWorkerProcess *, WorkerInfo> workers;
    QHash<int, PosixWorkerProcess *> chefByOrder;
    QHash<qint64, int> riderOrderByPid;
    QHash<PosixWorkerProcess *, QByteArray> outputBuffers;
    QSet<int> billedOrders;
    QSet<int> completedRiderOrders;
    QSet<int> riderOutputCompleted;
    QSet<int> heldOrderSlots;
    int nextOrder = 1;
    int activeChefs = 0;
    int activeRiders = 0;
    pid_t chefProcessGroup = -1;
    double totalSales = 0.0;
    bool kitchenPaused = false;
    bool shuttingDown = false;
    bool ipcReady = false;
    int fifoLockFd = -1;
    QTimer signalPollTimer;
    qint64 pauseStartedAtMs = -1;
    qint64 latestPauseDurationMs = 0;
    qint64 accumulatedPauseDurationMs = 0;
    QVector<QPointF> pauseCompletionSamples;
    QElapsedTimer clock;
    QHash<int, qint64> acceptedAt;
    QHash<int, qint64> chefStartedAt;
    QHash<int, int> deliveryDurations;
    QSet<int> startedOrders;
    QSet<int> cookingOrders;
    QHash<int, std::shared_ptr<std::atomic_bool>> cookingTaskByOrder;
    QHash<int, QStringList> billingReadyDishes;
    QVector<qint64> fcfsActualWaitingMs;
    QVector<qint64> roundRobinActualWaitingMs;
    QVector<qint64> sjfActualTurnaroundMs;
    QVector<qint64> priorityActualTurnaroundMs;
    QVector<int> firstFitActualWaste;
    QVector<int> bestFitActualWaste;
    QVector<QPair<qint64, qint64>> pauseIntervals;

    restaurant::modules::OrderTerminalModule orderTerminalModule;
    restaurant::modules::KitchenModule kitchenModule;
    restaurant::modules::BillingDeliveryModule billingModule;
    QString ordersFifo = "/tmp/orders_fifo";
    QString readyFifo = "/tmp/ready_fifo";
    QString statusFifo = "/tmp/status_fifo";
    QHash<QString, QPair<quint64, quint64>> ownedFifoIdentity;

/// khalil comit
    void launchWorker(WorkerRole role, int order, const QString &dish, int seconds,
                      int stoveNumber = 0);
    void queueCookingTask(int order, const QString &dish, int seconds);
    void handleChefFailure(PosixWorkerProcess *process, const WorkerInfo &info);
    void consumeOutput(PosixWorkerProcess *process);
    void handleWorkerLine(PosixWorkerProcess *process, const QByteArray &line);
    void scheduleChefs();
    void finishDish(int order, const QString &dish);
    void createBillIfReady(int order);
    void completeBilling(int order,
        const restaurant::modules::BillingDeliveryModule::BillCalculation &calculation);
    void dispatchRiders();
    void completeRiderDelivery(int order);
    void finishDelivery(int order);
    void updateOrder(int number, const QString &status);
    void publishOrders();
    void publishKitchen();
    void publishBills();
    int orderIndex(int number) const;
    int billIndex(int number) const;
    bool createFifos();
    void removeFifos();
    void releaseOrderSlot(int order);
    void handleKitchenOrder(int order, int table, const QVector<OrderedDish> &dishes);
    void handleBillingReady(int order, const QString &dish, int cookingSeconds);
    void handleDeliveredStatus(int order);
    void publishExperiments();
    ExperimentSnapshot experimentSnapshot() const;
};