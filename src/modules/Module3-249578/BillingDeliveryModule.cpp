#include "BillingDeliveryModule.h"

#include <algorithm>
#include <cerrno>

#include <QMetaObject>
#include <QObject>

namespace restaurant::modules {

BillingDeliveryModule::BillingDeliveryModule()
{
    sem_init(&availableRiders, 0, 2);
    pthread_mutex_init(&billsMutex, nullptr);
    pthread_mutex_init(&billingQueueMutex, nullptr);
    sem_init(&billingTasksAvailable, 0, 0);
    sem_init(&deliveryNotifications, 0, 0);
    sem_init(&deliveryTrackerStopped, 0, 0);
    allocatedBlocks.fill(false, memoryBlocks.size());
}

BillingDeliveryModule::~BillingDeliveryModule()
{
    stopThreads();
    sem_destroy(&deliveryTrackerStopped);
    sem_destroy(&deliveryNotifications);
    sem_destroy(&billingTasksAvailable);
    pthread_mutex_destroy(&billingQueueMutex);
    pthread_mutex_destroy(&billsMutex);
    sem_destroy(&availableRiders);
}

void BillingDeliveryModule::setMemoryAlgorithm(MemoryAlgorithm value)
{
    pthread_mutex_lock(&billsMutex);
    algorithm = value;
    pthread_mutex_unlock(&billsMutex);
}

BillingDeliveryModule::BillCalculation BillingDeliveryModule::calculateBill(
    int order, const QStringList &dishes)
{
    pthread_mutex_lock(&billsMutex);
    BillCalculation result;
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
        if (selected < 0 || (algorithm == MemoryAlgorithm::BestFit && memoryBlocks[i] < memoryBlocks[selected]))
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
    lastFragmentation = result.fragmentationBytes;
    allocatedBlocks[selected] = true;
    orderBlocks.insert(order, selected);
    orderFragmentation.insert(order, lastFragmentation);
    accumulatedFragmentation += lastFragmentation;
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
        const auto waste = orderFragmentation.find(order);
        if (waste != orderFragmentation.end()) {
            accumulatedFragmentation = std::max(0, accumulatedFragmentation - waste.value());
            orderFragmentation.erase(waste);
        }
    }
    pthread_mutex_unlock(&billsMutex);
}

int BillingDeliveryModule::maxRiders() const { return 2; }
bool BillingDeliveryModule::tryAcquireRider() { return sem_trywait(&availableRiders) == 0; }
void BillingDeliveryModule::releaseRider() { sem_post(&availableRiders); }
int BillingDeliveryModule::lastFragmentationBytes() const
{
    pthread_mutex_lock(&billsMutex);
    const int value = lastFragmentation;
    pthread_mutex_unlock(&billsMutex);
    return value;
}
int BillingDeliveryModule::totalFragmentationBytes() const
{
    pthread_mutex_lock(&billsMutex);
    const int value = accumulatedFragmentation;
    pthread_mutex_unlock(&billsMutex);
    return value;
}
void BillingDeliveryModule::lockBills() { pthread_mutex_lock(&billsMutex); }
void BillingDeliveryModule::unlockBills() { pthread_mutex_unlock(&billsMutex); }

void BillingDeliveryModule::startBillingThread(QObject *context)
{
    if (billingThreadStarted)
        return;
    billingContext = context;
    stoppingBillingThread = false;
    billingThreadStarted = pthread_create(&billingThread, nullptr, billingThreadMain, this) == 0;
}

void BillingDeliveryModule::enqueueBill(int order, const QStringList &dishes, BillCompletion completion)
{
    pthread_mutex_lock(&billingQueueMutex);
    billingTasks.enqueue({order, dishes, std::move(completion)});
    pthread_mutex_unlock(&billingQueueMutex);
    sem_post(&billingTasksAvailable);
}