#include "KitchenModule.h"

#include <QMetaObject>

namespace restaurant::modules {

bool KitchenModule::startIpc(QObject *context,
    std::function<void(int, int, const QVector<OrderedDish> &)> orderCallback,
    std::function<void(const QString &)> errorCallback)
{
    return fifoEndpoint.start("kitchen", "/tmp/orders_fifo", "/tmp/ready_fifo",
        [context, orderCallback](const QByteArray &line) {
            const QList<QByteArray> fields = line.split('|');
            bool validOrder = false;
            bool validTable = false;
            const int order = fields.value(0).toInt(&validOrder);
            const int table = fields.value(1).toInt(&validTable);
            if (!validOrder || !validTable || fields.size() < 3)
                return false;
            QVector<OrderedDish> dishes;
            for (const QByteArray &encoded : fields.value(2).split(',')) {
                const int separator = encoded.lastIndexOf('@');
                bool validDuration = false;
                const int duration = separator >= 0
                    ? encoded.mid(separator + 1).toInt(&validDuration) : 0;
                const QString name = separator >= 0
                    ? QString::fromUtf8(encoded.left(separator)).trimmed() : QString();
                if (name.isEmpty() || !validDuration || duration <= 0)
                    return false;
                dishes.append({name, duration});
            }
            if (dishes.isEmpty())
                return false;
            return QMetaObject::invokeMethod(context, [orderCallback, order, table, dishes] {
                if (orderCallback)
                    orderCallback(order, table, dishes);
            }, Qt::QueuedConnection);
        },
        [context, errorCallback](const QByteArray &line, const QString &error) {
            const int order = line.left(line.indexOf('|')).toInt();
            const QString message = QString("Kitchen FIFO 2 write failed for order=%1: %2")
                .arg(order).arg(error);
            QMetaObject::invokeMethod(context, [errorCallback, message] {
                if (errorCallback)
                    errorCallback(message);
            }, Qt::QueuedConnection);
        });
}

void KitchenModule::stopIpc()
{
    fifoEndpoint.stop();
}

void KitchenModule::writeDishReady(int order, const QString &dish, int cookingSeconds)
{
    fifoEndpoint.enqueueWrite(QByteArray::number(order) + "|" + dish.toUtf8() +
        "|READY|" + QByteArray::number(cookingSeconds));
}

}
