#include "RestaurantController.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <csignal>
#include <pthread.h>
#include <unistd.h>

namespace {
constexpr int kMaxRiders = 2;
constexpr int kMillisecondsPerRealSecond = 1000;
const bool reliableDeliverySignalBlocked = [] {
    sigset_t signalSet;
    sigemptyset(&signalSet);
    sigaddset(&signalSet, SIGRTMIN);
    return pthread_sigmask(SIG_BLOCK, &signalSet, nullptr) == 0;
}();
volatile sig_atomic_t shutdownRequested = 0;
volatile sig_atomic_t deliverySignalReceived = 0;
volatile sig_atomic_t deliverySignalOrder = 0;
volatile sig_atomic_t deliverySignalPid = 0;

void handleApplicationSignal(int signalNumber)
{
    if (signalNumber == SIGINT)
        shutdownRequested = 1;
    else if (signalNumber == SIGUSR1)
        deliverySignalReceived = 1;
}

void handleApplicationSignalInfo(int signalNumber, siginfo_t *signalInfo, void *)
{
    if (signalNumber == SIGINT)
        shutdownRequested = 1;
    else if (signalNumber == SIGUSR1) {
        deliverySignalReceived = 1;
        deliverySignalOrder = signalInfo ? signalInfo->si_value.sival_int : 0;
        deliverySignalPid = signalInfo ? signalInfo->si_pid : 0;
    }
}

}

