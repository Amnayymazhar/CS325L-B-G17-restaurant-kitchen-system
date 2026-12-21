#include "BillingDeliveryModule.h"

#include "../../services/PosixWorkerProcess.h"

#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

namespace {
volatile sig_atomic_t deliverySignalReceived = 0;
volatile sig_atomic_t deliverySignalOrder = 0;
volatile sig_atomic_t deliverySignalPid = 0;

const bool reliableDeliverySignalBlockedAtStartup = [] {
    sigset_t signalSet;
    sigemptyset(&signalSet);
    sigaddset(&signalSet, SIGRTMIN);
    return pthread_sigmask(SIG_BLOCK, &signalSet, nullptr) == 0;
}();

void handleDeliverySignal(int, siginfo_t *signalInfo, void *)
{
    deliverySignalReceived = 1;
    deliverySignalOrder = signalInfo ? signalInfo->si_value.sival_int : 0;
    deliverySignalPid = signalInfo ? signalInfo->si_pid : 0;
}
}

namespace restaurant::modules {

namespace {
constexpr int kMaxRiders = 2;
constexpr int kMillisecondsPerRealSecond = 1000;
}

void BillingDeliveryModule::setupSignalHandling()
{
    sigset_t signalSet;
    sigemptyset(&signalSet);
    sigaddset(&signalSet, SIGRTMIN);
    const bool signalsBlockedOnMainThread =
        pthread_sigmask(SIG_BLOCK, &signalSet, nullptr) == 0;

    struct sigaction action {};
    action.sa_sigaction = handleDeliverySignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART | SA_SIGINFO;
    signalHandlersReady = reliableDeliverySignalBlockedAtStartup &&
        signalsBlockedOnMainThread && sigaction(SIGUSR1, &action, nullptr) == 0;
}

void BillingDeliveryModule::launchRider(int order, int seconds)
{
    if (!QFileInfo::exists(workerExecutable)) {
        activeRiders = qMax(0, activeRiders - 1);
        releaseRider();
        const int index = billIndex(order);
        bool failed = false;
        if (index >= 0) {
            pthread_mutex_lock(&billsMutex);
            failed = billRecords[index].status != "Delivered";
            if (failed)
                billRecords[index].status = "Delivery failed";
            pthread_mutex_unlock(&billsMutex);
        }
        if (failed) {
            releaseBillBlock(order);
            publishBills();
            if (callbacks.orderStatus)
                callbacks.orderStatus(order, "Delivery failed");
        }
        notifyDeliveryAvailable();
        if (callbacks.statusMessage)
            callbacks.statusMessage("Cannot start worker: " + workerExecutable);
        return;
    }

    auto *process = new PosixWorkerProcess(this);
    riderWorkers.insert(process, {order});
    outputBuffers.insert(process, {});

    connect(process, &PosixWorkerProcess::readyReadStandardOutput, this,
            [this, process] { consumeRiderOutput(process); });
    connect(process, &PosixWorkerProcess::started, this, [this, process, order] {
        riderOrderByPid.insert(process->processId(), order);
    });
    connect(process, &PosixWorkerProcess::finished, this,
            [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        consumeRiderOutput(process);
        const RiderInfo info = riderWorkers.take(process);
        outputBuffers.remove(process);
        activeRiders = qMax(0, activeRiders - 1);
        releaseRider();
        if (exitStatus == QProcess::NormalExit && exitCode == 0 &&
            riderOutputCompleted.contains(info.order)) {
            completeRiderDelivery(info.order);
            riderOutputCompleted.remove(info.order);
        }
        if (exitStatus != QProcess::NormalExit || exitCode != 0)
            handleRiderFailure(info);
        notifyDeliveryAvailable();
        process->deleteLater();
    });
    connect(process, &PosixWorkerProcess::errorOccurred, this,
            [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !riderWorkers.contains(process))
            return;
        const RiderInfo info = riderWorkers.take(process);
        outputBuffers.remove(process);
        activeRiders = qMax(0, activeRiders - 1);
        releaseRider();
        handleRiderFailure(info);
        notifyDeliveryAvailable();
        process->deleteLater();
    });

    const QStringList arguments {
        "rider",
        QString::number(seconds * kMillisecondsPerRealSecond),
        QString::number(order)
    };
    process->start(workerExecutable, arguments);
}

void BillingDeliveryModule::consumeRiderOutput(PosixWorkerProcess *process)
{
    if (!riderWorkers.contains(process))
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
            handleRiderLine(process, line);
    }
}

