#include "OrderTerminalModule.h"

#include <QMetaObject>
#include <QObject>
#include <QProcess>
#include <chrono>
#include <thread>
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
    sem_destroy(&dispatchAvailable);
    pthread_mutex_destroy(&orderQueueMutex);
    sem_destroy(&waitingOrderSlots);
}

void OrderTerminalModule::configureTerminalWorkers(
    QObject *owner, const QString &path,
    std::function<void(int, const QString &)> errorCallback)
{
    terminalOwner = owner;
    workerExecutable = path;
    terminalErrorCallback = std::move(errorCallback);
}