#include "RestaurantController.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <csignal>

namespace {
volatile sig_atomic_t shutdownRequested = 0;

void handleApplicationSignal(int signalNumber)
{
    if (signalNumber == SIGINT)
        shutdownRequested = 1;
}

}

RestaurantController::RestaurantController(QObject *parent)
    : QObject(parent), workerPath(QCoreApplication::applicationDirPath() + "/restaurant_worker")
{
    clock.start();
    struct sigaction action {};
    action.sa_handler = handleApplicationSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGINT, &action, nullptr);
    struct sigaction ignorePipeAction {};
    ignorePipeAction.sa_handler = SIG_IGN;
    sigemptyset(&ignorePipeAction.sa_mask);
    sigaction(SIGPIPE, &ignorePipeAction, nullptr);
    signalPollTimer.setInterval(50);
    connect(&signalPollTimer, &QTimer::timeout, this, [this] {
        if (shutdownRequested) {
            shutdownRequested = 0;
            QCoreApplication::quit();
        }
    });
    signalPollTimer.start();
    billingModule.setCallbacks({
        [this](const BillList &bills, double totalSales) {
            if (!shuttingDown)
                emit billsChanged(bills, totalSales);
        },
        [this](int order, const QString &status) {
            if (!shuttingDown)
                updateOrder(order, status);
        },
        [this](const QString &message) {
            if (!shuttingDown)
                emit statusMessage(message);
        },
        [this](restaurant::modules::BillingDeliveryModule::MemoryAlgorithm algorithm,
               int fragmentationBytes) {
            if (shuttingDown)
                return;
            if (algorithm == restaurant::modules::BillingDeliveryModule::MemoryAlgorithm::BestFit)
                bestFitActualWaste.append(fragmentationBytes);
            else
                firstFitActualWaste.append(fragmentationBytes);
            publishExperiments();
        }
    });
    billingModule.configureRiders(workerPath,
        [this](int order) { return orderTerminalModule.deliveryDurationSeconds(order); });
    billingModule.startThreads();
    kitchenModule.configureWorkers(workerPath);
    kitchenModule.setCallbacks({
        [this](const DishList &dishes) {
            if (!shuttingDown)
                emit kitchenChanged(dishes);
        },
        [this](int order) {
            if (shuttingDown)
                return;
            orderTerminalModule.markCookingStarted(order, clock.elapsed());
            updateOrder(order, "Cooking");
        },
        [this](int order, const QString &status) {
            if (!shuttingDown)
                updateOrder(order, status);
        },
        [this](const QString &message) {
            if (!shuttingDown)
                emit statusMessage(message);
        },
        [this](qint64 turnaroundMs, bool priority) {
            if (shuttingDown)
                return;
            if (priority)
                priorityActualTurnaroundMs.append(turnaroundMs);
            else
                sjfActualTurnaroundMs.append(turnaroundMs);
            publishExperiments();
        }
    });
    if (!QFileInfo::exists(workerPath))
        emit statusMessage("Worker executable is missing beside the app: " + workerPath);

    ipcReady = orderTerminalModule.createIpcFifos(
        [this](const QString &message) { emit statusMessage(message); });
    if (!ipcReady) {
        emit statusMessage("Restaurant IPC is unavailable; another instance may own the FIFO endpoints.");
        return;
    }
    const auto ipcError = [this](const QString &message) {
        const auto match = QRegularExpression("order=(\\d+)").match(message);
        const int order = match.hasMatch() ? match.captured(1).toInt() : 0;
        if (order > 0 && message.startsWith("Kitchen FIFO 2")) {
            billingModule.recordBillingFailure(
                order, "Billing failed: Kitchen FIFO 2 write error", "Billing failed");
        } else if (order > 0 && message.startsWith("Billing FIFO 3")) {
            updateOrder(order, "Delivery status failed");
            billingModule.markDeliveryStatusFailed(order);
            orderTerminalModule.releaseOrderSlot(order);
        }
        emit statusMessage(message);
        publishOrders();
    };
    if (!orderTerminalModule.startIpc(this,
            [this](int order) { handleDeliveredStatus(order); }, ipcError))
        emit statusMessage("Could not start Orders FIFO endpoints.");
    orderTerminalModule.configureTerminalWorkers(this, workerPath,
        [this](int order, const QString &error) {
            publishOrders();
            emit statusMessage(QString("Terminal error for order #%1: %2").arg(order).arg(error));
        });
    if (!kitchenModule.startIpc(this,
            [this](int order, int table, const QVector<OrderedDish> &dishes) {
                handleKitchenOrder(order, table, dishes);
            }, ipcError))
        emit statusMessage("Could not start Kitchen FIFO endpoints.");
    if (!billingModule.startIpc(this,
            [this](int order, const QString &dish, int cookingSeconds) {
                handleBillingReady(order, dish, cookingSeconds);
            }, ipcError))
        emit statusMessage("Could not start Billing FIFO endpoints.");
}

