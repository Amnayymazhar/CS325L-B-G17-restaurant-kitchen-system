#include "../src/services/RestaurantController.h"

#include <QCoreApplication>
#include <QDebug>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <QVector>

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    RestaurantController controller;
    const QVector<int> expectedDishCounts {1, 1, 1, 1, 1, 1, 1};
    const QStringList smokeOrders {
        "Margherita Pizza",
        "Chicken Burger",
        "French Fries",
        "Fresh Lemonade",
        "Garden Salad",
        "Tomato Soup",
        "Mushroom Risotto"
    };
    const QVector<int> expectedCookSeconds {30, 15, 8, 4, 5, 10, 25};
    QVector<double> expectedTotals(expectedDishCounts.size(), 0.0);
    for (int order = 0; order < smokeOrders.size(); ++order) {
        restaurant::domain::menuTotal(smokeOrders[order].split(',', QString::SkipEmptyParts),
                                     &expectedTotals[order]);
    }
    QVector<bool> allDishesSeenReady(expectedDishCounts.size() + 1, false);
    QVector<QSet<qint64>> chefPidsByOrder(expectedDishCounts.size() + 1);
    QVector<qint64> measuredCookMs(expectedCookSeconds.size() + 1, -1);
    QHash<QString, QString> previousDishStatus;
    QHash<QString, int> cookingStartsByDish;
    QSet<int> deliveredOrders;
    OrderList latestOrders;
    DishList latestDishes;
    BillList latestBills;
    bool resultsValid = true;
    bool quitScheduled = false;
    bool kitchenPaused = false;
    bool invalidOrderRejected = false;
    bool dishFinishedWhilePaused = false;
    int maximumConcurrentCooks = 0;
    bool stoveAssignmentsValid = true;
    bool cookingDurationsValid = true;

    QObject::connect(&controller, &RestaurantController::ordersChanged, &application,
        [&](const OrderList &orders) { latestOrders = orders; });
    QObject::connect(&controller, &RestaurantController::orderRejected, &application,
        [&](const QString &) { invalidOrderRejected = true; });
    QObject::connect(&controller, &RestaurantController::kitchenChanged, &application,
        [&](const DishList &dishes) {
            latestDishes = dishes;
            if (kitchenPaused) {
                for (const DishRecord &dish : dishes)
                    dishFinishedWhilePaused = dishFinishedWhilePaused || dish.status == "Ready";
            }
            QVector<int> counts(expectedDishCounts.size() + 1, 0);
            QVector<bool> ready(expectedDishCounts.size() + 1, true);
            QSet<int> activeStoves;
            int activeCooks = 0;
            for (const DishRecord &dish : dishes) {
                if (dish.order < 1 || dish.order > expectedDishCounts.size())
                    continue;
                ++counts[dish.order];
                ready[dish.order] = ready[dish.order] && dish.status == "Ready";
                const QString dishKey = QString("%1|%2").arg(dish.order).arg(dish.name);
                if (dish.status == "Cooking" && previousDishStatus.value(dishKey) != "Cooking")
                    ++cookingStartsByDish[dishKey];
                previousDishStatus.insert(dishKey, dish.status);
                if (dish.processId > 0)
                    chefPidsByOrder[dish.order].insert(dish.processId);
                if (dish.status == "Cooking" || dish.status == "Starting chef") {
                    if (dish.stoveNumber <= 0 || activeStoves.contains(dish.stoveNumber))
                        stoveAssignmentsValid = false;
                    else
                        activeStoves.insert(dish.stoveNumber);
                    if (dish.stoveNumber > 0)
                        ++activeCooks;
                }
                if (dish.order >= 1 && dish.order <= expectedCookSeconds.size() &&
                    dish.status == "Ready") {
                    measuredCookMs[dish.order] = dish.actualCookMs;
                    const qint64 expectedMs =
                        static_cast<qint64>(expectedCookSeconds[dish.order - 1]) * 1000;
                    cookingDurationsValid = cookingDurationsValid &&
                        qAbs(dish.actualCookMs - expectedMs) <= 1200;
                }
            }
            maximumConcurrentCooks = qMax(maximumConcurrentCooks, activeCooks);
            stoveAssignmentsValid = stoveAssignmentsValid && activeStoves.size() <= 3;
            for (int order = 1; order <= expectedDishCounts.size(); ++order) {
                if (counts[order] == expectedDishCounts[order - 1] && ready[order])
                    allDishesSeenReady[order] = true;
            }
        });

    QObject::connect(&controller, &RestaurantController::billsChanged, &application,
        [&](const BillList &bills, double) {
            latestBills = bills;
            for (const BillRecord &bill : bills) {
                if (bill.order < 1 || bill.order > expectedDishCounts.size())
                    continue;
                const int order = bill.order;
                const double expectedTotal = expectedTotals[order - 1];
                if (!qFuzzyCompare(bill.total, expectedTotal))
                    resultsValid = false;
                if (bill.paid && bill.status == "Delivered") {
                    deliveredOrders.insert(order);
                    if (!allDishesSeenReady[order])
                        resultsValid = false;
                }
            }
            if (deliveredOrders.size() == expectedDishCounts.size() && !quitScheduled) {
                quitScheduled = true;
                QTimer::singleShot(300, &application, [&application] { application.quit(); });
            }
        });

    QTimer::singleShot(0, &controller, [&controller, &smokeOrders, &kitchenPaused] {
        controller.placeOrder(1, "Not a menu item", 1);
        for (int i = 0; i < smokeOrders.size(); ++i)
            controller.placeOrder((i % 3) + 1, smokeOrders[i], 1);
        QTimer::singleShot(100, &controller, [&controller, &kitchenPaused] {
            kitchenPaused = true;
            controller.setKitchenPaused(true);
        });
        QTimer::singleShot(1300, &controller, [&controller, &kitchenPaused] {
            kitchenPaused = false;
            controller.setKitchenPaused(false);
        });
    });
    QTimer::singleShot(300000, &application, [&application, &controller, &latestDishes, &latestBills] {
        qWarning() << "Integration timeout; active orders:" << controller.activeOrderCount();
        for (const DishRecord &dish : latestDishes)
            qWarning() << "dish" << dish.order << dish.name << dish.status << dish.progress << dish.processId;
        for (const BillRecord &bill : latestBills)
            qWarning() << "bill" << bill.order << bill.status << bill.progress;
        application.exit(2);
    });

    const int result = application.exec();
    bool everyOrderCooked = true;
    bool noDishCookedTwice = true;
    bool everyOrderGotASeparateChef = true;
    QSet<qint64> allChefPids;
    for (int order = 1; order <= expectedDishCounts.size(); ++order) {
        everyOrderCooked = everyOrderCooked && allDishesSeenReady[order];
        const QString dishKey = QString("%1|%2").arg(order).arg(smokeOrders[order - 1]);
        noDishCookedTwice = noDishCookedTwice && cookingStartsByDish.value(dishKey) == 1;
    }
    for (int order = 1; order <= expectedDishCounts.size(); ++order) {
        if (chefPidsByOrder[order].isEmpty())
            everyOrderGotASeparateChef = false;
        qWarning() << "order" << order << "chefPids" << chefPidsByOrder[order];
        for (qint64 pid : chefPidsByOrder[order]) {
            if (allChefPids.contains(pid))
                everyOrderGotASeparateChef = false;
            allChefPids.insert(pid);
        }
    }
    QVector<bool> orderRecordsDelivered(expectedDishCounts.size() + 1, false);
    for (const OrderRecord &order : latestOrders) {
        if (order.number < 1 || order.number > expectedDishCounts.size())
            continue;
        const int expectedDishCount = expectedDishCounts[order.number - 1];
        orderRecordsDelivered[order.number] = order.status == "Delivered" &&
            order.dishes.size() == expectedDishCount &&
            order.readyDishes == expectedDishCount && order.completedMs > 0;
    }
    bool everyOrderRecordDelivered = latestOrders.size() == expectedDishCounts.size();
    for (int order = 1; order <= expectedDishCounts.size(); ++order)
        everyOrderRecordDelivered = everyOrderRecordDelivered && orderRecordsDelivered[order];

    qWarning().noquote()
        << "smoke result"
        << "everyDishReady=" << everyOrderCooked
        << "noDishCookedTwice=" << noDishCookedTwice
        << "delivered=" << deliveredOrders.size()
        << "orderRecordsDelivered=" << everyOrderRecordDelivered
        << "invalidOrderRejected=" << invalidOrderRejected
        << "validBills=" << resultsValid
        << "cookingDurations=" << cookingDurationsValid
        << "maxConcurrentCooks=" << maximumConcurrentCooks
        << "stoveAssignments=" << stoveAssignmentsValid
        << "pizzaCookMs=" << measuredCookMs[1]
        << "burgerCookMs=" << measuredCookMs[2]
        << "friesCookMs=" << measuredCookMs[3]
        << "dishFinishedWhilePaused=" << dishFinishedWhilePaused
        << "separateChefs=" << everyOrderGotASeparateChef;
    return result == 0 && resultsValid && everyOrderCooked && noDishCookedTwice &&
        cookingDurationsValid &&
        maximumConcurrentCooks >= 2 && maximumConcurrentCooks <= 2 && stoveAssignmentsValid &&
        !dishFinishedWhilePaused && everyOrderGotASeparateChef &&
        everyOrderRecordDelivered &&
        invalidOrderRejected &&
        deliveredOrders.size() == expectedDishCounts.size() ? 0 : 1;
}
