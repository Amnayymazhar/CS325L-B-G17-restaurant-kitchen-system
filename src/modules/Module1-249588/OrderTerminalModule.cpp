#include "OrderTerminalModule.h"

namespace restaurant::modules {

OrderTerminalModule::OrderTerminalModule()
{
    sem_init(&waitingOrderSlots, 0, 10);
    pthread_mutex_init(&orderQueueMutex, nullptr);
    sem_init(&dispatchAvailable, 0, 0);
}

OrderTerminalModule::~OrderTerminalModule()
{
    stopTerminalWorkers();
    stopIpc();
    removeIpcFifos();
    sem_destroy(&dispatchAvailable);
    pthread_mutex_destroy(&orderQueueMutex);
    sem_destroy(&waitingOrderSlots);
}

void OrderTerminalModule::setScheduling(SchedulingAlgorithm algorithm)
{
    pthread_mutex_lock(&orderQueueMutex);
    scheduling = algorithm;
    pthread_mutex_unlock(&orderQueueMutex);
}

OrderTerminalModule::SchedulingAlgorithm OrderTerminalModule::schedulingAlgorithm() const
{
    pthread_mutex_lock(&orderQueueMutex);
    const SchedulingAlgorithm result = scheduling;
    pthread_mutex_unlock(&orderQueueMutex);
    return result;
}

bool OrderTerminalModule::tryReserveOrder()
{
    return sem_trywait(&waitingOrderSlots) == 0;
}

void OrderTerminalModule::releaseOrder()
{
    sem_post(&waitingOrderSlots);
}

}
