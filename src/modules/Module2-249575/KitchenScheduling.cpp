#include "KitchenModule.h"

#include <algorithm>
#include <QList>
#include <utility>

namespace restaurant::modules {

namespace {
constexpr int kMaxActiveChefs = 2;
}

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

void KitchenModule::enqueueOrder(int order, const QVector<OrderedDish> &orderedDishes)
{
    for (const OrderedDish &orderedDish : orderedDishes) {
        const restaurant::domain::MenuItem *menuItem =
            restaurant::domain::findMenuItem(orderedDish.name);
        const int priority = menuItem ? menuItem->priority : 1;
        DishRecord record {order, orderedDish.name, "Queued", 0, 0};
        record.queuedAtMs = clock.elapsed();
        record.cookDurationMs =
            static_cast<qint64>(orderedDish.cookSeconds) * 1000;
        record.priority = priority;
        kitchenDishes.append(record);
        enqueueDish({order, orderedDish.name, orderedDish.cookSeconds, priority});
    }
    publishDishes();
    schedule();
}

void KitchenModule::schedule()
{
    if (paused || stoppingChefWorkers)
        return;

    while (activeChefs < kMaxActiveChefs) {
        const auto nextDish = takeNextDish(cookingOrders);
        if (!nextDish)
            return;
        const int stoveNumber = tryAcquireStove();
        if (stoveNumber == 0) {
            enqueueDish(*nextDish);
            return;
        }
        startDish(*nextDish, stoveNumber);
    }
}

const DishList &KitchenModule::dishes() const
{
    return kitchenDishes;
}

bool KitchenModule::markDishReady(int order, const QString &name)
{
    for (DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.name == name &&
            dish.status == "Awaiting FIFO 2") {
            dish.status = "Ready";
            dish.progress = 100;
            publishDishes();
            return true;
        }
    }
    return false;
}

void KitchenModule::publishDishes()
{
    if (callbacks.dishesChanged)
        callbacks.dishesChanged(kitchenDishes);
}

bool KitchenModule::allDishesReported(int order) const
{
    for (const DishRecord &dish : kitchenDishes) {
        if (dish.order == order && dish.status != "Awaiting FIFO 2" &&
            dish.status != "Ready" && dish.status != "Cooking failed")
            return false;
    }
    return true;
}

}