RestaurantController::RestaurantController(QObject *parent)
    : QObject(parent), workerPath(QCoreApplication::applicationDirPath() + "/restaurant_worker")
{
    clock.start();
    struct sigaction action {};
    action.sa_sigaction = handleApplicationSignalInfo;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART | SA_SIGINFO;
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGUSR1, &action, nullptr);
    if (!reliableDeliverySignalBlocked)
        emit statusMessage("Could not block realtime delivery signals for queued handling.");
    struct sigaction ignorePipeAction {};
    ignorePipeAction.sa_handler = SIG_IGN;
    sigemptyset(&ignorePipeAction.sa_mask);
    sigaction(SIGPIPE, &ignorePipeAction, nullptr);
    signalPollTimer.setInterval(50);
    connect(&signalPollTimer, &QTimer::timeout, this, [this] {
        if (deliverySignalReceived) {
            deliverySignalReceived = 0;
            const int order = deliverySignalOrder;
            const qint64 senderPid = deliverySignalPid;
            deliverySignalOrder = 0;
            deliverySignalPid = 0;
            if (order > 0 && riderOrderByPid.value(senderPid, -1) == order) {
                riderOrderByPid.remove(senderPid);
                const int index = billIndex(order);
                const bool wasDelivered = index >= 0 && bills[index].status == "Delivered";
                completeRiderDelivery(order);
                if (!wasDelivered)
                    emit statusMessage(QString("Rider for order #%1 sent SIGUSR1: delivered.").arg(order));
            }
        } //next commit from here 
        sigset_t reliableSignals;
        sigemptyset(&reliableSignals);
        sigaddset(&reliableSignals, SIGRTMIN);
        const timespec noWait {};
        siginfo_t queuedSignal {};
        int receivedSignal = 0;
        while ((receivedSignal = sigtimedwait(&reliableSignals, &queuedSignal, &noWait)) == SIGRTMIN) {
            const int order = queuedSignal.si_value.sival_int;
            const qint64 senderPid = queuedSignal.si_pid;
            if (order > 0 && riderOrderByPid.value(senderPid, -1) == order) {
                const int index = billIndex(order);
                const bool wasDelivered = index >= 0 && bills[index].status == "Delivered";
                completeRiderDelivery(order);
                if (!wasDelivered)
                    emit statusMessage(QString("Rider completion signal queued for order #%1.").arg(order));
            }
        }
        if (shutdownRequested) {
            shutdownRequested = 0;
            QCoreApplication::quit();
        }
    });
    signalPollTimer.start();
    billingModule.startBillingThread(this);
    billingModule.startDetachedDeliveryTracker(this, [this] { dispatchRiders(); });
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
            updateOrder(order, "Billing failed");
            if (billIndex(order) < 0) {
                BillRecord bill;
                bill.order = order;
                bill.status = "Billing failed: Kitchen FIFO 2 write error";
                bills.append(bill);
                publishBills();
            }
        } else if (order > 0 && message.startsWith("Billing FIFO 3")) {
            updateOrder(order, "Delivery status failed");
            const int index = billIndex(order);
            if (index >= 0) {
                bills[index].status = "Delivery status failed";
                publishBills();
            }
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
    const auto processes = workers.keys();
    for (PosixWorkerProcess *process : processes) {
        if (!process)
            continue;
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->terminate();
            if (!process->waitForFinished(300)) {
                process->kill();
                process->waitForFinished(300);
            }
        }
    }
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
    memorySchedulingAlgorithm = algorithm == "Best Fit" ? "Best Fit" : "First Fit";
    billingModule.setMemoryAlgorithm(memorySchedulingAlgorithm == "Best Fit"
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

void RestaurantController::launchRiderWorker(int order, int seconds)
{
    if (!QFileInfo::exists(workerPath)) {
        activeRiders = qMax(0, activeRiders - 1);
        billingModule.releaseRider();
        const int index = billIndex(order);
        if (index >= 0 && bills[index].status != "Delivered") {
            bills[index].status = "Delivery failed";
            updateOrder(order, "Delivery failed");
            publishBills();
            billingModule.releaseBillBlock(order);
        }
        billingModule.notifyDeliveryAvailable();
        emit statusMessage("Cannot start worker: " + workerPath);
        return;
    }

    auto *process = new PosixWorkerProcess(this);
    WorkerInfo info{order};
    workers.insert(process, info);
    outputBuffers.insert(process, {});

    connect(process, &PosixWorkerProcess::readyReadStandardOutput, this, [this, process] {
        consumeOutput(process);
    });
    connect(process, &PosixWorkerProcess::started, this, [this, process, order] {
        riderOrderByPid.insert(process->processId(), order);
    });
    connect(process, &PosixWorkerProcess::finished, this,
            [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        consumeOutput(process);
        const WorkerInfo worker = workers.take(process);
        outputBuffers.remove(process);
        activeRiders = qMax(0, activeRiders - 1);
        billingModule.releaseRider();
        const int index = billIndex(worker.order);
        if (exitStatus == QProcess::NormalExit && exitCode == 0 &&
            riderOutputCompleted.contains(worker.order)) {
            completeRiderDelivery(worker.order);
            riderOutputCompleted.remove(worker.order);
        }
        if ((exitStatus != QProcess::NormalExit || exitCode != 0) && index >= 0 &&
            bills[index].status != "Delivered") {
            bills[index].status = "Delivery failed";
            updateOrder(worker.order, "Delivery failed");
            publishBills();
            riderOutputCompleted.remove(worker.order);
            billingModule.releaseBillBlock(worker.order);
        }
        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
                if (it.value() == worker.order)
                    it = riderOrderByPid.erase(it);
                else
                    ++it;
            }
        }
        billingModule.notifyDeliveryAvailable();
        process->deleteLater();
    });
    connect(process, &PosixWorkerProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !workers.contains(process))
            return;
        const WorkerInfo worker = workers.take(process);
        outputBuffers.remove(process);
        activeRiders = qMax(0, activeRiders - 1);
        billingModule.releaseRider();
        for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
            if (it.value() == worker.order)
                it = riderOrderByPid.erase(it);
            else
                ++it;
        }
        const int index = billIndex(worker.order);
        if (index >= 0 && bills[index].status != "Delivered") {
            bills[index].status = "Delivery failed";
            updateOrder(worker.order, "Delivery failed");
            publishBills();
            billingModule.releaseBillBlock(worker.order);
        }
        billingModule.notifyDeliveryAvailable();
        process->deleteLater();
    });
    const QStringList arguments {
        "rider",
        QString::number(seconds * kMillisecondsPerRealSecond),
        QString::number(order)
    };
    process->start(workerPath, arguments);
}

void RestaurantController::consumeOutput(PosixWorkerProcess *process)
{
    if (!workers.contains(process))
        return;
    QByteArray &buffer = outputBuffers[process];
    buffer += process->readAllStandardOutput();
    int newline = -1;
    while ((newline = buffer.indexOf('\n')) >= 0) {
        const QByteArray line = buffer.left(newline).trimmed();
        buffer.remove(0, newline + 1);
        if (!line.isEmpty())
            handleWorkerLine(process, line);
    }
}

void RestaurantController::handleWorkerLine(PosixWorkerProcess *process, const QByteArray &line)
{
    const WorkerInfo info = workers.value(process);
    const QString message = QString::fromUtf8(line);
    const int index = billIndex(info.order);
    if (index < 0)
        return;
    if (message.startsWith("SIGNAL_ERROR|")) {
        emit statusMessage(QString("Reliable delivery signal failed for order #%1; worker completion output will be used.")
                               .arg(info.order));
    } else if (message.startsWith("RIDING|")) {
        if (completedRiderOrders.contains(info.order) || bills[index].status == "Delivered")
            return;
        const QRegularExpression progressExpression("progress=(\\d+)");
        const auto match = progressExpression.match(message);
        if (match.hasMatch()) {
            bills[index].progress = match.captured(1).toInt();
            bills[index].status = "Out for delivery";
            publishBills();
        }
    } else if (message.startsWith("DELIVERED|")) {
        riderOutputCompleted.insert(info.order);
        completeRiderDelivery(info.order);
    }
}

