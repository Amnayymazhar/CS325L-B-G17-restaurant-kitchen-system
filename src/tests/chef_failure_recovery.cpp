#include "../src/services/RestaurantController.h"

#include <QCoreApplication>
#include <QDebug>
#include <QSet>
#include <QTimer>
#include <memory>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    const QByteArray sentinelPath = QByteArray("/tmp/restaurant_unrelated_") +
        QByteArray::number(::getpid());
    const int sentinelFd = ::open(sentinelPath.constData(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (sentinelFd < 0)
        return 2;
    const QByteArray sentinelContents("do not remove");
    const bool sentinelWritten = ::write(sentinelFd, sentinelContents.constData(),
                                         static_cast<size_t>(sentinelContents.size())) ==
        sentinelContents.size();
    ::close(sentinelFd);
    if (!sentinelWritten) {
        ::unlink(sentinelPath.constData());
        return 2;
    }

    struct FifoSnapshot {
        QByteArray path;
        bool existed = false;
        dev_t device = 0;
        ino_t inode = 0;
    };
    QVector<FifoSnapshot> fifoSnapshots {
        {"/tmp/orders_fifo"},
        {"/tmp/ready_fifo"},
        {"/tmp/status_fifo"}
    };
    for (FifoSnapshot &snapshot : fifoSnapshots) {
        struct stat details {};
        if (::lstat(snapshot.path.constData(), &details) == 0) {
            if (!S_ISFIFO(details.st_mode)) {
                ::unlink(sentinelPath.constData());
                return 2;
            }
            snapshot.existed = true;
            snapshot.device = details.st_dev;
            snapshot.inode = details.st_ino;
        } else if (errno != ENOENT) {
            ::unlink(sentinelPath.constData());
            return 2;
        }
    }

    qint64 killedPid = -1;
    bool killRequested = false;
    bool killSucceeded = false;
    bool recoveryOrderPlaced = false;
    bool recoveryDishReady = false;
    bool resultValid = true;
    bool secondInstanceRejected = false;
    bool restartedInstanceAccepted = false;
    QSet<QString> failedDishes;
    QSet<QString> readyDishes;

    auto controller = std::make_unique<RestaurantController>();
    bool firstInstanceAcceptedOrder = false;
    QObject::connect(controller.get(), &RestaurantController::orderAccepted, &application,
        [&](int) { firstInstanceAcceptedOrder = true; });
    controller->setDishScheduling("Priority");

    {
        RestaurantController competingInstance;
        QObject::connect(&competingInstance, &RestaurantController::orderRejected, &application,
            [&](const QString &) { secondInstanceRejected = true; });
        competingInstance.placeOrder(1, "Garden Salad", 1);
    }
    for (const FifoSnapshot &snapshot : fifoSnapshots) {
        struct stat details {};
        if (::lstat(snapshot.path.constData(), &details) != 0 ||
            !S_ISFIFO(details.st_mode) ||
            (snapshot.existed &&
             (snapshot.device != details.st_dev || snapshot.inode != details.st_ino)))
            resultValid = false;
    }

    QObject::connect(controller.get(), &RestaurantController::kitchenChanged, &application,
        [&](const DishList &dishes) {
            for (const DishRecord &dish : dishes) {
                if (dish.order == 1) {
                    if (dish.status == "Cooking" && !killRequested) {
                        killRequested = true;
                        killedPid = dish.processId;
                        QTimer::singleShot(200, &application, [&] {
                            killSucceeded = killedPid > 0 &&
                                ::kill(static_cast<pid_t>(killedPid), SIGKILL) == 0;
                        });
                    }
                    if (dish.status == "Cooking failed")
                        failedDishes.insert(dish.name);
                    if (dish.status == "Ready")
                        readyDishes.insert(dish.name);
                } else if (dish.order == 2 && dish.name == "Greek Salad" &&
                           dish.status == "Ready") {
                    recoveryDishReady = true;
                }
            }

            if (failedDishes.size() == 1 && readyDishes.size() == 2 &&
                !recoveryOrderPlaced) {
                if (readyDishes.contains(*failedDishes.cbegin()))
                    resultValid = false;
                recoveryOrderPlaced = true;
                controller->placeOrder(2, "Greek Salad", 1);
            }
            if (recoveryDishReady && !application.property("quitScheduled").toBool()) {
                application.setProperty("quitScheduled", true);
                QTimer::singleShot(100, &application, &QCoreApplication::quit);
            }
        });

    QTimer::singleShot(0, controller.get(), [&controller] {
        controller->placeOrder(1, "Margherita Pizza, Chicken Burger, French Fries", 1);
    });
    QTimer::singleShot(90000, &application, [&application] { application.exit(2); });

    const int eventLoopResult = application.exec();
    int status = 0;
    const pid_t reapResult = killedPid > 0
        ? ::waitpid(static_cast<pid_t>(killedPid), &status, WNOHANG) : 0;
    const bool childWasReaped = reapResult == -1 && errno == ECHILD;
    const bool expectedRemainingDishesReady =
        readyDishes.size() == 2 &&
        readyDishes.contains("Chicken Burger") &&
        readyDishes.contains("French Fries");

    controller.reset();
    {
        RestaurantController restartedInstance;
        QObject::connect(&restartedInstance, &RestaurantController::orderAccepted, &application,
            [&](int) { restartedInstanceAccepted = true; });
        restartedInstance.placeOrder(3, "Fresh Lemonade", 1);
    }
    bool cleanupPreserved = true;
    for (const FifoSnapshot &snapshot : fifoSnapshots) {
        struct stat details {};
        const int statResult = ::lstat(snapshot.path.constData(), &details);
        if (snapshot.existed) {
            cleanupPreserved = cleanupPreserved && statResult == 0 &&
                S_ISFIFO(details.st_mode) && snapshot.device == details.st_dev &&
                snapshot.inode == details.st_ino;
        } else {
            cleanupPreserved = cleanupPreserved && statResult != 0 && errno == ENOENT;
        }
    }
    struct stat sentinelStatus {};
    char sentinelReadback[32] {};
    const int sentinelReadFd = ::open(sentinelPath.constData(), O_RDONLY);
    const ssize_t sentinelBytes = sentinelReadFd >= 0
        ? ::read(sentinelReadFd, sentinelReadback, sizeof(sentinelReadback)) : -1;
    if (sentinelReadFd >= 0)
        ::close(sentinelReadFd);
    const bool unrelatedFilePreserved = sentinelBytes == sentinelContents.size() &&
        QByteArray(sentinelReadback, static_cast<int>(sentinelBytes)) == sentinelContents &&
        ::stat(sentinelPath.constData(), &sentinelStatus) == 0;
    ::unlink(sentinelPath.constData());

    qInfo() << "chef failure result"
            << "killed=" << killSucceeded
            << "failedDishes=" << failedDishes
            << "remainingReady=" << readyDishes
            << "childReaped=" << childWasReaped
            << "recoveryOrderReady=" << recoveryDishReady
            << "firstInstanceAccepted=" << firstInstanceAcceptedOrder
            << "secondInstanceRejected=" << secondInstanceRejected
            << "restartedInstanceAccepted=" << restartedInstanceAccepted
            << "fifoCleanup=" << cleanupPreserved
            << "unrelatedFilePreserved=" << unrelatedFilePreserved;
    return eventLoopResult == 0 && resultValid && killSucceeded && childWasReaped &&
        firstInstanceAcceptedOrder && secondInstanceRejected && restartedInstanceAccepted &&
        cleanupPreserved &&
        unrelatedFilePreserved &&
        failedDishes == QSet<QString>{"Margherita Pizza"} &&
        expectedRemainingDishesReady && recoveryDishReady ? 0 : 1;
}