void BillingDeliveryModule::handleRiderLine(
    PosixWorkerProcess *process, const QByteArray &line)
{
    const RiderInfo info = riderWorkers.value(process);
    const QString message = QString::fromUtf8(line);
    const int index = billIndex(info.order);
    if (index < 0)
        return;
    if (message.startsWith("SIGNAL_ERROR|")) {
        if (callbacks.statusMessage) {
            callbacks.statusMessage(
                QString("Reliable delivery signal failed for order #%1; worker completion output will be used.")
                    .arg(info.order));
        }
    } else if (message.startsWith("RIDING|")) {
        if (completedRiderOrders.contains(info.order))
            return;
        const QRegularExpression progressExpression("progress=(\\d+)");
        const auto match = progressExpression.match(message);
        if (match.hasMatch()) {
            pthread_mutex_lock(&billsMutex);
            if (billRecords[index].status == "Delivered") {
                pthread_mutex_unlock(&billsMutex);
                return;
            }
            billRecords[index].progress = match.captured(1).toInt();
            billRecords[index].status = "Out for delivery";
            pthread_mutex_unlock(&billsMutex);
            publishBills();
        }
    } else if (message.startsWith("DELIVERED|")) {
        riderOutputCompleted.insert(info.order);
        completeRiderDelivery(info.order);
    }
}

void BillingDeliveryModule::handleRiderFailure(
    const RiderInfo &info)
{
    for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
        if (it.value() == info.order)
            it = riderOrderByPid.erase(it);
        else
            ++it;
    }
    const int index = billIndex(info.order);
    if (index < 0)
        return;
    pthread_mutex_lock(&billsMutex);
    if (billRecords[index].status == "Delivered") {
        pthread_mutex_unlock(&billsMutex);
        return;
    }
    billRecords[index].status = "Delivery failed";
    pthread_mutex_unlock(&billsMutex);
    riderOutputCompleted.remove(info.order);
    releaseBillBlock(info.order);
    publishBills();
    if (callbacks.orderStatus)
        callbacks.orderStatus(info.order, "Delivery failed");
}

void BillingDeliveryModule::completeRiderDelivery(int order)
{
    const int index = billIndex(order);
    if (index < 0 || completedRiderOrders.contains(order))
        return;
    completedRiderOrders.insert(order);
    pthread_mutex_lock(&billsMutex);
    if (billRecords[index].status == "Delivered") {
        pthread_mutex_unlock(&billsMutex);
        return;
    }

    for (auto it = riderOrderByPid.begin(); it != riderOrderByPid.end();) {
        if (it.value() == order)
            it = riderOrderByPid.erase(it);
        else
            ++it;
    }

    billRecords[index].status = "Delivered";
    billRecords[index].progress = 100;
    billRecords[index].paid = true;
    pthread_mutex_unlock(&billsMutex);
    releaseBillBlock(order);
    publishBills();
    if (callbacks.statusMessage)
        callbacks.statusMessage(
            QString("Order #%1 delivery completion confirmed.").arg(order));
    writeDeliveryStatus(order);
}

void BillingDeliveryModule::pollDeliverySignals()
{
    if (!ownsIpcEndpoints)
        return;
    if (deliverySignalReceived) {
        deliverySignalReceived = 0;
        const int order = deliverySignalOrder;
        const qint64 senderPid = deliverySignalPid;
        deliverySignalOrder = 0;
        deliverySignalPid = 0;
        if (order > 0 && riderOrderByPid.value(senderPid, -1) == order) {
            riderOrderByPid.remove(senderPid);
            const bool wasDelivered = isDelivered(order);
            completeRiderDelivery(order);
            if (!wasDelivered && callbacks.statusMessage)
                callbacks.statusMessage(
                    QString("Rider for order #%1 sent SIGUSR1: delivered.").arg(order));
        }
    }

    sigset_t reliableSignals;
    sigemptyset(&reliableSignals);
    sigaddset(&reliableSignals, SIGRTMIN);
    const timespec noWait {};
    siginfo_t queuedSignal {};
    int receivedSignal = 0;
    while ((receivedSignal = sigtimedwait(
                &reliableSignals, &queuedSignal, &noWait)) == SIGRTMIN) {
        const int order = queuedSignal.si_value.sival_int;
        const qint64 senderPid = queuedSignal.si_pid;
        if (order > 0 && riderOrderByPid.value(senderPid, -1) == order) {
            const bool wasDelivered = isDelivered(order);
            completeRiderDelivery(order);
            if (!wasDelivered && callbacks.statusMessage) {
                callbacks.statusMessage(
                    QString("Rider completion signal queued for order #%1.").arg(order));
            }
        }
    }
}

void BillingDeliveryModule::stopRiderWorkers()
{
    signalPollTimer.stop();
    if (stoppingRiderWorkers)
        return;
    stoppingRiderWorkers = true;
    const auto processes = riderWorkers.keys();
    riderWorkers.clear();
    outputBuffers.clear();
    riderOrderByPid.clear();
    activeRiders = 0;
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
}

}
