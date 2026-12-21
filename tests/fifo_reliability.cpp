#include "../src/services/FifoEndpoint.h"

#include <QElapsedTimer>
#include <QDebug>
#include <QVector>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
struct OwnedFifo {
    QByteArray path;
    dev_t device = 0;
    ino_t inode = 0;
    bool created = false;
};

bool ensureFifo(OwnedFifo *fifo)
{
    if (::mkfifo(fifo->path.constData(), 0600) == 0) {
        fifo->created = true;
    } else if (errno != EEXIST) {
        return false;
    }
    struct stat status {};
    if (::lstat(fifo->path.constData(), &status) != 0 || !S_ISFIFO(status.st_mode))
        return false;
    fifo->device = status.st_dev;
    fifo->inode = status.st_ino;
    return true;
}

void removeOwnedFifo(const OwnedFifo &fifo)
{
    if (!fifo.created)
        return;
    struct stat status {};
    if (::lstat(fifo.path.constData(), &status) == 0 && S_ISFIFO(status.st_mode) &&
        status.st_dev == fifo.device && status.st_ino == fifo.inode)
        ::unlink(fifo.path.constData());
}
}

int main()
{
    QVector<OwnedFifo> fifos {
        {"/tmp/orders_fifo"},
        {"/tmp/ready_fifo"},
        {"/tmp/status_fifo"}
    };
    for (OwnedFifo &fifo : fifos) {
        if (!ensureFifo(&fifo)) {
            for (const OwnedFifo &created : fifos)
                removeOwnedFifo(created);
            return 2;
        }
    }

    std::atomic_int receivedData {0};
    std::atomic_int errors {0};
    const auto onError = [&errors](const QByteArray &, const QString &) {
        ++errors;
    };
    const auto ignoreMessage = [](const QByteArray &) { return true; };

    FifoEndpoint orders;
    FifoEndpoint kitchen;
    FifoEndpoint billing;
    const bool ordersStarted = orders.start("orders", "/tmp/status_fifo", "/tmp/orders_fifo",
        ignoreMessage, onError, FifoEndpoint::WriterThreadMode::Detached);
    const QString messageId = orders.enqueueWrite("701|3|Fries@8");
    std::this_thread::sleep_for(std::chrono::milliseconds(900));
    const bool retainedWhileReceiverStopped =
        orders.pendingCount() == 1 && receivedData == 0;
    const bool kitchenStarted = kitchen.start("kitchen", "/tmp/orders_fifo", "/tmp/ready_fifo",
        [&receivedData](const QByteArray &payload) {
            if (payload == "701|3|Fries@8" || payload == "702|3|Fries@8")
                ++receivedData;
            else
                return false;
            return true;
        }, onError);

    std::this_thread::sleep_for(std::chrono::milliseconds(900));
    const bool deliveredAfterReceiverRecovery =
        receivedData == 1 && orders.pendingCount() == 1;
    const bool billingStarted = billing.start("billing", "/tmp/ready_fifo", "/tmp/status_fifo",
        ignoreMessage, onError);

    QElapsedTimer wait;
    wait.start();
    while (orders.pendingCount() != 0 && wait.elapsed() < 10000)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(400));

    const bool acknowledged = !messageId.isEmpty() && orders.pendingCount() == 0;
    const bool deliveredExactlyOnce = receivedData == 1;
    billing.stop();
    orders.enqueueWrite("702|3|Fries@8");
    QElapsedTimer secondDeliveryWait;
    secondDeliveryWait.start();
    while (receivedData != 2 && secondDeliveryWait.elapsed() < 3000)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const bool unacknowledgedWasRetained = orders.pendingCount() == 1;
    orders.stop();
    const bool explicitFailureReported = errors == 1;
    kitchen.stop();

    for (const OwnedFifo &fifo : fifos)
        removeOwnedFifo(fifo);

    qInfo() << "FIFO retry result"
            << "receiverRecovery=" << (retainedWhileReceiverStopped &&
                                         deliveredAfterReceiverRecovery)
            << "acknowledged=" << acknowledged
            << "duplicateSuppression=" << deliveredExactlyOnce
            << "unacknowledgedRetained=" << unacknowledgedWasRetained
            << "explicitFailure=" << explicitFailureReported;
    return ordersStarted && kitchenStarted && billingStarted && retainedWhileReceiverStopped &&
        deliveredAfterReceiverRecovery &&
        acknowledged && deliveredExactlyOnce && unacknowledgedWasRetained &&
        explicitFailureReported && receivedData == 2 ? 0 : 1;
}
