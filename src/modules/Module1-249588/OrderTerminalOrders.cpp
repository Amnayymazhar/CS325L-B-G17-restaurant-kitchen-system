#include "OrderTerminalModule.h"

namespace restaurant::modules {

namespace {

QStringList parseDishes(const QString &text)
{
    QStringList dishes;
    for (QString dish : text.split(',', QString::SkipEmptyParts)) {
        dish = dish.trimmed();
        dish.replace('|', ' ');
        dish.replace('\n', ' ');
        if (!dish.isEmpty())
            dishes.append(dish.left(40));
        if (dishes.size() == 12)
            break;
    }
    return dishes;
}

}

OrderTerminalModule::OrderSubmission OrderTerminalModule::createOrder(
    int table, const QString &dishText, int deliverySeconds, bool ipcAvailable,
    qint64 acceptedAtMs)
{
    OrderSubmission submission;
    if (!ipcAvailable) {
        submission.error = "Restaurant IPC is unavailable; this instance cannot accept orders.";
        return submission;
    }

    const QStringList dishNames = parseDishes(dishText);
    if (dishNames.isEmpty()) {
        submission.error = "Enter at least one dish, separated by commas.";
        return submission;
    }
    if (!restaurant::domain::menuTotal(dishNames, nullptr)) {
        submission.error = "One or more dishes are not in the restaurant menu.";
        return submission;
    }

    submission.dishes.reserve(dishNames.size());
    for (const QString &name : dishNames) {
        const restaurant::domain::MenuItem *item = restaurant::domain::findMenuItem(name);
        if (!item) {
            submission.dishes.clear();
            submission.error = "One or more dishes are not in the restaurant menu.";
            return submission;
        }
        submission.dishes.append({item->name, item->cookSeconds});
    }

    if (!tryReserveOrder()) {
        submission.dishes.clear();
        submission.error =
            "The terminal queue is full (10 orders awaiting Kitchen acceptance). "
            "Try again when an order reaches the Kitchen.";
        return submission;
    }

    submission.accepted = true;
    submission.number = nextOrderNumber++;
    OrderRecord order;
    order.number = submission.number;
    order.table = table;
    order.dishes = dishNames;
    order.status = "Sending from terminal";
    records.append(order);
    orderAcceptedAtMs.insert(submission.number, acceptedAtMs);
    deliverySecondsByOrder.insert(submission.number, deliverySeconds);
    heldOrderSlots.insert(submission.number);
    return submission;
}

int OrderTerminalModule::activeOrderCount() const
{
    int count = 0;
    for (const OrderRecord &order : records) {
        if (order.status != "Delivered" && order.status != "Terminal error" &&
            order.status != "Kitchen error" && order.status != "Delivery failed" &&
            order.status != "Billing failed")
            ++count;
    }
    return count;
}

OrderList OrderTerminalModule::orderRecords() const
{
    return records;
}

std::optional<OrderRecord> OrderTerminalModule::orderRecord(int number) const
{
    for (const OrderRecord &order : records) {
        if (order.number == number)
            return order;
    }
    return std::nullopt;
}

std::optional<qint64> OrderTerminalModule::acceptedAtMilliseconds(int number) const
{
    const auto it = orderAcceptedAtMs.constFind(number);
    if (it == orderAcceptedAtMs.cend())
        return std::nullopt;
    return it.value();
}

int OrderTerminalModule::deliveryDurationSeconds(int number) const
{
    return deliverySecondsByOrder.value(number, 4);
}

bool OrderTerminalModule::setOrderStatus(int number, const QString &status)
{
    for (OrderRecord &order : records) {
        if (order.number == number) {
            order.status = status;
            return true;
        }
    }
    return false;
}

bool OrderTerminalModule::markCookingStarted(int number, qint64 startedAtMs)
{
    const auto acceptedAt = acceptedAtMilliseconds(number);
    if (!acceptedAt)
        return false;
    for (OrderRecord &order : records) {
        if (order.number == number) {
            order.waitingMs = qMax<qint64>(0, startedAtMs - *acceptedAt);
            return true;
        }
    }
    return false;
}

std::optional<qint64> OrderTerminalModule::acceptKitchenOrder(
    int number, int table, const QVector<OrderedDish> &dishes)
{
    if (dishes.isEmpty())
        return std::nullopt;
    for (OrderRecord &order : records) {
        if (order.number != number)
            continue;

        order.table = table;
        order.dishes.clear();
        for (const OrderedDish &dish : dishes)
            order.dishes.append(dish.name);
        order.waitingMs = takeWaitingMilliseconds(number);
        order.status = "Sent to kitchen";
        releaseOrderSlot(number);
        return order.waitingMs;
    }
    return std::nullopt;
}

bool OrderTerminalModule::markDishReady(int number)
{
    for (OrderRecord &order : records) {
        if (order.number == number) {
            ++order.readyDishes;
            return true;
        }
    }
    return false;
}

std::optional<qint64> OrderTerminalModule::completeOrder(int number, qint64 completedAtMs)
{
    for (OrderRecord &order : records) {
        if (order.number != number)
            continue;
        const auto acceptedAt = acceptedAtMilliseconds(number);
        order.completedMs = acceptedAt
            ? qMax<qint64>(0, completedAtMs - *acceptedAt) : 0;
        order.status = "Delivered";
        releaseOrderSlot(number);
        return order.completedMs;
    }
    releaseOrderSlot(number);
    return std::nullopt;
}

void OrderTerminalModule::releaseOrderSlot(int number)
{
    if (heldOrderSlots.remove(number) > 0)
        releaseOrder();
}

}
