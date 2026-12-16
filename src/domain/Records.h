#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QPointF>
#include <QMetaType>
#include <optional>

struct OrderRecord {
    int number = 0;
    int table = 0;
    QStringList dishes;
    QString status;
    int readyDishes = 0;
    qint64 waitingMs = 0;
    qint64 completedMs = 0;
};

struct OrderedDish {
    QString name;
    int cookSeconds = 0;
};

struct DishRecord {
    int order = 0;
    QString name;
    QString status = "Queued";
    int progress = 0;
    qint64 processId = 0;
    qint64 queuedAtMs = 0;
    qint64 turnaroundMs = 0;
    qint64 cookDurationMs = 0;
    int priority = 1;
    int stoveNumber = 0;
    QString schedulingPolicy;
    qint64 cookingStartedAtMs = -1;
    qint64 actualCookMs = 0;
};

struct BillRecord {
    int order = 0;
    double total = 0.0;
    QString status = "Waiting for rider";
    int progress = 0;
    bool paid = false;
    int fragmentationBytes = 0;
    int requestedBytes = 0;
};

using OrderList = QVector<OrderRecord>;
using DishList = QVector<DishRecord>;
using BillList = QVector<BillRecord>;

namespace restaurant::domain {

struct MenuItem {
    QString name;
    QStringList aliases;
    double price = 0.0;
    int cookSeconds = 1;
    int priority = 1;
    QString category;
};

inline const QVector<MenuItem> &menuCatalog()
{
    static const QVector<MenuItem> items {
        {"Margherita Pizza", {}, 12.50, 30, 2, "Pizza"},
        {"Pepperoni Pizza", {}, 14.50, 35, 2, "Pizza"},
        {"Veggie Pizza", {}, 13.50, 28, 2, "Pizza"},
        {"Chicken Pizza", {}, 15.50, 32, 2, "Pizza"},
        {"Cheese Pizza", {}, 12.50, 27, 2, "Pizza"},
        {"Pasta Carbonara", {"Carbonara Pasta"}, 11.50, 20, 1, "Pasta"},
        {"Tomato Pasta", {"Pasta"}, 10.50, 18, 1, "Pasta"},
        {"Chicken Burger", {}, 9.50, 15, 1, "Burgers"},
        {"Cheese Burger", {}, 8.50, 12, 1, "Burgers"},
        {"French Fries", {"Fries"}, 4.50, 8, 1, "Sides"},
        {"Garden Salad", {"Salad"}, 7.50, 5, 1, "Starters"},
        {"Greek Salad", {}, 7.50, 5, 1, "Starters"},
        {"Tomato Soup", {"Soup"}, 6.50, 10, 1, "Starters"},
        {"Fresh Lemonade", {"Lemonade"}, 4.00, 4, 1, "Drinks"},
        {"Mushroom Risotto", {}, 13.50, 25, 1, "Mains"}
    };
    return items;
}

inline const MenuItem *findMenuItem(const QString &dishName)
{
    const QString normalized = dishName.trimmed();
    for (const MenuItem &item : menuCatalog()) {
        if (item.name.compare(normalized, Qt::CaseInsensitive) == 0)
            return &item;
        for (const QString &alias : item.aliases) {
            if (alias.compare(normalized, Qt::CaseInsensitive) == 0)
                return &item;
        }
    }
    return nullptr;
}

inline std::optional<double> menuPrice(const QString &dishName)
{
    const MenuItem *item = findMenuItem(dishName);
    if (!item)
        return std::nullopt;
    return item->price;
}

inline bool menuTotal(const QStringList &dishes, double *total)
{
    double subtotal = 0.0;
    for (const QString &dish : dishes) {
        const auto price = menuPrice(dish);
        if (!price)
            return false;
        subtotal += *price;
    }
    if (total)
        *total = qRound64(subtotal * 1.10 * 100.0) / 100.0;
    return true;
}

}

struct ExperimentLine {
    QString name;
    QVector<QPointF> points;
};

struct ExperimentSnapshot {
    ExperimentLine fcfsWaiting;
    ExperimentLine roundRobinWaiting;
    ExperimentLine sjfTurnaround;
    ExperimentLine priorityTurnaround;
    ExperimentLine firstFitWaste;
    ExperimentLine bestFitWaste;
    ExperimentLine pauseCompletion;
};

Q_DECLARE_METATYPE(ExperimentSnapshot)