#include "RestaurantController.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QMap>
#include <QRegularExpression>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr int kMaxActiveOrders = 10;
constexpr int kMaxChefs = 2;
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

QStringList parseDishes(const QString &text)
{
    QStringList dishes;
    for (QString dish : text.split(',', Qt::SkipEmptyParts)) {
        dish = dish.trimmed();
        dish.replace('|', ' ');
        dish.replace('\n', ' ');
        if (!dish.isEmpty())
            dishes.append(dish.left(40));
        if (dishes.size() == 12)
            break;
    }
    return dishes;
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
        }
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
    if (!QFileInfo::exists(workerPath))
        emit statusMessage("Worker executable is missing beside the app: " + workerPath);

    ipcReady = createFifos();
    if (!ipcReady) {
        emit statusMessage("Restaurant IPC is unavailable; another instance may own the FIFO endpoints.");
        return;
    }
    const auto ipcError = [this](const QString &message) {
        const auto match = QRegularExpression("order=(\\d+)").match(message);
        const int order = match.hasMatch() ? match.captured(1).toInt() : 0;
        if (order > 0 && message.startsWith("Orders FIFO 1")) {
            updateOrder(order, "Kitchen communication failed");
            releaseOrderSlot(order);
        } else if (order > 0 && message.startsWith("Kitchen FIFO 2")) {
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
            releaseOrderSlot(order);
        }
        emit statusMessage(message);
        publishOrders();
    };
    if (!orderTerminalModule.startIpc(this,
            [this](int order) { handleDeliveredStatus(order); }, ipcError))
        emit statusMessage("Could not start Orders FIFO endpoints.");
    orderTerminalModule.configureTerminalWorkers(this, workerPath,
        [this](int order, const QString &error) {
            updateOrder(order, "Terminal error");
            releaseOrderSlot(order);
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
    removeFifos();
}

int RestaurantController::activeOrderCount() const
{
    int count = 0;
    for (const OrderRecord &order : orders) {
        if (order.status != "Delivered" && order.status != "Terminal error" &&
            order.status != "Kitchen error" && order.status != "Delivery failed" &&
            order.status != "Billing failed")
            ++count;
    }
    return count;
}

void RestaurantController::placeOrder(int table, const QString &dishText, int deliverySeconds)
{
    if (!ipcReady) {
        emit orderRejected("Restaurant IPC is unavailable; this instance cannot accept orders.");
        return;
    }
    const QStringList dishes = parseDishes(dishText);
    if (dishes.isEmpty()) {
        emit orderRejected("Enter at least one dish, separated by commas.");
        return;
    }
    double orderTotal = 0.0;
    if (!restaurant::domain::menuTotal(dishes, &orderTotal)) {
        emit orderRejected("One or more dishes are not in the restaurant menu.");
        return;
    }
    QVector<OrderedDish> orderedDishes;
    orderedDishes.reserve(dishes.size());
    for (const QString &name : dishes) {
        const restaurant::domain::MenuItem *item = restaurant::domain::findMenuItem(name);
        if (!item) {
            emit orderRejected("One or more dishes are not in the restaurant menu.");
            return;
        }
        orderedDishes.append({item->name, item->cookSeconds});
    }

    if (!orderTerminalModule.tryReserveOrder()) {
        emit orderRejected("The active order queue is full (10 orders). Try again when a delivery completes.");
        return;
    }
    const int number = nextOrder++;
    heldOrderSlots.insert(number);
    OrderRecord order;
    order.number = number;
    order.table = table;
    order.dishes = dishes;
    order.status = "Sending from terminal";
    orders.append(order);
    acceptedAt.insert(number, clock.elapsed());
    deliveryDurations.insert(number, deliverySeconds);
    publishOrders();
    emit statusMessage(QString("Order #%1 accepted — terminal worker starting.").arg(number));
    emit orderAccepted(number);
    orderTerminalModule.submitTerminalOrder(number, table, orderedDishes);

}

void RestaurantController::setDishScheduling(const QString &algorithm)
{
    schedulingAlgorithm = algorithm == "Priority" ? "Priority" : "SJF";
    kitchenModule.setScheduling(algorithm == "Priority"
        ? restaurant::modules::KitchenModule::DishScheduling::Priority
        : restaurant::modules::KitchenModule::DishScheduling::SJF);
    scheduleChefs();
}

void RestaurantController::setTerminalScheduling(const QString &algorithm)
{
    terminalSchedulingAlgorithm = algorithm == "Round Robin" ? "Round Robin" : "FCFS";
    orderTerminalModule.setScheduling(terminalSchedulingAlgorithm == "Round Robin"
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
    if (chefProcessGroup > 0)
        ::killpg(chefProcessGroup, paused ? SIGSTOP : SIGCONT);
    if (!paused)
        scheduleChefs();
    emit statusMessage(paused ? "Kitchen paused — active chefs are held." : "Kitchen resumed.");
    publishExperiments();
}

void RestaurantController::launchWorker(WorkerRole role, int order, const QString &dish, int seconds,
                                        int stoveNumber)
{
    if (!QFileInfo::exists(workerPath)) {
                                            if (role == WorkerRole::Chef) {
            kitchenModule.releaseStove(stoveNumber);
            activeChefs = qMax(0, activeChefs - 1);
            cookingOrders.remove(order);
            for (DishRecord &record : kitchenDishes) {
                                                    if (record.order == order && record.name == dish &&
                                                        record.status != "Ready") {
                                                        record.status = "Cooking failed";
                    record.stoveNumber = 0;
                }
            }
                                                updateOrder(order, "Kitchen worker unavailable");
            publishKitchen();
        } else {
            billingModule.releaseRider();
        }
        emit statusMessage("Cannot start worker: " + workerPath);
        return;
    }

    auto *process = new PosixWorkerProcess(this);
    WorkerInfo info{role, order, dish, seconds, stoveNumber};
    workers.insert(process, info);
    outputBuffers.insert(process, {});

    QStringList arguments;
    pid_t processGroup = 0;
    switch (role) {
    case WorkerRole::Chef:
        arguments << "chef";
        processGroup = chefProcessGroup > 0 ? chefProcessGroup : 0;
        break;
    case WorkerRole::Rider:
        arguments << "rider" << QString::number(seconds * kMillisecondsPerRealSecond) << QString::number(order);
        break;
    }

    connect(process, &PosixWorkerProcess::readyReadStandardOutput, this, [this, process] {
        consumeOutput(process);
    });
    connect(process, &PosixWorkerProcess::started, this, [this, process, role, order, dish] {
        if (role == WorkerRole::Rider) {
            riderOrderByPid.insert(process->processId(), order);
            return;
        }
        if (role != WorkerRole::Chef)
            return;
        for (DishRecord &record : kitchenDishes) {
            if (record.order == order && record.name == dish &&
                record.status == "Starting chef") {
                record.processId = process->processId();
            }
        }
        publishKitchen();
    });
    connect(process, &PosixWorkerProcess::finished, this,
            [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        consumeOutput(process);
        const WorkerInfo info = workers.take(process);
        outputBuffers.remove(process);
        if (info.role == WorkerRole::Chef) {
            if (exitStatus != QProcess::NormalExit || exitCode != 0 || !info.dish.isEmpty())
                handleChefFailure(process, info);
            else {
                chefByOrder.remove(info.order);
                if (chefByOrder.isEmpty())
                    chefProcessGroup = -1;
                chefStartedAt.remove(info.order);
            }
            scheduleChefs();
        } else if (info.role == WorkerRole::Rider) {
            activeRiders = qMax(0, activeRiders - 1);
            billingModule.releaseRider();
            const int index = billIndex(info.order);
            if (exitStatus == QProcess::NormalExit && exitCode == 0 &&
                riderOutputCompleted.contains(info.order)) {
                completeRiderDelivery(info.order);
                riderOutputCompleted.remove(info.order);
            }
            if ((exitStatus != QProcess::NormalExit || exitCode != 0) && index >= 0 &&
                bills[index].status != "Delivered") {
                bills[index].status = "Delivery failed";
                updateOrder(info.order, "Delivery failed");
                publishBills();
                riderOutputCompleted.remove(info.order);
                billingModule.releaseBillBlock(info.order);
            }
            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
                    if (it.value() == info.order)
                        it = riderOrderByPid.erase(it);
                    else
                        ++it;
                }
            }
            billingModule.notifyDeliveryAvailable();
        }
        process->deleteLater();
    });