#pragma once

#include "../../domain/Records.h"
#include "../../services/FifoEndpoint.h"
#include <QString>
#include <pthread.h>
#include <semaphore.h>

#include <functional>
#include <QQueue>
#include <QSet>
#include <atomic>
#include <memory>
#include <optional>

class QObject;

namespace restaurant::modules {

class KitchenModule {
public:
    enum class DishScheduling { SJF, Priority };
    struct PendingDish { int order; QString name; int seconds; int priority; };

    KitchenModule();
    ~KitchenModule();

    void setScheduling(DishScheduling algorithm);
    DishScheduling scheduling() const;
    int maxStoves() const;
    int tryAcquireStove();
    void releaseStove(int stoveNumber);
    int chefThreadCount() const;
    void enqueueDish(PendingDish dish);
    std::optional<PendingDish> takeNextDish(const QSet<int> &ordersAlreadyCooking);
    void enqueueChefTask(std::function<void()> task);
    void enqueueCookingTask(int durationMs, std::shared_ptr<std::atomic_bool> cancelled,
                            std::function<void()> started, std::function<void(int)> progress,
                            std::function<void(int)> completed);
    void cancelCookingTask(const std::shared_ptr<std::atomic_bool> &cancelled);
    void setPaused(bool paused);
    bool startIpc(QObject *context,
                  std::function<void(int, int, const QVector<OrderedDish> &)> orderCallback,
                  std::function<void(const QString &)> errorCallback);
    void stopIpc();
    void writeDishReady(int order, const QString &dish, int cookingSeconds);

private:
    static void *chefThreadMain(void *context);

    DishScheduling algorithm = DishScheduling::SJF;
    sem_t availableStoves {};
    pthread_mutex_t stoveMutex {};
    bool stoveBusy[3] {};
    QQueue<PendingDish> waitingDishes;
    pthread_mutex_t waitingDishesMutex {};
    pthread_mutex_t chefTasksMutex {};
    pthread_mutex_t pauseMutex {};
    pthread_cond_t pauseChanged {};
    sem_t chefTasksAvailable {};
    QQueue<std::function<void()>> chefTasks;
    pthread_t chefThreads[2] {};
    int chefThreadsStarted = 0;
    std::atomic_bool stoppingThreads {false};
    bool paused = false;
    FifoEndpoint fifoEndpoint;
};

}
