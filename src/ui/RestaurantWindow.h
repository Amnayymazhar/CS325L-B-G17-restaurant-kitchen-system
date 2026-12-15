#pragma once

#include "../services/RestaurantController.h"
#include <QMainWindow>
#include <QList>

class MetricCard;
class OrdersPanel;
class KitchenPanel;
class DeliveryPanel;
class QLabel;
class QResizeEvent;
class QVBoxLayout;
class QWidget;

class RestaurantWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit RestaurantWindow(QWidget *parent = nullptr);

private:
    RestaurantController controller;
    OrdersPanel *ordersPanel = nullptr;
    KitchenPanel *kitchenPanel = nullptr;
    DeliveryPanel *deliveryPanel = nullptr;
    MetricCard *activeCard = nullptr;
    MetricCard *chefCard = nullptr;
    MetricCard *riderCard = nullptr;
    MetricCard *salesCard = nullptr;
    QLabel *statusLabel = nullptr;

    void showOrders(const OrderList &orders);
    void showKitchen(const DishList &dishes);
    void showBills(const BillList &bills, double sales);
    void showToast(const QString &title, const QString &message, bool error = false);
    void resizeEvent(QResizeEvent *event) override;
    void positionToast();

    QWidget *toastContainer = nullptr;
    QVBoxLayout *toastStackLayout = nullptr;
};