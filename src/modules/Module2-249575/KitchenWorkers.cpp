#include "KitchenModule.h"

#include "../../services/PosixWorkerProcess.h"

#include <QFileInfo>
#include <QMetaObject>
#include <QProcess>
#include <QRegularExpression>

#include <algorithm>
#include <csignal>
#include <unistd.h>

namespace restaurant::modules {

namespace {
constexpr int kMaxChefWorkers = 2;
constexpr int kMillisecondsPerRealSecond = 1000;
}

void KitchenModule::startDish(const PendingDish &pendingDish, int stoveNumber)
{
    const int order = pendingDish.order;
    const QString dishName = pendingDish.name;
    const int seconds = pendingDish.seconds;
    cookingOrders.insert(order);
    ++activeChefs;

    if (!startedOrders.contains(order)) {
        startedOrders.insert(order);
        if (callbacks.orderStarted)
            callbacks.orderStarted(order);
    }

    for (DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.status == "Queued" &&
            dish.name == dishName) {
            dish.status = "Starting chef";
            dish.stoveNumber = stoveNumber;
            dish.schedulingPolicy = algorithm == DishScheduling::Priority
                ? "Priority" : "SJF";
        }
    }
    publishDishes();

    PosixWorkerProcess *chef = chefByOrder.value(order, nullptr);
    if (chef && chef->state() == QProcess::Running) {
        ChefInfo &info = chefWorkers[chef];
        info.order = order;
        info.dish = dishName;
        info.seconds = seconds;
        info.stoveNumber = stoveNumber;
        if (!chef->writeToStandardInput(
                QString("COOK|dish=%1|milliseconds=%2\n")
                    .arg(dishName).arg(seconds * kMillisecondsPerRealSecond).toUtf8())) {
            chef->terminate();
            return;
        }
        for (DishRecord &dish : kitchenDishes) {
            if (dish.order == order && dish.name == dishName) {
                dish.processId = chef->processId();
                dish.stoveNumber = stoveNumber;
            }
        }
        publishDishes();
        queueCookingTask(order, dishName, seconds);
        return;
    }

    launchChef(order, dishName, seconds, stoveNumber);
}

void KitchenModule::launchChef(int order, const QString &dish, int seconds, int stoveNumber)
{
    const ChefInfo info {order, dish, seconds, stoveNumber};
    if (!QFileInfo::exists(workerExecutable)) {
        handleChefFailure(nullptr, info, true);
        return;
    }

    auto *process = new PosixWorkerProcess(this);
    chefWorkers.insert(process, info);
    outputBuffers.insert(process, {});

    const pid_t processGroup = chefProcessGroup > 0 ? chefProcessGroup : 0;
    connect(process, &PosixWorkerProcess::readyReadStandardOutput, this,
            [this, process] { consumeChefOutput(process); });
    connect(process, &PosixWorkerProcess::started, this, [this, process, order, dish] {
        for (DishRecord &record : kitchenDishes) {
            if (record.order == order && record.name == dish &&
                record.status == "Starting chef")
                record.processId = process->processId();
        }
        publishDishes();
    });
    connect(process, &PosixWorkerProcess::finished, this,
            [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        consumeChefOutput(process);
        const ChefInfo info = chefWorkers.take(process);
        outputBuffers.remove(process);
        if (exitStatus != QProcess::NormalExit || exitCode != 0 || !info.dish.isEmpty()) {
            handleChefFailure(process, info);
        } else {
            if (chefByOrder.value(info.order) == process)
                chefByOrder.remove(info.order);
            if (chefByOrder.isEmpty())
                chefProcessGroup = -1;
        }
        process->deleteLater();
        schedule();
    });
    connect(process, &PosixWorkerProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !chefWorkers.contains(process))
            return;
        const ChefInfo info = chefWorkers.take(process);
        outputBuffers.remove(process);
        handleChefFailure(process, info);
        process->deleteLater();
        QMetaObject::invokeMethod(this, [this] { schedule(); }, Qt::QueuedConnection);
    });

    if (!process->start(workerExecutable, QStringList {"chef"}, processGroup))
        return;
    if (chefProcessGroup <= 0)
        chefProcessGroup = static_cast<pid_t>(process->processId());
    chefByOrder.insert(order, process);
    if (paused)
        ::killpg(chefProcessGroup, SIGSTOP);
    if (callbacks.statusMessage)
        callbacks.statusMessage(
            QString("Chef started for order #%1 — cooking %2.").arg(order).arg(dish));
    if (!process->writeToStandardInput(
            QString("COOK|dish=%1|milliseconds=%2\n")
                .arg(dish).arg(seconds * kMillisecondsPerRealSecond).toUtf8())) {
        process->terminate();
    } else {
        queueCookingTask(order, dish, seconds);
    }
}

