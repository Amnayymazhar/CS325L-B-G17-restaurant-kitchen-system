#include "KitchenModule.h"

#include <algorithm>
#include <QList>
#include <utility>

namespace restaurant::modules {

void KitchenModule::enqueueDish(PendingDish dish)
{
    pthread_mutex_lock(&waitingDishesMutex);
    waitingDishes.enqueue(std::move(dish));
    pthread_mutex_unlock(&waitingDishesMutex);
}

std::optional<KitchenModule::PendingDish> KitchenModule::takeNextDish(
    const QSet<int> &ordersAlreadyCooking)
{
    pthread_mutex_lock(&waitingDishesMutex);
    QList<PendingDish> pending;
    while (!waitingDishes.isEmpty())
        pending.append(waitingDishes.dequeue());

    std::stable_sort(pending.begin(), pending.end(), [this](const PendingDish &a,
                                                             const PendingDish &b) {
        if (algorithm == DishScheduling::Priority && a.priority != b.priority)
            return a.priority > b.priority;
        if (a.seconds != b.seconds)
            return a.seconds < b.seconds;
        if (a.order != b.order)
            return a.order < b.order;
        return a.name < b.name;
    });

    int selected = -1;
    for (int i = 0; i < pending.size(); ++i) {
        if (!ordersAlreadyCooking.contains(pending[i].order)) {
            selected = i;
            break;
        }
    }

    if (selected < 0) {
        while (!pending.isEmpty())
            waitingDishes.enqueue(pending.takeFirst());
        pthread_mutex_unlock(&waitingDishesMutex);
        return std::nullopt;
    }

    const PendingDish nextDish = pending.takeAt(selected);
    while (!pending.isEmpty())
        waitingDishes.enqueue(pending.takeFirst());
    pthread_mutex_unlock(&waitingDishesMutex);
    return nextDish;
}

}
