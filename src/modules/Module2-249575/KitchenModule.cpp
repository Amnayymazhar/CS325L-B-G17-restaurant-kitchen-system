#include "KitchenModule.h"

#include <algorithm>
#include <utility>

namespace restaurant::modules {

KitchenModule::KitchenModule(QObject *parent)
    : QObject(parent)
{
    clock.start();
    sem_init(&availableStoves, 0, 3);
    pthread_mutex_init(&stoveMutex, nullptr);
    pthread_mutex_init(&waitingDishesMutex, nullptr);
    pthread_mutex_init(&chefTasksMutex, nullptr);
    pthread_mutex_init(&pauseMutex, nullptr);
    pthread_cond_init(&pauseChanged, nullptr);
    sem_init(&chefTasksAvailable, 0, 0);

    if (pthread_create(&chefThreads[chefThreadsStarted], nullptr, chefThreadMain, this) == 0)
        ++chefThreadsStarted;

    pthread_attr_t customStackAttributes;
    if (pthread_attr_init(&customStackAttributes) == 0) {
        const size_t customStackSize = std::max<size_t>(1024 * 1024, PTHREAD_STACK_MIN);
        pthread_attr_setstacksize(&customStackAttributes, customStackSize);
        if (pthread_create(&chefThreads[chefThreadsStarted], &customStackAttributes,
                           chefThreadMain, this) == 0)
            ++chefThreadsStarted;
        if (chefThreadsStarted < 3 &&
            pthread_create(&chefThreads[chefThreadsStarted], &customStackAttributes,
                           chefThreadMain, this) == 0)
            ++chefThreadsStarted;
        pthread_attr_destroy(&customStackAttributes);
    }
}

KitchenModule::~KitchenModule()
{
    stopWorkers();
    pthread_mutex_lock(&chefTasksMutex);
    stoppingThreads = true;
    pthread_mutex_unlock(&chefTasksMutex);
    pthread_mutex_lock(&pauseMutex);
    pthread_cond_broadcast(&pauseChanged);
    pthread_mutex_unlock(&pauseMutex);
    for (int i = 0; i < chefThreadsStarted; ++i)
        sem_post(&chefTasksAvailable);
    for (int i = 0; i < chefThreadsStarted; ++i)
        pthread_join(chefThreads[i], nullptr);
    sem_destroy(&chefTasksAvailable);
    pthread_mutex_destroy(&chefTasksMutex);
    pthread_mutex_destroy(&waitingDishesMutex);
    pthread_mutex_destroy(&stoveMutex);
    pthread_cond_destroy(&pauseChanged);
    pthread_mutex_destroy(&pauseMutex);
    sem_destroy(&availableStoves);
}

void KitchenModule::setScheduling(DishScheduling value)
{
    algorithm = value;
}

KitchenModule::DishScheduling KitchenModule::scheduling() const
{
    return algorithm;
}

void KitchenModule::setCallbacks(Callbacks value)
{
    callbacks = std::move(value);
}

void KitchenModule::configureWorkers(const QString &executablePath)
{
    workerExecutable = executablePath;
}

int KitchenModule::maxStoves() const
{
    return 3;
}

int KitchenModule::tryAcquireStove()
{
    if (sem_trywait(&availableStoves) != 0)
        return 0;
    pthread_mutex_lock(&stoveMutex);
    for (int index = 0; index < 3; ++index) {
        if (!stoveBusy[index]) {
            stoveBusy[index] = true;
            pthread_mutex_unlock(&stoveMutex);
            return index + 1;
        }
    }
    pthread_mutex_unlock(&stoveMutex);
    sem_post(&availableStoves);
    return 0;
}

void KitchenModule::releaseStove(int stoveNumber)
{
    if (stoveNumber < 1 || stoveNumber > 3)
        return;
    pthread_mutex_lock(&stoveMutex);
    const bool wasBusy = stoveBusy[stoveNumber - 1];
    stoveBusy[stoveNumber - 1] = false;
    pthread_mutex_unlock(&stoveMutex);
    if (wasBusy)
        sem_post(&availableStoves);
}

int KitchenModule::chefThreadCount() const
{
    return chefThreadsStarted;
}

void KitchenModule::enqueueChefTask(std::function<void()> task)
{
    pthread_mutex_lock(&chefTasksMutex);
    chefTasks.enqueue(std::move(task));
    pthread_mutex_unlock(&chefTasksMutex);
    sem_post(&chefTasksAvailable);
}

}
