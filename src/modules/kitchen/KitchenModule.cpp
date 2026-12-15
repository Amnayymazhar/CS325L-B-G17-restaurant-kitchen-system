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
