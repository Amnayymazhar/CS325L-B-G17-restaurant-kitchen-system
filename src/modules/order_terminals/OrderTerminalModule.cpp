#include "OrderTerminalModule.h"

#include <QMetaObject>
#include <QObject>
#include <QProcess>
#include <chrono>
#include <thread>
namespace restaurant::modules {

OrderTerminalModule::OrderTerminalModule()
{
    sem_init(&waitingOrderSlots, 0, 10);
    pthread_mutex_init(&orderQueueMutex, nullptr);
    sem_init(&dispatchAvailable, 0, 0);
}

OrderTerminalModule::~OrderTerminalModule()
{
    stopTerminalWorkers();
    stopIpc();
    sem_destroy(&dispatchAvailable);
    pthread_mutex_destroy(&orderQueueMutex);
    sem_destroy(&waitingOrderSlots);
}

void OrderTerminalModule::configureTerminalWorkers(
    QObject *owner, const QString &path,
    std::function<void(int, const QString &)> errorCallback)
{
    terminalOwner = owner;
    workerExecutable = path;
    terminalErrorCallback = std::move(errorCallback);
}

terminalProcesses[process].pendingOrders.insert(order);
    QStringList encodedDishes;
    for (const OrderedDish &dish : dishes)
        encodedDishes.append(QString("%1@%2").arg(dish.name).arg(dish.cookSeconds));
    const QByteArray command = QString("order=%1|table=%2|dishes=%3\n")
        .arg(order).arg(table).arg(encodedDishes.join(',')).toUtf8();
    if (!process->writeToStandardInput(command)) {
        terminalProcesses[process].pendingOrders.remove(order);
        if (terminalErrorCallback)
            terminalErrorCallback(order, "Terminal worker did not accept the order on its stdin pipe.");
        return false;
    }
    return true;
}

void OrderTerminalModule::consumeTerminalOutput(PosixWorkerProcess *process)
{
    if (!terminalProcesses.contains(process))
        return;
    TerminalInfo &info = terminalProcesses[process];
    info.outputBuffer += process->readAllStandardOutput();
    int newline = -1;
    while ((newline = info.outputBuffer.indexOf('\n')) >= 0) {
        const QByteArray line = info.outputBuffer.left(newline).trimmed();
        info.outputBuffer.remove(0, newline + 1);
        if (!line.startsWith("ORDER|"))
            continue;

        int order = 0;
        int table = info.table;
        QVector<OrderedDish> dishes;
        const QStringList fields = QString::fromUtf8(line).split('|');
        for (const QString &field : fields) {
            if (field.startsWith("order="))
                order = field.mid(6).toInt();
            else if (field.startsWith("table="))
                table = field.mid(6).toInt();
            else if (field.startsWith("dishes=")) {
                for (const QString &encoded : field.mid(7).split(',', Qt::SkipEmptyParts)) {
                    const int separator = encoded.lastIndexOf('@');
                    bool validDuration = false;
                    const int duration = separator >= 0
                        ? encoded.mid(separator + 1).toInt(&validDuration) : 0;
                    const QString name = separator >= 0 ? encoded.left(separator).trimmed() : QString();
                    if (!name.isEmpty() && validDuration && duration > 0)
                        dishes.append({name, duration});
                }
            }
        }
        if (order <= 0 || dishes.isEmpty() || !info.pendingOrders.remove(order)) {
            failTerminalOrders(process, "Terminal worker returned a malformed or unrequested order.");
            continue;
        }
        writeOrder(order, table, dishes);
    }
}
terminalProcesses[process].pendingOrders.insert(order);
    QStringList encodedDishes;
    for (const OrderedDish &dish : dishes)
        encodedDishes.append(QString("%1@%2").arg(dish.name).arg(dish.cookSeconds));
    const QByteArray command = QString("order=%1|table=%2|dishes=%3\n")
        .arg(order).arg(table).arg(encodedDishes.join(',')).toUtf8();
    if (!process->writeToStandardInput(command)) {
        terminalProcesses[process].pendingOrders.remove(order);
        if (terminalErrorCallback)
            terminalErrorCallback(order, "Terminal worker did not accept the order on its stdin pipe.");
        return false;
    }
    return true;
}

void OrderTerminalModule::consumeTerminalOutput(PosixWorkerProcess *process)
{
    if (!terminalProcesses.contains(process))
        return;
    TerminalInfo &info = terminalProcesses[process];
    info.outputBuffer += process->readAllStandardOutput();
    int newline = -1;
    while ((newline = info.outputBuffer.indexOf('\n')) >= 0) {
        const QByteArray line = info.outputBuffer.left(newline).trimmed();
        info.outputBuffer.remove(0, newline + 1);
        if (!line.startsWith("ORDER|"))
            continue;

        int order = 0;
        int table = info.table;
        QVector<OrderedDish> dishes;
        const QStringList fields = QString::fromUtf8(line).split('|');
        for (const QString &field : fields) {
            if (field.startsWith("order="))
                order = field.mid(6).toInt();
            else if (field.startsWith("table="))
                table = field.mid(6).toInt();
            else if (field.startsWith("dishes=")) {
                for (const QString &encoded : field.mid(7).split(',', Qt::SkipEmptyParts)) {
                    const int separator = encoded.lastIndexOf('@');
                    bool validDuration = false;
                    const int duration = separator >= 0
                        ? encoded.mid(separator + 1).toInt(&validDuration) : 0;
                    const QString name = separator >= 0 ? encoded.left(separator).trimmed() : QString();
                    if (!name.isEmpty() && validDuration && duration > 0)
                        dishes.append({name, duration});
                }
            }
        }
        if (order <= 0 || dishes.isEmpty() || !info.pendingOrders.remove(order)) {
            failTerminalOrders(process, "Terminal worker returned a malformed or unrequested order.");
            continue;
        }
        writeOrder(order, table, dishes);
    }
}

void OrderTerminalModule::failTerminalOrders(PosixWorkerProcess *process, const QString &reason)
{
    auto it = terminalProcesses.find(process);
    if (it == terminalProcesses.end())
        return;
    const QSet<int> pending = it->pendingOrders;
    it->pendingOrders.clear();
    if (terminalErrorCallback) {
        for (int order : pending)
            terminalErrorCallback(order, reason);
    }
}