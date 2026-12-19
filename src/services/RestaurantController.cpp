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
    for (QString dish : text.split(',', QString::SkipEmptyParts)) {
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
 //next commit from here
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
    connect(process, &PosixWorkerProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !workers.contains(process))
            return;
        const WorkerInfo info = workers.take(process);
        outputBuffers.remove(process);
        if (info.role == WorkerRole::Chef) {
            handleChefFailure(process, info);
            scheduleChefs();
        } else if (info.role == WorkerRole::Rider) {
            activeRiders = qMax(0, activeRiders - 1);
            billingModule.releaseRider();
            for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
                if (it.value() == info.order)
                    it = riderOrderByPid.erase(it);
                else
                    ++it;
            }
            const int index = billIndex(info.order);
            if (index >= 0 && bills[index].status != "Delivered") {
                bills[index].status = "Delivery failed";
                updateOrder(info.order, "Delivery failed");
                publishBills();
                billingModule.releaseBillBlock(info.order);
            }
            billingModule.notifyDeliveryAvailable();
        }
        process->deleteLater();
    });
    if (!process->start(workerPath, arguments, processGroup))
        return;
    if (role == WorkerRole::Chef) {
        if (chefProcessGroup <= 0)
            chefProcessGroup = static_cast<pid_t>(process->processId());
        chefByOrder.insert(order, process);
        if (kitchenPaused)
            ::killpg(chefProcessGroup, SIGSTOP);
        chefStartedAt.insert(order, clock.elapsed());
        emit statusMessage(QString("Chef started for order #%1 — cooking %2.").arg(order).arg(dish));
        if (!process->writeToStandardInput(
                QString("COOK|dish=%1|milliseconds=%2\n").arg(dish).arg(seconds * kMillisecondsPerRealSecond).toUtf8()))
            process->terminate();
        else
            queueCookingTask(order, dish, seconds);
    }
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
    if (info.role == WorkerRole::Chef) {
        const QRegularExpression dishExpression("dish=([^|]+)");
        const auto dishMatch = dishExpression.match(message);
        const QString completedDish = dishMatch.hasMatch() ? dishMatch.captured(1) : info.dish;
        if (message.startsWith("COOKING|")) {
            const QRegularExpression progressExpression("progress=(\\d+)");
            const auto match = progressExpression.match(message);
            if (match.hasMatch()) {
                for (DishRecord &dish : kitchenDishes) {
                    if (dish.order == info.order && dish.name == completedDish && dish.status != "Ready") {
                        dish.progress = match.captured(1).toInt();
                        dish.status = "Cooking";
                    }
                }
                publishKitchen();
            }
        } else if (message.startsWith("DONE|")) {
            finishDish(info.order, completedDish);
        }
    } else if (info.role == WorkerRole::Rider) {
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
}

void RestaurantController::handleChefFailure(PosixWorkerProcess *process, const WorkerInfo &info)
{
    const bool wasCooking = info.stoveNumber > 0 && !info.dish.isEmpty();
    if (wasCooking) {
        activeChefs = qMax(0, activeChefs - 1);
        cookingOrders.remove(info.order);
        kitchenModule.releaseStove(info.stoveNumber);
        const auto task = cookingTaskByOrder.take(info.order);
        if (task)
            kitchenModule.cancelCookingTask(task);
        for (DishRecord &dish : kitchenDishes) {
            if (dish.order == info.order && dish.name == info.dish &&
                dish.status != "Ready" && dish.status != "Awaiting FIFO 2") {
                dish.status = "Cooking failed";
                dish.stoveNumber = 0;
                dish.actualCookMs = dish.cookDurationMs * dish.progress / 100;
            }
        }
        updateOrder(info.order,
            QString("Kitchen recovery — %1 failed; remaining dishes continue").arg(info.dish));
    }

    if (chefByOrder.value(info.order) == process)
        chefByOrder.remove(info.order);
    if (chefByOrder.isEmpty())
        chefProcessGroup = -1;
    chefStartedAt.remove(info.order);
    publishKitchen();
    if (!wasCooking)
        emit statusMessage(QString("Idle chef for order #%1 exited; queued dishes will be reassigned.")
                               .arg(info.order));
}

