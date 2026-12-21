#pragma once

#include "../../domain/Records.h"
#include "../../services/FifoEndpoint.h"
#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QHash>
#include <QString>
#include <pthread.h>
#include <semaphore.h>
#include <sys/types.h>

#include <functional>
#include <QQueue>
#include <QSet>
#include <atomic>
#include <memory>
#include <optional>

class PosixWorkerProcess;

namespace restaurant::modules {

class KitchenModule : public QObject {
public:
    enum class DishScheduling { SJF, Priority };
    struct PendingDish { int order; QString name; int seconds; int priority; };
    struct Callbacks {
        std::function<void(const DishList &)> dishesChanged;
        std::function<void(int)> orderStarted;
        std::function<void(int, const QString &)> orderStatus;
        std::function<void(const QString &)> statusMessage;
        std::function<void(qint64, bool)> turnaroundMeasured;
    };

    explicit KitchenModule(QObject *parent = nullptr);
    ~KitchenModule();

    void setScheduling(DishScheduling algorithm);
    DishScheduling scheduling() const;
    void setCallbacks(Callbacks callbacks);
    void configureWorkers(const QString &executablePath);
    int maxStoves() const;
    int tryAcquireStove();
    void releaseStove(int stoveNumber);
    int chefThreadCount() const;
    void enqueueDish(PendingDish dish);
    std::optional<PendingDish> takeNextDish(const QSet<int> &ordersAlreadyCooking);
    void enqueueOrder(int order, const QVector<OrderedDish> &dishes);
    void schedule();
    const DishList &dishes() const;
    bool markDishReady(int order, const QString &dish);
    void stopWorkers();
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
    struct ChefInfo { int order = 0; QString dish; int seconds = 0; int stoveNumber = 0; };

    static void *chefThreadMain(void *context);
    void startDish(const PendingDish &dish, int stoveNumber);
    void launchChef(int order, const QString &dish, int seconds, int stoveNumber);
    void consumeChefOutput(PosixWorkerProcess *process);
    void handleChefLine(PosixWorkerProcess *process, const QByteArray &line);
    void handleChefFailure(PosixWorkerProcess *process, const ChefInfo &info,
                           bool workerUnavailable = false);
    void finishDish(int order, const QString &dish);
    void queueCookingTask(int order, const QString &dish, int seconds);
    void publishDishes();
    bool allDishesReported(int order) const;

    DishScheduling algorithm = DishScheduling::SJF;
    Callbacks callbacks;
    QString workerExecutable;
    DishList kitchenDishes;
    QElapsedTimer clock;
    QHash<PosixWorkerProcess *, ChefInfo> chefWorkers;
    QHash<PosixWorkerProcess *, QByteArray> outputBuffers;
    QHash<int, PosixWorkerProcess *> chefByOrder;
    QHash<int, std::shared_ptr<std::atomic_bool>> cookingTaskByOrder;
    QSet<int> startedOrders;
    QSet<int> cookingOrders;
    int activeChefs = 0;
    pid_t chefProcessGroup = -1;
    bool stoppingChefWorkers = false;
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
