#include "../src/modules/Module2-249575/KitchenModule.h"

#include <QDebug>

int main()
{
    restaurant::modules::KitchenModule kitchen;
    QSet<int> noActiveOrders;

    if (kitchen.maxStoves() != 3 || kitchen.chefThreadCount() != 3) {
        qCritical() << "Kitchen concurrency resources are incorrect"
                    << "stoves=" << kitchen.maxStoves()
                    << "chefThreads=" << kitchen.chefThreadCount();
        return 6;
    }

    kitchen.setScheduling(restaurant::modules::KitchenModule::DishScheduling::SJF);
    kitchen.enqueueDish({1, "Long dish", 30, 1});
    kitchen.enqueueDish({2, "Short dish", 5, 1});
    const auto shortest = kitchen.takeNextDish(noActiveOrders);
    if (!shortest || shortest->order != 2) {
        qCritical() << "SJF did not select the shortest queued dish";
        return 1;
    }
    const auto remainingSjf = kitchen.takeNextDish(noActiveOrders);
    if (!remainingSjf || remainingSjf->order != 1) {
        qCritical() << "SJF did not preserve the remaining queued dish";
        return 2;
    }

    kitchen.enqueueDish({3, "Already cooking", 1, 1});
    QSet<int> activeOrders;
    activeOrders.insert(3);
    if (kitchen.takeNextDish(activeOrders)) {
        qCritical() << "Kitchen selected a second dish for an active order";
        return 3;
    }
    const auto preserved = kitchen.takeNextDish(noActiveOrders);
    if (!preserved || preserved->order != 3) {
        qCritical() << "Pending dish was lost while its order was active";
        return 4;
    }

    kitchen.setScheduling(restaurant::modules::KitchenModule::DishScheduling::Priority);
    kitchen.enqueueDish({4, "Low priority", 1, 1});
    kitchen.enqueueDish({5, "High priority", 30, 5});
    const auto highestPriority = kitchen.takeNextDish(noActiveOrders);
    if (!highestPriority || highestPriority->order != 5) {
        qCritical() << "Priority scheduling did not select the highest-priority dish";
        return 5;
    }

    return 0;
}