RestaurantController::~RestaurantController()
{
    shuttingDown = true;
    billingModule.stopThreads();
    billingModule.stopIpc();
    kitchenModule.stopWorkers();
    kitchenModule.stopIpc();
    orderTerminalModule.stopTerminalWorkers();
    orderTerminalModule.stopIpc();
    orderTerminalModule.removeIpcFifos();
}

int RestaurantController::activeOrderCount() const
{
    return orderTerminalModule.activeOrderCount();
}

void RestaurantController::placeOrder(int table, const QString &dishText, int deliverySeconds)
{
    const auto submission = orderTerminalModule.createOrder(
        table, dishText, deliverySeconds, ipcReady, clock.elapsed());
    if (!submission.accepted) {
        emit orderRejected(submission.error);
        return;
    }
    publishOrders();
    emit statusMessage(QString("Order #%1 accepted — terminal worker starting.")
                           .arg(submission.number));
    emit orderAccepted(submission.number);
    orderTerminalModule.submitTerminalOrder(submission.number, table, submission.dishes);

}

void RestaurantController::setDishScheduling(const QString &algorithm)
{
    kitchenModule.setScheduling(algorithm == "Priority"
        ? restaurant::modules::KitchenModule::DishScheduling::Priority
        : restaurant::modules::KitchenModule::DishScheduling::SJF);
    kitchenModule.schedule();
}

void RestaurantController::setTerminalScheduling(const QString &algorithm)
{
    orderTerminalModule.setScheduling(algorithm == "Round Robin"
        ? restaurant::modules::OrderTerminalModule::SchedulingAlgorithm::RoundRobin
        : restaurant::modules::OrderTerminalModule::SchedulingAlgorithm::FCFS);
    publishExperiments();
}

void RestaurantController::setMemoryScheduling(const QString &algorithm)
{
    billingModule.setMemoryAlgorithm(algorithm == "Best Fit"
        ? restaurant::modules::BillingDeliveryModule::MemoryAlgorithm::BestFit
        : restaurant::modules::BillingDeliveryModule::MemoryAlgorithm::FirstFit);
}

void RestaurantController::setKitchenPaused(bool paused)
{
    if (paused == kitchenPaused)
        return;
    kitchenPaused = paused;
    kitchenModule.setPaused(paused);
    if (paused) {
        pauseStartedAtMs = clock.elapsed();
    } else if (pauseStartedAtMs >= 0) {
        latestPauseDurationMs = clock.elapsed() - pauseStartedAtMs;
        accumulatedPauseDurationMs += latestPauseDurationMs;
        pauseIntervals.append(qMakePair(pauseStartedAtMs, clock.elapsed()));
        pauseStartedAtMs = -1;
    }
    emit statusMessage(paused ? "Kitchen paused — active chefs are held." : "Kitchen resumed.");
    publishExperiments();
}

void RestaurantController::finishDelivery(int order)
{
    if (!billingModule.isDelivered(order))
        return;
    const auto acceptedAt = orderTerminalModule.acceptedAtMilliseconds(order);
    const auto completedMs = orderTerminalModule.completeOrder(order, clock.elapsed());
    if (acceptedAt && completedMs) {
        qint64 pauseMs = 0;
        const qint64 started = *acceptedAt;
        const qint64 completed = clock.elapsed();
        for (const auto &interval : pauseIntervals)
            pauseMs += qMax<qint64>(0, qMin(completed, interval.second) -
                                         qMax(started, interval.first));
        if (pauseStartedAtMs >= 0)
            pauseMs += qMax<qint64>(0, completed - qMax(started, pauseStartedAtMs));
        pauseCompletionSamples.append(QPointF(pauseMs / 1000.0,
                                               *completedMs / 1000.0));
    }
    if (completedMs)
        publishOrders();
    emit statusMessage(QString("Order #%1 delivery status returned over FIFO 3.").arg(order));
    publishExperiments();
}

