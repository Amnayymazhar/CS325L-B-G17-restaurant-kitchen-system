#include "BillingDeliveryModule.h"

#include <cerrno>
#include <utility>

namespace restaurant::modules {

BillingDeliveryModule::BillingDeliveryModule(QObject *parent)
    : QObject(parent)
{
    sem_init(&availableRiders, 0, 2);
    pthread_mutex_init(&billsMutex, nullptr);
    pthread_mutex_init(&billingQueueMutex, nullptr);
    sem_init(&billingTasksAvailable, 0, 0);
    sem_init(&deliveryNotifications, 0, 0);
    sem_init(&deliveryTrackerStopped, 0, 0);
    allocatedBlocks.fill(false, memoryBlocks.size());

    setupSignalHandling();
    signalPollTimer.setInterval(50);
    connect(&signalPollTimer, &QTimer::timeout, this,
            [this] { pollDeliverySignals(); });
    signalPollTimer.start();
}

BillingDeliveryModule::~BillingDeliveryModule()
{
    stopThreads();
    stopIpc();
    signalPollTimer.stop();
    sem_destroy(&deliveryTrackerStopped);
    sem_destroy(&deliveryNotifications);
    sem_destroy(&billingTasksAvailable);
    pthread_mutex_destroy(&billingQueueMutex);
    pthread_mutex_destroy(&billsMutex);
    sem_destroy(&availableRiders);
}

void BillingDeliveryModule::setCallbacks(Callbacks value)
{
    callbacks = std::move(value);
    if (!signalHandlersReady && callbacks.statusMessage)
        callbacks.statusMessage("Reliable delivery signal handling could not be initialized.");
}

void BillingDeliveryModule::setMemoryAlgorithm(MemoryAlgorithm value)
{
    pthread_mutex_lock(&billsMutex);
    algorithm = value;
    pthread_mutex_unlock(&billsMutex);
}

void BillingDeliveryModule::configureRiders(
    const QString &executablePath, std::function<int(int)> deliveryDurationSeconds)
{
    workerExecutable = executablePath;
    deliveryDuration = std::move(deliveryDurationSeconds);
}

BillingDeliveryModule::BillCalculation BillingDeliveryModule::calculateBill(
    int order, const QStringList &dishes)
{
    pthread_mutex_lock(&billsMutex);
    BillCalculation result;
    result.algorithm = algorithm;
    result.requestedBytes = 48 + dishes.size() * 16;
    if (orderBlocks.contains(order)) {
        result.error = "A bill-memory block is already allocated for this order.";
        pthread_mutex_unlock(&billsMutex);
        return result;
    }
    if (!restaurant::domain::menuTotal(dishes, &result.total)) {
        result.error = "Order contains a dish missing from the menu catalogue.";
        pthread_mutex_unlock(&billsMutex);
        return result;
    }
    int selected = -1;
    for (int i = 0; i < memoryBlocks.size(); ++i) {
        if (allocatedBlocks[i] || memoryBlocks[i] < result.requestedBytes)
            continue;
        if (selected < 0 ||
            (algorithm == MemoryAlgorithm::BestFit &&
             memoryBlocks[i] < memoryBlocks[selected]))
            selected = i;
        if (algorithm == MemoryAlgorithm::FirstFit)
            break;
    }
    if (selected < 0) {
        result.error = "No bill-memory block can fit this record.";
        pthread_mutex_unlock(&billsMutex);
        return result;
    }
    result.allocated = true;
    result.fragmentationBytes = memoryBlocks[selected] - result.requestedBytes;
    allocatedBlocks[selected] = true;
    orderBlocks.insert(order, selected);
    pthread_mutex_unlock(&billsMutex);
    return result;
}

void BillingDeliveryModule::releaseBillBlock(int order)
{
    pthread_mutex_lock(&billsMutex);
    const auto allocation = orderBlocks.find(order);
    if (allocation != orderBlocks.end()) {
        const int block = allocation.value();
        if (block >= 0 && block < allocatedBlocks.size())
            allocatedBlocks[block] = false;
        orderBlocks.erase(allocation);
    }
    pthread_mutex_unlock(&billsMutex);
}

void BillingDeliveryModule::startThreads()
{
    if (!billingThreadStarted) {
        stoppingBillingThread = false;
        billingThreadStarted = pthread_create(
            &billingThread, nullptr, billingThreadMain, this) == 0;
        if (!billingThreadStarted && callbacks.statusMessage)
            callbacks.statusMessage("Could not start the billing worker thread.");
    }
    if (deliveryTrackerStarted)
        return;

    stoppingDeliveryTracker = false;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) {
        if (callbacks.statusMessage)
            callbacks.statusMessage("Could not initialize the delivery tracker thread.");
        return;
    }
    if (pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED) != 0) {
        pthread_attr_destroy(&attributes);
        if (callbacks.statusMessage)
            callbacks.statusMessage("Could not configure the delivery tracker thread.");
        return;
    }
    deliveryTrackerStarted = pthread_create(&deliveryTrackerThread, &attributes,
        deliveryTrackerMain, this) == 0;
    pthread_attr_destroy(&attributes);
    if (!deliveryTrackerStarted && callbacks.statusMessage)
        callbacks.statusMessage("Could not start the delivery tracker thread.");
}

