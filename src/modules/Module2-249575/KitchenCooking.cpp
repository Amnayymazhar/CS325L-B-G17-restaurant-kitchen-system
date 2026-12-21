#include "KitchenModule.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <utility>
#include <csignal>
#include <unistd.h>

namespace restaurant::modules {

void KitchenModule::enqueueCookingTask(int durationMs,
    std::shared_ptr<std::atomic_bool> cancelled, std::function<void()> started,
    std::function<void(int)> progress, std::function<void(int)> completed)
{
    enqueueChefTask([this, durationMs = std::max(1, durationMs),
                     cancelled = std::move(cancelled), started = std::move(started),
                     progress = std::move(progress), completed = std::move(completed)] {
        if (cancelled->load() || stoppingThreads)
            return;
        if (started)
            started();
        int activeMs = 0;
        int lastProgress = -1;
        while (activeMs < durationMs && !cancelled->load()) {
            pthread_mutex_lock(&pauseMutex);
            while (paused && !stoppingThreads && !cancelled->load())
                pthread_cond_wait(&pauseChanged, &pauseMutex);
            const bool stopping = stoppingThreads || cancelled->load();
            if (stopping) {
                pthread_mutex_unlock(&pauseMutex);
                return;
            }

            timespec deadline {};
            clock_gettime(CLOCK_REALTIME, &deadline);
            deadline.tv_nsec += 10000000;
            if (deadline.tv_nsec >= 1000000000) {
                ++deadline.tv_sec;
                deadline.tv_nsec -= 1000000000;
            }
            const auto intervalStarted = std::chrono::steady_clock::now();
            pthread_cond_timedwait(&pauseChanged, &pauseMutex, &deadline);
            const auto intervalEnded = std::chrono::steady_clock::now();
            const bool intervalWasActive = !paused && !stoppingThreads;
            pthread_mutex_unlock(&pauseMutex);

            if (intervalWasActive) {
                activeMs += static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    intervalEnded - intervalStarted).count());
            }
            const int percent = std::min(100, activeMs * 100 / durationMs);
            if (percent != lastProgress) {
                lastProgress = percent;
                if (progress)
                    progress(percent);
            }
        }
        if (completed && !cancelled->load())
            completed(activeMs);
    });
}

void KitchenModule::setPaused(bool value)
{
    pthread_mutex_lock(&pauseMutex);
    paused = value;
    pthread_cond_broadcast(&pauseChanged);
    pthread_mutex_unlock(&pauseMutex);
    if (chefProcessGroup > 0)
        ::killpg(chefProcessGroup, value ? SIGSTOP : SIGCONT);
    if (!value)
        schedule();
}

void KitchenModule::cancelCookingTask(const std::shared_ptr<std::atomic_bool> &cancelled)
{
    if (cancelled)
        cancelled->store(true);
    pthread_mutex_lock(&pauseMutex);
    pthread_cond_broadcast(&pauseChanged);
    pthread_mutex_unlock(&pauseMutex);
}

void *KitchenModule::chefThreadMain(void *context)
{
    auto *module = static_cast<KitchenModule *>(context);
    for (;;) {
        while (sem_wait(&module->chefTasksAvailable) != 0 && errno == EINTR) {}
        pthread_mutex_lock(&module->chefTasksMutex);
        if (module->stoppingThreads && module->chefTasks.isEmpty()) {
            pthread_mutex_unlock(&module->chefTasksMutex);
            break;
        }
        const auto task = module->chefTasks.isEmpty()
            ? std::function<void()>() : module->chefTasks.dequeue();
        pthread_mutex_unlock(&module->chefTasksMutex);
        if (task)
            task();
    }
    return nullptr;
}

}