void RestaurantController::queueCookingTask(int order, const QString &dish, int seconds)
{
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    cookingTaskByOrder.insert(order, cancelled);
    kitchenModule.enqueueCookingTask(seconds * kMillisecondsPerRealSecond, cancelled,
        [this, order, dish, cancelled] {
            QMetaObject::invokeMethod(this, [this, order, dish, cancelled] {
                if (shuttingDown || cancelled->load())
                    return;
                for (DishRecord &record : kitchenDishes) {
                    if (record.order == order && record.name == dish &&
                        record.status != "Ready" && record.status != "Cooking failed") {
                        record.cookingStartedAtMs = clock.elapsed();
                        record.status = "Cooking";
                    }
                }
                publishKitchen();
            }, Qt::QueuedConnection);
        },
        [this, order, dish, cancelled](int progress) {
            QMetaObject::invokeMethod(this, [this, order, dish, progress, cancelled] {
                if (shuttingDown || cancelled->load())
                    return;
                for (DishRecord &record : kitchenDishes) {
                    if (record.order == order && record.name == dish &&
                        record.status != "Ready" && record.status != "Cooking failed") {
                        record.progress = progress;
                    }
                }
                publishKitchen();
            }, Qt::QueuedConnection);
        },
        [this, order, dish, cancelled](int actualCookMs) {
            QMetaObject::invokeMethod(this, [this, order, dish, cancelled, actualCookMs] {
                if (shuttingDown || cancelled->load())
                    return;
                for (DishRecord &record : kitchenDishes) {
                    if (record.order == order && record.name == dish)
                        record.actualCookMs = actualCookMs;
                }
                publishKitchen();
                PosixWorkerProcess *chef = chefByOrder.value(order, nullptr);
                if (!chef || chef->state() != QProcess::Running ||
                    ::kill(static_cast<pid_t>(chef->processId()), SIGALRM) != 0) {
                    if (chef)
                        chef->terminate();
                    else
                        emit statusMessage(QString("Chef process is unavailable for order #%1.").arg(order));
                }
            }, Qt::QueuedConnection);
        });
}

void RestaurantController::scheduleChefs()
{
    if (kitchenPaused)
        return;

    while (activeChefs < kMaxChefs && !waitingDishes.isEmpty()) {
        kitchenModule.lockCookingQueue();
        QList<PendingDish> pending;
        while (!waitingDishes.isEmpty())
            pending.append(waitingDishes.dequeue());
        std::stable_sort(pending.begin(), pending.end(), [this](const PendingDish &a, const PendingDish &b) {
            if (schedulingAlgorithm == "Priority") {
                if (a.priority != b.priority)
                    return a.priority > b.priority;
            }
            if (a.seconds != b.seconds)
                return a.seconds < b.seconds;
            if (a.order != b.order)
                return a.order < b.order;
            return a.name < b.name;
        });
        int selected = -1;
        for (int i = 0; i < pending.size(); ++i) {
            if (!cookingOrders.contains(pending[i].order)) {
                selected = i;
                break;
            }
        }
        if (selected < 0) {
            while (!pending.isEmpty())
                waitingDishes.enqueue(pending.takeFirst());
            kitchenModule.unlockCookingQueue();
            return;
        }
        const PendingDish nextDish = pending.takeAt(selected);
        while (!pending.isEmpty())
            waitingDishes.enqueue(pending.takeFirst());
        kitchenModule.unlockCookingQueue();
        const int stoveNumber = kitchenModule.tryAcquireStove();
        if (stoveNumber == 0) {
            kitchenModule.lockCookingQueue();
            waitingDishes.enqueue(nextDish);
            kitchenModule.unlockCookingQueue();
            return;
        }

        const int orderNumber = nextDish.order;
        const QString dishName = nextDish.name;
        const int dishCookSeconds = nextDish.seconds;
        cookingOrders.insert(orderNumber);
        ++activeChefs;
        if (!startedOrders.contains(orderNumber)) {
            startedOrders.insert(orderNumber);
            const int index = orderIndex(orderNumber);
            if (index >= 0)
                orders[index].waitingMs = qMax<qint64>(0, clock.elapsed() - acceptedAt.value(orderNumber));
            updateOrder(orderNumber, "Cooking");
        }
        for (DishRecord &dish : kitchenDishes) {
            if (dish.order == orderNumber && dish.status == "Queued" &&
                dish.name == dishName) {
                dish.status = "Starting chef";
                dish.stoveNumber = stoveNumber;
                dish.schedulingPolicy = schedulingAlgorithm;
            }
        }
        publishKitchen();
        PosixWorkerProcess *chef = chefByOrder.value(orderNumber, nullptr);
        if (chef && chef->state() == QProcess::Running) {
            WorkerInfo &info = workers[chef];
            info.dish = dishName;
            info.seconds = dishCookSeconds;
            info.stoveNumber = stoveNumber;
            if (!chef->writeToStandardInput(QString("COOK|dish=%1|milliseconds=%2\n")
                    .arg(dishName).arg(dishCookSeconds * kMillisecondsPerRealSecond).toUtf8())) {
                chef->terminate();
            } else {
                for (DishRecord &dish : kitchenDishes) {
                    if (dish.order == orderNumber && dish.name == dishName) {
                        dish.processId = chef->processId();
                        dish.stoveNumber = stoveNumber;
                    }
                }
                publishKitchen();
                queueCookingTask(orderNumber, dishName, dishCookSeconds);
            }
        } else {
            launchWorker(WorkerRole::Chef, orderNumber, dishName, dishCookSeconds, stoveNumber);
        }
    }
}