void BillingDeliveryModule::enqueueBill(int order, const QStringList &dishes)
{
    if (queuedBills.contains(order))
        return;
    queuedBills.insert(order);
    if (!billingThreadStarted) {
        recordBillingFailure(
            order, "Billing failed: billing worker is unavailable", "Billing failed");
        if (callbacks.statusMessage)
            callbacks.statusMessage("Cannot bill order: billing worker is unavailable.");
        return;
    }
    pthread_mutex_lock(&billingQueueMutex);
    billingTasks.enqueue({order, dishes});
    pthread_mutex_unlock(&billingQueueMutex);
    sem_post(&billingTasksAvailable);
}

void BillingDeliveryModule::notifyDishReady(
    int order, const QString &dish, const QStringList &orderDishes)
{
    if (order <= 0 || dish.isEmpty() || queuedBills.contains(order))
        return;

    QStringList remainingDishes = orderDishes;
    for (const QString &readyDish : readyDishesByOrder.value(order))
        remainingDishes.removeOne(readyDish);
    if (!remainingDishes.removeOne(dish))
        return;
    readyDishesByOrder[order].append(dish);
    if (remainingDishes.isEmpty()) {
        enqueueBill(order, orderDishes);
        readyDishesByOrder.remove(order);
    }
}

bool BillingDeliveryModule::isDelivered(int order) const
{
    pthread_mutex_lock(&billsMutex);
    bool delivered = false;
    for (const BillRecord &bill : billRecords) {
        if (bill.order == order) {
            delivered = bill.status == "Delivered";
            break;
        }
    }
    pthread_mutex_unlock(&billsMutex);
    return delivered;
}

void BillingDeliveryModule::recordBillingFailure(
    int order, const QString &billStatus, const QString &orderStatus)
{
    pthread_mutex_lock(&billsMutex);
    for (const BillRecord &existing : billRecords) {
        if (existing.order == order) {
            pthread_mutex_unlock(&billsMutex);
            return;
        }
    }
    queuedBills.insert(order);
    readyDishesByOrder.remove(order);
    BillRecord bill;
    bill.order = order;
    bill.status = billStatus;
    billRecords.append(bill);
    pthread_mutex_unlock(&billsMutex);
    publishBills();
    if (callbacks.orderStatus)
        callbacks.orderStatus(order, orderStatus);
}

void BillingDeliveryModule::markDeliveryStatusFailed(int order)
{
    pthread_mutex_lock(&billsMutex);
    const int index = billIndex(order);
    if (index < 0) {
        pthread_mutex_unlock(&billsMutex);
        return;
    }
    billRecords[index].status = "Delivery status failed";
    pthread_mutex_unlock(&billsMutex);
    publishBills();
}

bool BillingDeliveryModule::tryAcquireRider()
{
    return sem_trywait(&availableRiders) == 0;
}

void BillingDeliveryModule::releaseRider()
{
    sem_post(&availableRiders);
}

void BillingDeliveryModule::notifyDeliveryAvailable()
{
    if (deliveryTrackerStarted)
        sem_post(&deliveryNotifications);
    else if (!stoppingRiderWorkers)
        QTimer::singleShot(0, this, [this] { dispatchRiders(); });
}

void BillingDeliveryModule::stopThreads()
{
    stopRiderWorkers();
    if (billingThreadStarted) {
        pthread_mutex_lock(&billingQueueMutex);
        stoppingBillingThread = true;
        pthread_mutex_unlock(&billingQueueMutex);
        sem_post(&billingTasksAvailable);
        pthread_join(billingThread, nullptr);
        billingThreadStarted = false;
    }
    if (deliveryTrackerStarted) {
        stoppingDeliveryTracker = true;
        sem_post(&deliveryNotifications);
        while (sem_wait(&deliveryTrackerStopped) != 0 && errno == EINTR) {}
        deliveryTrackerStarted = false;
    }
}

void BillingDeliveryModule::publishBills()
{
    if (!callbacks.billsChanged)
        return;
    pthread_mutex_lock(&billsMutex);
    const BillList snapshot = billRecords;
    const double sales = salesTotal;
    pthread_mutex_unlock(&billsMutex);
    callbacks.billsChanged(snapshot, sales);
}

int BillingDeliveryModule::billIndex(int order) const
{
    for (int i = 0; i < billRecords.size(); ++i) {
        if (billRecords[i].order == order)
            return i;
    }
    return -1;
}

}