void RestaurantController::updateOrder(int number, const QString &status)
{
    if (orderTerminalModule.setOrderStatus(number, status))
        publishOrders();
}

void RestaurantController::publishOrders()
{
    emit ordersChanged(orderTerminalModule.orderRecords());
}

void RestaurantController::publishExperiments()
{
    emit experimentsChanged(experimentSnapshot());
}

ExperimentSnapshot RestaurantController::experimentSnapshot() const
{
    ExperimentSnapshot snapshot;
    snapshot.fcfsWaiting.name = "FCFS";
    snapshot.roundRobinWaiting.name = "Round Robin";
    snapshot.sjfTurnaround.name = "SJF";
    snapshot.priorityTurnaround.name = "Priority";
    snapshot.firstFitWaste.name = "First Fit";
    snapshot.bestFitWaste.name = "Best Fit";
    snapshot.pauseCompletion.name = "Measured orders";

    const auto appendRunningAverage = [](const QVector<qint64> &samples, ExperimentLine *line) {
        qint64 total = 0;
        for (int i = 0; i < samples.size(); ++i) {
            total += samples[i];
            line->points.append(QPointF(i + 1,
                static_cast<double>(total) / (i + 1)));
        }
    };
    appendRunningAverage(fcfsActualWaitingMs, &snapshot.fcfsWaiting);
    appendRunningAverage(roundRobinActualWaitingMs, &snapshot.roundRobinWaiting);
    appendRunningAverage(sjfActualTurnaroundMs, &snapshot.sjfTurnaround);
    appendRunningAverage(priorityActualTurnaroundMs, &snapshot.priorityTurnaround);

    const auto appendCumulativeWaste = [](const QVector<int> &samples, ExperimentLine *line) {
        qint64 total = 0;
        for (int i = 0; i < samples.size(); ++i) {
            total += samples[i];
            line->points.append(QPointF(i + 1, total));
        }
    };
    appendCumulativeWaste(firstFitActualWaste, &snapshot.firstFitWaste);
    appendCumulativeWaste(bestFitActualWaste, &snapshot.bestFitWaste);

    QMap<double, QPair<double, int>> pauseAverages;
    for (const QPointF &sample : pauseCompletionSamples) {
        auto aggregate = pauseAverages.value(sample.x(), qMakePair(0.0, 0));
        aggregate.first += sample.y();
        ++aggregate.second;
        pauseAverages.insert(sample.x(), aggregate);
    }
    for (auto it = pauseAverages.cbegin(); it != pauseAverages.cend(); ++it)
        snapshot.pauseCompletion.points.append(QPointF(it.key(), it.value().first / it.value().second));
    return snapshot;
}

void RestaurantController::handleKitchenOrder(
    int order, int table, const QVector<OrderedDish> &dishes)
{
    const auto waitingMs = orderTerminalModule.acceptKitchenOrder(order, table, dishes);
    if (!waitingMs)
        return;
    if (orderTerminalModule.schedulingAlgorithm() ==
        restaurant::modules::OrderTerminalModule::SchedulingAlgorithm::RoundRobin)
        roundRobinActualWaitingMs.append(*waitingMs);
    else
        fcfsActualWaitingMs.append(*waitingMs);
    publishOrders();

    kitchenModule.enqueueOrder(order, dishes);
    emit statusMessage(QString("Order #%1 reached the kitchen over FIFO 1 (%2 dishes).")
                           .arg(order).arg(dishes.size()));
    publishExperiments();
}

void RestaurantController::handleBillingReady(int order, const QString &dish, int cookingSeconds)
{
    Q_UNUSED(cookingSeconds);
    const auto orderRecord = orderTerminalModule.orderRecord(order);
    if (!orderRecord || dish.isEmpty())
        return;
    if (!kitchenModule.markDishReady(order, dish))
        return;
    orderTerminalModule.markDishReady(order);
    publishOrders();
    billingModule.notifyDishReady(order, dish, orderRecord->dishes);
}

void RestaurantController::handleDeliveredStatus(int order) { finishDelivery(order); }