void RestaurantController::finishDish(int order, const QString &dishName)
{
    qint64 turnaroundMs = -1;
    QString completedPolicy;
    int cookingSeconds = 0;
    const auto cookingTask = cookingTaskByOrder.take(order);
    if (cookingTask)
        kitchenModule.cancelCookingTask(cookingTask);
    for (DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.name == dishName && dish.status != "Ready" &&
            dish.status != "Awaiting FIFO 2") {
            dish.status = "Awaiting FIFO 2";
            dish.progress = 100;
            dish.stoveNumber = 0;
            dish.turnaroundMs = qMax<qint64>(0, clock.elapsed() - dish.queuedAtMs);
            turnaroundMs = dish.turnaroundMs;
            completedPolicy = dish.schedulingPolicy;
            cookingSeconds = static_cast<int>(dish.cookDurationMs / kMillisecondsPerRealSecond);
            break;
        }
    }
    if (turnaroundMs < 0)
        return;
    if (turnaroundMs >= 0) {
        if (completedPolicy == "Priority")
            priorityActualTurnaroundMs.append(turnaroundMs);
        else
            sjfActualTurnaroundMs.append(turnaroundMs);
    }
    PosixWorkerProcess *chef = chefByOrder.value(order, nullptr);
    if (chef && workers.contains(chef) && workers[chef].dish == dishName) {
        workers[chef].dish.clear();
        activeChefs = qMax(0, activeChefs - 1);
        cookingOrders.remove(order);
        kitchenModule.releaseStove(workers[chef].stoveNumber);
        workers[chef].stoveNumber = 0;
    }
    publishKitchen();
    kitchenModule.writeDishReady(order, dishName, cookingSeconds);
    bool allReported = true;
    for (const DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.status != "Awaiting FIFO 2" &&
            dish.status != "Ready" && dish.status != "Cooking failed") {
            allReported = false;
            break;
        }
    }
    if (allReported && chef) {
        workers[chef].dish.clear();
        chefByOrder.remove(order);
        chef->writeToStandardInput("QUIT\n");
    }
    scheduleChefs();
    publishExperiments();
}

void RestaurantController::createBillIfReady(int order)
{
    const int orderRow = orderIndex(order);
    if (orderRow < 0 || billedOrders.contains(order))
        return;

    QStringList remainingDishes = orders[orderRow].dishes;

    for (const DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.status == "Ready")
            remainingDishes.removeOne(dish.name);
    }
    if (!remainingDishes.isEmpty())
        return;

    billedOrders.insert(order);
    updateOrder(order, "Ready — awaiting delivery");
    billingModule.enqueueBill(order, orders[orderRow].dishes,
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
        launchWorker(WorkerRole::Rider, order, {}, deliveryDurations.value(order, 4));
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
    const int orderRow = orderIndex(order);
    if (orderRow >= 0) {
        orders[orderRow].completedMs = qMax<qint64>(0, clock.elapsed() - acceptedAt.value(order));
        qint64 pauseMs = 0;
        const qint64 started = acceptedAt.value(order);
        const qint64 completed = clock.elapsed();
        for (const auto &interval : pauseIntervals)
            pauseMs += qMax<qint64>(0, qMin(completed, interval.second) -
                                         qMax(started, interval.first));
        if (pauseStartedAtMs >= 0)
            pauseMs += qMax<qint64>(0, completed - qMax(started, pauseStartedAtMs));
        pauseCompletionSamples.append(QPointF(pauseMs / 1000.0,
                                               orders[orderRow].completedMs / 1000.0));
    }
    updateOrder(order, "Delivered");
    emit statusMessage(QString("Order #%1 delivery status returned over FIFO 3.").arg(order));
    releaseOrderSlot(order);
    publishExperiments();
}

void RestaurantController::releaseOrderSlot(int order)
{
    if (heldOrderSlots.remove(order) > 0)
        orderTerminalModule.releaseOrder();
}

void RestaurantController::updateOrder(int number, const QString &status)
{
    const int index = orderIndex(number);
    if (index >= 0) {
        orders[index].status = status;
        publishOrders();
    }
}

