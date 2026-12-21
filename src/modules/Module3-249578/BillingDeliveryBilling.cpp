#include "BillingDeliveryModule.h"

#include <QMetaObject>

#include <cerrno>

namespace restaurant::modules {

namespace {
constexpr int kMaxRiders = 2;
}

void BillingDeliveryModule::completeBilling(
    const BillingTask &task, const BillCalculation &calculation)
{
    if (billIndex(task.order) >= 0) {
        if (calculation.allocated)
            releaseBillBlock(task.order);
        return;
    }

    BillRecord bill;
    bill.order = task.order;
    bill.total = calculation.allocated ? calculation.total : 0.0;
    bill.fragmentationBytes = calculation.fragmentationBytes;
    bill.requestedBytes = calculation.requestedBytes;
    if (!calculation.allocated) {
        bill.status = "Billing failed: " + calculation.error;
        pthread_mutex_lock(&billsMutex);
        billRecords.append(bill);
        pthread_mutex_unlock(&billsMutex);
        publishBills();
        if (callbacks.orderStatus)
            callbacks.orderStatus(task.order, "Billing failed");
        if (callbacks.statusMessage)
            callbacks.statusMessage(
                QString("Could not bill order #%1: %2")
                    .arg(task.order).arg(calculation.error));
        return;
    }

    pthread_mutex_lock(&billsMutex);
    billRecords.append(bill);
    salesTotal += bill.total;
    pthread_mutex_unlock(&billsMutex);

    waitingDeliveries.enqueue(task.order);
    publishBills();
    if (callbacks.orderStatus)
        callbacks.orderStatus(task.order, "Ready — awaiting delivery");
    if (callbacks.fragmentationMeasured)
        callbacks.fragmentationMeasured(
            calculation.algorithm, calculation.fragmentationBytes);
    notifyDeliveryAvailable();
}

void BillingDeliveryModule::dispatchRiders()
{
    if (stoppingRiderWorkers)
        return;
    while (activeRiders < kMaxRiders && !waitingDeliveries.isEmpty()) {
        if (!tryAcquireRider())
            return;
        const int order = waitingDeliveries.dequeue();
        const int index = billIndex(order);
        pthread_mutex_lock(&billsMutex);
        const bool noBill = index < 0;
        const bool alreadyDelivered =
            !noBill && billRecords[index].status == "Delivered";
        if (!noBill && !alreadyDelivered) {
            billRecords[index].status = "Rider assigned";
            billRecords[index].progress = 0;
        }
        pthread_mutex_unlock(&billsMutex);
        if (noBill || alreadyDelivered) {
            releaseRider();
            continue;
        }
        ++activeRiders;
        publishBills();
        const int seconds = deliveryDuration ? deliveryDuration(order) : 1;
        launchRider(order, seconds);
    }
}

void *BillingDeliveryModule::billingThreadMain(void *context)
{
    auto *module = static_cast<BillingDeliveryModule *>(context);
    for (;;) {
        while (sem_wait(&module->billingTasksAvailable) != 0 && errno == EINTR) {}
        pthread_mutex_lock(&module->billingQueueMutex);
        if (module->stoppingBillingThread && module->billingTasks.isEmpty()) {
            pthread_mutex_unlock(&module->billingQueueMutex);
            break;
        }
        const BillingTask task = module->billingTasks.isEmpty()
            ? BillingTask {-1, {}} : module->billingTasks.dequeue();
        pthread_mutex_unlock(&module->billingQueueMutex);
        if (task.order < 0)
            continue;

        const BillCalculation calculation = module->calculateBill(task.order, task.dishes);
        QMetaObject::invokeMethod(module,
            [module, task, calculation] {
                module->completeBilling(task, calculation);
            }, Qt::QueuedConnection);
    }
    return nullptr;
}

void *BillingDeliveryModule::deliveryTrackerMain(void *context)
{
    auto *module = static_cast<BillingDeliveryModule *>(context);
    for (;;) {
        while (sem_wait(&module->deliveryNotifications) != 0 && errno == EINTR) {}
        if (module->stoppingDeliveryTracker)
            break;
        QMetaObject::invokeMethod(module,
            [module] { module->dispatchRiders(); }, Qt::QueuedConnection);
    }
    sem_post(&module->deliveryTrackerStopped);
    return nullptr;
}

}
