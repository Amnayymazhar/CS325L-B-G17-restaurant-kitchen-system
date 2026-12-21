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
    struct WorkerInfo { int order; };

    QString workerPath;
    QString memorySchedulingAlgorithm = "First Fit";
    BillList bills;
    QQueue<int> waitingDeliveries;
    QHash<PosixWorkerProcess *, WorkerInfo> workers;
    QHash<qint64, int> riderOrderByPid;
    QHash<PosixWorkerProcess *, QByteArray> outputBuffers;
    QSet<int> billedOrders;
    QSet<int> completedRiderOrders;
    QSet<int> riderOutputCompleted;
    int activeRiders = 0;
    double totalSales = 0.0;
    bool kitchenPaused = false;
    bool shuttingDown = false;
    bool ipcReady = false;
    QTimer signalPollTimer;
    qint64 pauseStartedAtMs = -1;
    qint64 latestPauseDurationMs = 0;
    qint64 accumulatedPauseDurationMs = 0;
    QVector<QPointF> pauseCompletionSamples;
    QElapsedTimer clock;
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

/// khalil comit
    void launchRiderWorker(int order, int seconds);
    void consumeOutput(PosixWorkerProcess *process);
    void handleWorkerLine(PosixWorkerProcess *process, const QByteArray &line);
    void createBillIfReady(int order);
    void completeBilling(int order,
        const restaurant::modules::BillingDeliveryModule::BillCalculation &calculation);
    void dispatchRiders();
    void completeRiderDelivery(int order);
    void finishDelivery(int order);
    void updateOrder(int number, const QString &status);
    void publishOrders();
    void publishBills();
    int billIndex(int number) const;
    void handleKitchenOrder(int order, int table, const QVector<OrderedDish> &dishes);
    void handleBillingReady(int order, const QString &dish, int cookingSeconds);
    void handleDeliveredStatus(int order);
    void publishExperiments();
    ExperimentSnapshot experimentSnapshot() const;
};