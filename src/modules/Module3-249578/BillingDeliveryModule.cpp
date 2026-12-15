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

void BillingDeliveryModule::startDetachedDeliveryTracker(QObject *context, std::function<void()> callback)
{
    if (deliveryTrackerStarted)
        return;
    deliveryContext = context;
    deliveryCallback = std::move(callback);
    stoppingDeliveryTracker = false;

    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0)
        return;
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    deliveryTrackerStarted = pthread_create(&deliveryTrackerThread, &attributes,
        deliveryTrackerMain, this) == 0;
    pthread_attr_destroy(&attributes);
}

void BillingDeliveryModule::notifyDeliveryAvailable()
{
    if (deliveryTrackerStarted)
        sem_post(&deliveryNotifications);
}

void BillingDeliveryModule::stopThreads()
{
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

bool BillingDeliveryModule::startIpc(QObject *context,
    std::function<void(int, const QString &, int)> readyCallback,
    std::function<void(const QString &)> errorCallback)
{
    return fifoEndpoint.start("billing", "/tmp/ready_fifo", "/tmp/status_fifo",
        [context, readyCallback](const QByteArray &line) {
            const QList<QByteArray> fields = line.split('|');
            bool validOrder = false;
            bool validSeconds = false;
            const int order = fields.value(0).toInt(&validOrder);
            const int seconds = fields.value(3).toInt(&validSeconds);
            if (!validOrder || !validSeconds || fields.size() < 4 ||
                fields.value(2).compare("READY", Qt::CaseInsensitive) != 0)
                return false;
            const QString dish = QString::fromUtf8(fields.value(1));
            if (dish.isEmpty() || seconds <= 0)
                return false;
            return QMetaObject::invokeMethod(context, [readyCallback, order, dish, seconds] {
                if (readyCallback)
                    readyCallback(order, dish, seconds);
            }, Qt::QueuedConnection);
        },
        [context, errorCallback](const QByteArray &line, const QString &error) {
            const int order = line.left(line.indexOf('|')).toInt();
            const QString message = QString("Billing FIFO 3 write failed for order=%1: %2")
                .arg(order).arg(error);
            QMetaObject::invokeMethod(context, [errorCallback, message] {
                if (errorCallback)
                    errorCallback(message);
            }, Qt::QueuedConnection);
        });
}

void BillingDeliveryModule::stopIpc() { fifoEndpoint.stop(); }

void BillingDeliveryModule::writeDeliveryStatus(int order)
{
    fifoEndpoint.enqueueWrite(QByteArray::number(order) + "|PAID|DELIVERED");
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
            ? BillingTask{-1, {}, {}}
            : module->billingTasks.dequeue();
        pthread_mutex_unlock(&module->billingQueueMutex);
        if (task.order < 0)
            continue;

        const BillCalculation calculation = module->calculateBill(task.order, task.dishes);
        QMetaObject::invokeMethod(module->billingContext,
            [task, calculation] {
                if (task.completion)
                    task.completion(task.order, calculation);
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
        QMetaObject::invokeMethod(module->deliveryContext, module->deliveryCallback, Qt::QueuedConnection);
    }
    sem_post(&module->deliveryTrackerStopped);
    return nullptr;
}

}