void RestaurantController::publishOrders() { emit ordersChanged(orders); }
void RestaurantController::publishKitchen() { emit kitchenChanged(kitchenDishes); }
void RestaurantController::publishBills() { emit billsChanged(bills, totalSales); }

int RestaurantController::orderIndex(int number) const
{
    for (int i = 0; i < orders.size(); ++i)
        if (orders[i].number == number)
            return i;
    return -1;
}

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

bool RestaurantController::createFifos()
{
    fifoLockFd = ::open("/tmp/restaurant_system.instance.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fifoLockFd < 0 || ::flock(fifoLockFd, LOCK_EX | LOCK_NB) != 0) {
        if (fifoLockFd >= 0) {
            ::close(fifoLockFd);
            fifoLockFd = -1;
        }
        emit statusMessage("Cannot acquire the restaurant FIFO instance lock.");
        return false;
    }

    const QStringList fifoPaths {ordersFifo, readyFifo, statusFifo};
    for (const QString &path : fifoPaths) {
        const QByteArray nativePath = path.toLocal8Bit();
        const bool created = ::mkfifo(nativePath.constData(), 0600) == 0;
        if (!created && errno != EEXIST) {
            emit statusMessage(QString("Cannot create FIFO %1: %2")
                .arg(path, QString::fromLocal8Bit(strerror(errno))));
            return false;
        }
        struct stat details {};
        if (::lstat(nativePath.constData(), &details) != 0 || !S_ISFIFO(details.st_mode)) {
            emit statusMessage(QString("IPC path exists but is not a FIFO: %1").arg(path));
            return false;
        }
        if (created)
            ownedFifoIdentity.insert(path, qMakePair(
                static_cast<quint64>(details.st_dev), static_cast<quint64>(details.st_ino)));
    }
    return true;
}

void RestaurantController::removeFifos()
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

void RestaurantController::handleKitchenOrder(
    int order, int table, const QVector<OrderedDish> &dishes)
{
    const int index = orderIndex(order);
    if (index < 0 || dishes.isEmpty())
        return;
    orders[index].table = table;
    QStringList dishNames;
    for (const OrderedDish &dish : dishes)
        dishNames.append(dish.name);
    orders[index].dishes = dishNames;
    orders[index].waitingMs = orderTerminalModule.takeWaitingMilliseconds(order);
    if (terminalSchedulingAlgorithm == "Round Robin")
        roundRobinActualWaitingMs.append(orders[index].waitingMs);
    else
        fcfsActualWaitingMs.append(orders[index].waitingMs);
    releaseOrderSlot(order);
    updateOrder(order, "Sent to kitchen");

    kitchenModule.lockCookingQueue();
    for (const OrderedDish &orderedDish : dishes) {
        DishRecord record {order, orderedDish.name, "Queued", 0, 0};
        record.queuedAtMs = clock.elapsed();
        const int actualSeconds = orderedDish.cookSeconds;
        record.cookDurationMs = static_cast<qint64>(actualSeconds) * kMillisecondsPerRealSecond;
        const restaurant::domain::MenuItem *menuItem =
            restaurant::domain::findMenuItem(orderedDish.name);
        record.priority = menuItem ? menuItem->priority : 1;
        kitchenDishes.append(record);
        waitingDishes.enqueue({order, orderedDish.name, actualSeconds, record.priority});
    }
    kitchenModule.unlockCookingQueue();
    publishKitchen();
    scheduleChefs();
    emit statusMessage(QString("Order #%1 reached the kitchen over FIFO 1 (%2 dishes).")
                           .arg(order).arg(dishes.size()));
    publishExperiments();
}

void RestaurantController::handleBillingReady(int order, const QString &dish, int cookingSeconds)
{
    Q_UNUSED(cookingSeconds);
    const int orderRow = orderIndex(order);
    if (orderRow < 0 || dish.isEmpty())
        return;
    for (DishRecord &record : kitchenDishes) {
        if (record.order == order && record.name == dish &&
            record.status == "Awaiting FIFO 2") {
            record.status = "Ready";
            record.progress = 100;
            ++orders[orderRow].readyDishes;
            break;
        }
    }
    publishKitchen();
    publishOrders();
    QStringList remaining = orders[orderRow].dishes;
    for (const QString &readyDish : billingReadyDishes[order])
        remaining.removeOne(readyDish);
    if (!remaining.removeOne(dish))
        return;
    billingReadyDishes[order].append(dish);
    if (remaining.isEmpty())
        createBillIfReady(order);
}

void RestaurantController::handleDeliveredStatus(int order) { finishDelivery(order); }