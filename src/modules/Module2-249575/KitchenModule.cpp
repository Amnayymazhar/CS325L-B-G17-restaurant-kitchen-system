#include "KitchenModule.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <thread>

#include <QQueue>
#include <QMetaObject>
#include <QObject>

namespace restaurant::modules {

KitchenModule::KitchenModule()
{
	sem_init(&availableStoves, 0, 3);
	pthread_mutex_init(&stoveMutex, nullptr);
	pthread_mutex_init(&cookingQueueMutex, nullptr);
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
		if (pthread_create(&chefThreads[chefThreadsStarted], &customStackAttributes, chefThreadMain, this) == 0)
			++chefThreadsStarted;
		pthread_attr_destroy(&customStackAttributes);
	}
}

KitchenModule::~KitchenModule()
{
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
	pthread_mutex_destroy(&cookingQueueMutex);
	pthread_mutex_destroy(&stoveMutex);
	pthread_cond_destroy(&pauseChanged);
	pthread_mutex_destroy(&pauseMutex);
	sem_destroy(&availableStoves);
}

void KitchenModule::setScheduling(DishScheduling value) { algorithm = value; }
KitchenModule::DishScheduling KitchenModule::scheduling() const { return algorithm; }
int KitchenModule::maxStoves() const { return 3; }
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
int KitchenModule::chefThreadCount() const { return chefThreadsStarted; }
void KitchenModule::lockCookingQueue() { pthread_mutex_lock(&cookingQueueMutex); }
void KitchenModule::unlockCookingQueue() { pthread_mutex_unlock(&cookingQueueMutex); }

void KitchenModule::enqueueChefTask(std::function<void()> task)
{
	pthread_mutex_lock(&chefTasksMutex);
	chefTasks.enqueue(std::move(task));
	pthread_mutex_unlock(&chefTasksMutex);
	sem_post(&chefTasksAvailable);
}

void KitchenModule::enqueueCookingTask(int durationMs, std::shared_ptr<std::atomic_bool> cancelled,
                                       std::function<void()> started, std::function<void(int)> progress,
                                       std::function<void(int)> completed)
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
}

void KitchenModule::cancelCookingTask(const std::shared_ptr<std::atomic_bool> &cancelled)
{
	if (cancelled)
		cancelled->store(true);
	pthread_mutex_lock(&pauseMutex);
	pthread_cond_broadcast(&pauseChanged);
	pthread_mutex_unlock(&pauseMutex);
}

bool KitchenModule::startIpc(QObject *context,
    std::function<void(int, int, const QVector<OrderedDish> &)> orderCallback,
    std::function<void(const QString &)> errorCallback)
{
    return fifoEndpoint.start("kitchen", "/tmp/orders_fifo", "/tmp/ready_fifo",
        [context, orderCallback](const QByteArray &line) {
            const QList<QByteArray> fields = line.split('|');
            bool validOrder = false;
            bool validTable = false;
            const int order = fields.value(0).toInt(&validOrder);
            const int table = fields.value(1).toInt(&validTable);
            if (!validOrder || !validTable || fields.size() < 3)
                return false;
            QVector<OrderedDish> dishes;
            for (const QByteArray &encoded : fields.value(2).split(',')) {
                const int separator = encoded.lastIndexOf('@');
                bool validDuration = false;
                const int duration = separator >= 0
                    ? encoded.mid(separator + 1).toInt(&validDuration) : 0;
                const QString name = separator >= 0
                    ? QString::fromUtf8(encoded.left(separator)).trimmed() : QString();
                if (name.isEmpty() || !validDuration || duration <= 0)
                    return false;
                dishes.append({name, duration});
            }
            if (dishes.isEmpty())
                return false;
            return QMetaObject::invokeMethod(context, [orderCallback, order, table, dishes] {
                if (orderCallback)
                    orderCallback(order, table, dishes);
            }, Qt::QueuedConnection);
        },
        [context, errorCallback](const QByteArray &line, const QString &error) {
            const int order = line.left(line.indexOf('|')).toInt();
            const QString message = QString("Kitchen FIFO 2 write failed for order=%1: %2")
                .arg(order).arg(error);
            QMetaObject::invokeMethod(context, [errorCallback, message] {
                if (errorCallback)
                    errorCallback(message);
            }, Qt::QueuedConnection);
        });
}

void KitchenModule::stopIpc() { fifoEndpoint.stop(); }

void KitchenModule::writeDishReady(int order, const QString &dish, int cookingSeconds)
{
    fifoEndpoint.enqueueWrite(QByteArray::number(order) + "|" + dish.toUtf8() +
        "|READY|" + QByteArray::number(cookingSeconds));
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
		const auto task = module->chefTasks.isEmpty() ? std::function<void()>() : module->chefTasks.dequeue();
		pthread_mutex_unlock(&module->chefTasksMutex);
		if (task)
			task();
	}
	return nullptr;
}

}