void KitchenModule::consumeChefOutput(PosixWorkerProcess *process)
{
    if (!chefWorkers.contains(process))
        return;
    outputBuffers[process] += process->readAllStandardOutput();
    for (;;) {
        auto buffer = outputBuffers.find(process);
        if (buffer == outputBuffers.end())
            return;
        const int newline = buffer->indexOf('\n');
        if (newline < 0)
            return;
        const QByteArray line = buffer->left(newline).trimmed();
        buffer->remove(0, newline + 1);
        if (!line.isEmpty())
            handleChefLine(process, line);
    }
}

void KitchenModule::handleChefLine(PosixWorkerProcess *process, const QByteArray &line)
{
    const ChefInfo info = chefWorkers.value(process);
    const QString message = QString::fromUtf8(line);
    const QRegularExpression dishExpression("dish=([^|]+)");
    const auto dishMatch = dishExpression.match(message);
    const QString dishName = dishMatch.hasMatch() ? dishMatch.captured(1) : info.dish;
    if (message.startsWith("COOKING|")) {
        const QRegularExpression progressExpression("progress=(\\d+)");
        const auto match = progressExpression.match(message);
        if (match.hasMatch()) {
            for (DishRecord &dish : kitchenDishes) {
                if (dish.order == info.order && dish.name == dishName &&
                    dish.status != "Ready") {
                    dish.progress = match.captured(1).toInt();
                    dish.status = "Cooking";
                }
            }
            publishDishes();
        }
    } else if (message.startsWith("DONE|")) {
        finishDish(info.order, dishName);
    }
}

void KitchenModule::handleChefFailure(PosixWorkerProcess *process, const ChefInfo &info,
                                      bool workerUnavailable)
{
    const bool wasCooking = info.stoveNumber > 0 && !info.dish.isEmpty();
    if (wasCooking) {
        activeChefs = qMax(0, activeChefs - 1);
        cookingOrders.remove(info.order);
        releaseStove(info.stoveNumber);
        const auto task = cookingTaskByOrder.take(info.order);
        if (task)
            cancelCookingTask(task);
        for (DishRecord &dish : kitchenDishes) {
            if (dish.order == info.order && dish.name == info.dish &&
                dish.status != "Ready" && dish.status != "Awaiting FIFO 2") {
                dish.status = "Cooking failed";
                dish.stoveNumber = 0;
                dish.actualCookMs = dish.cookDurationMs * dish.progress / 100;
            }
        }
        if (callbacks.orderStatus) {
            const QString status = workerUnavailable
                ? "Kitchen worker unavailable"
                : QString("Kitchen recovery — %1 failed; remaining dishes continue")
                      .arg(info.dish);
            callbacks.orderStatus(info.order, status);
        }
        if (workerUnavailable && callbacks.statusMessage)
            callbacks.statusMessage("Cannot start worker: " + workerExecutable);
    }

    if (process && chefByOrder.value(info.order) == process)
        chefByOrder.remove(info.order);
    if (chefByOrder.isEmpty())
        chefProcessGroup = -1;
    publishDishes();
    if (!wasCooking && !stoppingChefWorkers && callbacks.statusMessage) {
        callbacks.statusMessage(
            QString("Idle chef for order #%1 exited; queued dishes will be reassigned.")
                .arg(info.order));
    }
}

