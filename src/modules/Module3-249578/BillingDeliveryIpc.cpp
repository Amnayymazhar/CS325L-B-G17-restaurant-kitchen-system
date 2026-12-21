#include "BillingDeliveryModule.h"

#include <QList>
#include <QMetaObject>

namespace restaurant::modules {

bool BillingDeliveryModule::startIpc(QObject *context,
    std::function<void(int, const QString &, int)> readyCallback,
    std::function<void(const QString &)> errorCallback)
{
    ownsIpcEndpoints = fifoEndpoint.start("billing", "/tmp/ready_fifo", "/tmp/status_fifo",
        [context, readyCallback](const QByteArray &line) {
            const QList<QByteArray> fields = line.split('|');
            bool validOrder = false;
            bool validSeconds = false;
            const int order = fields.value(0).toInt(&validOrder);
            const int seconds = fields.value(3).toInt(&validSeconds);
            if (!validOrder || !validSeconds || fields.size() < 4 ||
                fields.value(2).compare("READY", Qt::CaseInsensitive) != 0)
                return false;
            const QString dish = QString::fromUtf8(fields.value(1));
            if (dish.isEmpty() || seconds <= 0)
                return false;
            return QMetaObject::invokeMethod(context, [readyCallback, order, dish, seconds] {
                if (readyCallback)
                    readyCallback(order, dish, seconds);
            }, Qt::QueuedConnection);
        },
        [context, errorCallback](const QByteArray &line, const QString &error) {
            const int order = line.left(line.indexOf('|')).toInt();
            const QString message = QString("Billing FIFO 3 write failed for order=%1: %2")
                .arg(order).arg(error);
            QMetaObject::invokeMethod(context, [errorCallback, message] {
                if (errorCallback)
                    errorCallback(message);
            }, Qt::QueuedConnection);
        });
    return ownsIpcEndpoints;
}

void BillingDeliveryModule::stopIpc()
{
    fifoEndpoint.stop();
    ownsIpcEndpoints = false;
}

void BillingDeliveryModule::writeDeliveryStatus(int order)
{
    fifoEndpoint.enqueueWrite(QByteArray::number(order) + "|PAID|DELIVERED");
}

}
