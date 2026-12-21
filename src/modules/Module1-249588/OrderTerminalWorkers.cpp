#include "OrderTerminalModule.h"
#include "../../services/PosixWorkerProcess.h"

#include <QObject>
#include <QProcess>
#include <utility>

namespace restaurant::modules {

void OrderTerminalModule::configureTerminalWorkers(
    QObject *owner, const QString &path,
    std::function<void(int, const QString &)> errorCallback)
{
    terminalOwner = owner;
    workerExecutable = path;
    terminalErrorCallback = std::move(errorCallback);
}

bool OrderTerminalModule::submitTerminalOrder(
    int order, int table, const QVector<OrderedDish> &dishes)
{
    if (!terminalOwner || workerExecutable.isEmpty() || dishes.isEmpty()) {
        reportTerminalError(order, "Terminal worker is not configured or order has no dishes.");
        return false;
    }

    PosixWorkerProcess *process = terminalByTable.value(table, nullptr);
    if (!process || process->state() != QProcess::Running) {
        process = new PosixWorkerProcess(terminalOwner);
        terminalByTable.insert(table, process);
        terminalProcesses.insert(process, TerminalInfo{table, {}, {}});
        QObject::connect(process, &PosixWorkerProcess::readyReadStandardOutput, terminalOwner,
            [this, process] { consumeTerminalOutput(process); });
        QObject::connect(process, &PosixWorkerProcess::finished, terminalOwner,
            [this, process](int, QProcess::ExitStatus) {
                if (!stoppingTerminals && terminalProcesses.contains(process))
                    failTerminalOrders(process, "Terminal worker exited before acknowledging its orders.");
                terminalProcesses.remove(process);
                for (auto it = terminalByTable.begin(); it != terminalByTable.end();) {
                    if (it.value() == process)
                        it = terminalByTable.erase(it);
                    else
                        ++it;
                }
                process->deleteLater();
            });
        QObject::connect(process, &PosixWorkerProcess::errorOccurred, terminalOwner,
            [this, process](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart && terminalProcesses.contains(process))
                    failTerminalOrders(process, "Terminal worker could not be started.");
            });
        terminalProcesses[process].pendingOrders.insert(order);
        if (!process->start(workerExecutable, {"terminal"})) {
            failTerminalOrders(process, "Terminal worker could not be started.");
            terminalProcesses.remove(process);
            terminalByTable.remove(table);
            process->deleteLater();
            return false;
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
        reportTerminalError(order, "Terminal worker did not accept the order on its stdin pipe.");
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
                for (const QString &encoded : field.mid(7).split(',', QString::SkipEmptyParts)) {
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
    for (int order : pending)
        reportTerminalError(order, reason);
}

void OrderTerminalModule::reportTerminalError(int order, const QString &reason)
{
    setOrderStatus(order, "Terminal error");
    releaseOrderSlot(order);
    if (terminalErrorCallback)
        terminalErrorCallback(order, reason);
}

void OrderTerminalModule::stopTerminalWorkers()
{
    stoppingTerminals = true;
    const auto processes = terminalProcesses.keys();
    for (PosixWorkerProcess *process : processes) {
        if (!process || process->state() != QProcess::Running)
            continue;
        process->writeToStandardInput("QUIT\n");
        if (!process->waitForFinished(300)) {
            process->terminate();
            if (!process->waitForFinished(300)) {
                process->kill();
                process->waitForFinished(300);
            }
        }
        process->disconnect();
        process->deleteLater();
    }
    terminalProcesses.clear();
    terminalByTable.clear();
    stoppingTerminals = false;
}

}
