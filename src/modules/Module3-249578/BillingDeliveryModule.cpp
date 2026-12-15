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