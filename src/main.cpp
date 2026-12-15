#include "ui/RestaurantWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("Restaurant Ops");
    QApplication::setOrganizationName("RestaurantSystem");

    RestaurantWindow window;
    window.show();
    return app.exec();
}