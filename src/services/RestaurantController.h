#pragma once

#include "../domain/Records.h"
#include "../modules/Module1-249588/OrderTerminalModule.h"
#include "../modules/Module2-249575/KitchenModule.h"
#include "../modules/Module3-249578/BillingDeliveryModule.h"

#include <QObject>
#include <QHash>
#include <QElapsedTimer>
#include <QStringList>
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
    QString workerPath;
    bool kitchenPaused = false;
    bool shuttingDown = false;
    bool ipcReady = false;
    QTimer signalPollTimer;
    qint64 pauseStartedAtMs = -1;
    qint64 latestPauseDurationMs = 0;
    qint64 accumulatedPauseDurationMs = 0;
    QVector<QPointF> pauseCompletionSamples;
    QElapsedTimer clock;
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
    void finishDelivery(int order);
    void updateOrder(int number, const QString &status);
    void publishOrders();
    void handleKitchenOrder(int order, int table, const QVector<OrderedDish> &dishes);
    void handleBillingReady(int order, const QString &dish, int cookingSeconds);
    void handleDeliveredStatus(int order);
    void publishExperiments();
    ExperimentSnapshot experimentSnapshot() const;
};