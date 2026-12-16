#include "RestaurantController.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QMap>
#include <QRegularExpression>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr int kMaxActiveOrders = 10;
constexpr int kMaxChefs = 2;
constexpr int kMaxRiders = 2;
constexpr int kMillisecondsPerRealSecond = 1000;
const bool reliableDeliverySignalBlocked = [] {
    sigset_t signalSet;
    sigemptyset(&signalSet);
    sigaddset(&signalSet, SIGRTMIN);
    return pthread_sigmask(SIG_BLOCK, &signalSet, nullptr) == 0;
}();
volatile sig_atomic_t shutdownRequested = 0;
volatile sig_atomic_t deliverySignalReceived = 0;
volatile sig_atomic_t deliverySignalOrder = 0;
volatile sig_atomic_t deliverySignalPid = 0;

void handleApplicationSignal(int signalNumber)
{
    if (signalNumber == SIGINT)
        shutdownRequested = 1;
    else if (signalNumber == SIGUSR1)
        deliverySignalReceived = 1;
}

void handleApplicationSignalInfo(int signalNumber, siginfo_t *signalInfo, void *)
{
    if (signalNumber == SIGINT)
        shutdownRequested = 1;
    else if (signalNumber == SIGUSR1) {
        deliverySignalReceived = 1;
        deliverySignalOrder = signalInfo ? signalInfo->si_value.sival_int : 0;
        deliverySignalPid = signalInfo ? signalInfo->si_pid : 0;
    }
}

QStringList parseDishes(const QString &text)
{
    QStringList dishes;
    for (QString dish : text.split(',', Qt::SkipEmptyParts)) {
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

RestaurantController::RestaurantController(QObject *parent)
    : QObject(parent), workerPath(QCoreApplication::applicationDirPath() + "/restaurant_worker")
{
    clock.start();
    struct sigaction action {};
    action.sa_sigaction = handleApplicationSignalInfo;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART | SA_SIGINFO;
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGUSR1, &action, nullptr);
    if (!reliableDeliverySignalBlocked)
        emit statusMessage("Could not block realtime delivery signals for queued handling.");
    struct sigaction ignorePipeAction {};
    ignorePipeAction.sa_handler = SIG_IGN;
    sigemptyset(&ignorePipeAction.sa_mask);
    sigaction(SIGPIPE, &ignorePipeAction, nullptr);
    signalPollTimer.setInterval(50);
    connect(&signalPollTimer, &QTimer::timeout, this, [this] {
        if (deliverySignalReceived) {
            deliverySignalReceived = 0;
            const int order = deliverySignalOrder;
            const qint64 senderPid = deliverySignalPid;
            deliverySignalOrder = 0;
            deliverySignalPid = 0;
            if (order > 0 && riderOrderByPid.value(senderPid, -1) == order) {
                riderOrderByPid.remove(senderPid);
                const int index = billIndex(order);
                const bool wasDelivered = index >= 0 && bills[index].status == "Delivered";
                completeRiderDelivery(order);
                if (!wasDelivered)
                    emit statusMessage(QString("Rider for order #%1 sent SIGUSR1: delivered.").arg(order));
            }
        }