void RestaurantController::createBillIfReady(int order)
{
    const auto orderRecord = orderTerminalModule.orderRecord(order);
    if (!orderRecord || billedOrders.contains(order))
        return;

    QStringList remainingDishes = orderRecord->dishes;

    for (const DishRecord &dish : kitchenModule.dishes()) {
        if (dish.order == order && dish.status == "Ready")
            remainingDishes.removeOne(dish.name);
    }
    if (!remainingDishes.isEmpty())
        return;

    billedOrders.insert(order);
    updateOrder(order, "Ready — awaiting delivery");
    billingModule.enqueueBill(order, orderRecord->dishes,
        [this](int billedOrder,
               const restaurant::modules::BillingDeliveryModule::BillCalculation &calculation) {
            completeBilling(billedOrder, calculation);
        });
}

void RestaurantController::completeBilling(int order,
    const restaurant::modules::BillingDeliveryModule::BillCalculation &calculation)
{
    if (billIndex(order) >= 0)
        return;
    BillRecord bill;
    bill.order = order;
    bill.total = calculation.allocated ? calculation.total : 0.0;
    bill.fragmentationBytes = calculation.fragmentationBytes;
    bill.requestedBytes = calculation.requestedBytes;
    if (!calculation.allocated) {
        bill.status = "Billing failed: " + calculation.error;
        bills.append(bill);
        updateOrder(order, "Billing failed");
        publishBills();
        emit statusMessage(QString("Could not bill order #%1: %2").arg(order).arg(calculation.error));
        return;
    }
    billingModule.lockBills();
    bills.append(bill);
    totalSales += bill.total;
    billingModule.unlockBills();
    if (memorySchedulingAlgorithm == "Best Fit")
        bestFitActualWaste.append(calculation.fragmentationBytes);
    else
        firstFitActualWaste.append(calculation.fragmentationBytes);
    waitingDeliveries.enqueue(order);
    publishBills();
    billingModule.notifyDeliveryAvailable();
    publishExperiments();
}

void RestaurantController::dispatchRiders()
{
    while (activeRiders < kMaxRiders && !waitingDeliveries.isEmpty()) {
        if (!billingModule.tryAcquireRider())
            return;
        const int order = waitingDeliveries.dequeue();
        const int index = billIndex(order);
        if (index < 0 || bills[index].status == "Delivered") {
            billingModule.releaseRider();
            continue;
        }
        ++activeRiders;
        bills[index].status = "Rider assigned";
        bills[index].progress = 0;
        publishBills();
        launchRiderWorker(order, orderTerminalModule.deliveryDurationSeconds(order));
    }
}

void RestaurantController::completeRiderDelivery(int order)
{
    const int index = billIndex(order);
    if (index < 0 || completedRiderOrders.contains(order))
        return;
    completedRiderOrders.insert(order);
    if (bills[index].status == "Delivered")
        return;
    for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
        if (it.value() == order)
            it = riderOrderByPid.erase(it);
        else
            ++it;
    }

    billingModule.releaseBillBlock(order);
    billingModule.lockBills();
    bills[index].status = "Delivered";
    bills[index].progress = 100;
    bills[index].paid = true;
    billingModule.unlockBills();

    publishBills();
    emit statusMessage(QString("Order #%1 delivery completion confirmed.").arg(order));
    billingModule.writeDeliveryStatus(order);
}

void RestaurantController::finishDelivery(int order)
{
    const int index = billIndex(order);
    if (index < 0 || bills[index].status != "Delivered")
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
void RestaurantController::publishBills() { emit billsChanged(bills, totalSales); }

int RestaurantController::billIndex(int number) const
{
    for (int i = 0; i < bills.size(); ++i)
        if (bills[i].order == number)
            return i;
    return -1;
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
    QStringList remaining = orderRecord->dishes;
    for (const QString &readyDish : billingReadyDishes[order])
        remaining.removeOne(readyDish);
    if (!remaining.removeOne(dish))
        return;
    billingReadyDishes[order].append(dish);
    if (remaining.isEmpty())
        createBillIfReady(order);
}

void RestaurantController::handleDeliveredStatus(int order) { finishDelivery(order); }