void KitchenModule::finishDish(int order, const QString &dishName)
{
    qint64 turnaroundMs = -1;
    bool priorityPolicy = false;
    int cookingSeconds = 0;
    const auto cookingTask = cookingTaskByOrder.take(order);
    if (cookingTask)
        cancelCookingTask(cookingTask);

    for (DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.name == dishName &&
            dish.status != "Ready" && dish.status != "Awaiting FIFO 2") {
            dish.status = "Awaiting FIFO 2";
            dish.progress = 100;
            dish.stoveNumber = 0;
            dish.turnaroundMs = qMax<qint64>(0, clock.elapsed() - dish.queuedAtMs);
            turnaroundMs = dish.turnaroundMs;
            priorityPolicy = dish.schedulingPolicy == "Priority";
            cookingSeconds = static_cast<int>(
                dish.cookDurationMs / kMillisecondsPerRealSecond);
            break;
        }
    }
    if (turnaroundMs < 0)
        return;

    PosixWorkerProcess *chef = chefByOrder.value(order, nullptr);
    if (chef && chefWorkers.contains(chef) && chefWorkers[chef].dish == dishName) {
        chefWorkers[chef].dish.clear();
        activeChefs = qMax(0, activeChefs - 1);
        cookingOrders.remove(order);
        releaseStove(chefWorkers[chef].stoveNumber);
        chefWorkers[chef].stoveNumber = 0;
    }
    publishDishes();
    writeDishReady(order, dishName, cookingSeconds);

    if (allDishesReported(order) && chef) {
        chefWorkers[chef].dish.clear();
        chefByOrder.remove(order);
        if (!chef->writeToStandardInput("QUIT\n"))
            chef->terminate();
    }
    if (callbacks.turnaroundMeasured)
        callbacks.turnaroundMeasured(turnaroundMs, priorityPolicy);
    schedule();
}

void KitchenModule::queueCookingTask(int order, const QString &dish, int seconds)
{
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    cookingTaskByOrder.insert(order, cancelled);
    enqueueCookingTask(seconds * kMillisecondsPerRealSecond, cancelled,
        [this, order, dish, cancelled] {
            QMetaObject::invokeMethod(this, [this, order, dish, cancelled] {
                if (stoppingChefWorkers || cancelled->load())
                    return;
                for (DishRecord &record : kitchenDishes) {
                    if (record.order == order && record.name == dish &&
                        record.status != "Ready" && record.status != "Cooking failed") {
                        record.cookingStartedAtMs = clock.elapsed();
                        record.status = "Cooking";
                    }
                }
                publishDishes();
            }, Qt::QueuedConnection);
        },
        [this, order, dish, cancelled](int progress) {
            QMetaObject::invokeMethod(this, [this, order, dish, progress, cancelled] {
                if (stoppingChefWorkers || cancelled->load())
                    return;
                for (DishRecord &record : kitchenDishes) {
                    if (record.order == order && record.name == dish &&
                        record.status != "Ready" && record.status != "Cooking failed")
                        record.progress = progress;
                }
                publishDishes();
            }, Qt::QueuedConnection);
        },
        [this, order, dish, cancelled](int actualCookMs) {
            QMetaObject::invokeMethod(this,
                [this, order, dish, cancelled, actualCookMs] {
                if (stoppingChefWorkers || cancelled->load())
                    return;
                for (DishRecord &record : kitchenDishes) {
                    if (record.order == order && record.name == dish)
                        record.actualCookMs = actualCookMs;
                }
                publishDishes();
                PosixWorkerProcess *chef = chefByOrder.value(order, nullptr);
                if (!chef || chef->state() != QProcess::Running ||
                    ::kill(static_cast<pid_t>(chef->processId()), SIGALRM) != 0) {
                    if (chef)
                        chef->terminate();
                    else if (callbacks.statusMessage)
                        callbacks.statusMessage(
                            QString("Chef process is unavailable for order #%1.").arg(order));
                }
            }, Qt::QueuedConnection);
        });
}

void KitchenModule::stopWorkers()
{
    if (stoppingChefWorkers)
        return;
    stoppingChefWorkers = true;
    for (const auto &task : cookingTaskByOrder)
        cancelCookingTask(task);
    cookingTaskByOrder.clear();

    const auto processes = chefWorkers.keys();
    chefWorkers.clear();
    outputBuffers.clear();
    chefByOrder.clear();
    cookingOrders.clear();
    activeChefs = 0;
    for (PosixWorkerProcess *process : processes) {
        if (!process)
            continue;
        QObject::disconnect(process, nullptr, this, nullptr);
        if (process->state() != QProcess::NotRunning) {
            process->terminate();
            if (!process->waitForFinished(300)) {
                process->kill();
                process->waitForFinished(300);
            }
        }
        delete process;
    }
    chefProcessGroup = -1;
}

}
