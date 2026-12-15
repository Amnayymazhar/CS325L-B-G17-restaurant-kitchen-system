#include "RestaurantWindow.h"
#include "components/UiTheme.h"
#include "components/LiveHeader.h"
#include "components/MetricCard.h"
#include "../modules/order_terminals/ui/OrdersPanel.h"
#include "../modules/kitchen/ui/KitchenPanel.h"
#include "../modules/billing_delivery/ui/DeliveryPanel.h"
#include "panels/ExperimentPanel.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QStatusBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QSet>
#include <QFrame>
#include <QTimer>
#include <QResizeEvent>
#include <QPushButton>
#include <QStyle>

RestaurantWindow::RestaurantWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle("Restaurant Operations — Live OS Dashboard");
    resize(1280, 820);
    setMinimumSize(980, 680);
    setStyleSheet(UiTheme::applicationStylesheet());

    auto *root = new QWidget(this); root->setObjectName("root");
    auto *layout = new QVBoxLayout(root); layout->setContentsMargins(14,8,14,8); layout->setSpacing(7);

    layout->addWidget(new LiveHeader(root));

    auto *metrics = new QHBoxLayout; metrics->setSpacing(8);
    activeCard = new MetricCard("Active orders","#5279d8","0",root);
    chefCard = new MetricCard("Chefs","#eb9c4a","0 / 2",root);
    riderCard = new MetricCard("Riders","#37a887","0 / 2",root);
    salesCard = new MetricCard("Sales today","#8c69d6","$0.00",root);
    metrics->addWidget(activeCard); metrics->addWidget(chefCard); metrics->addWidget(riderCard); metrics->addWidget(salesCard);
    layout->addLayout(metrics);

    auto *tabs = new QTabWidget(root);
    ordersPanel = new OrdersPanel(root); kitchenPanel = new KitchenPanel(root); deliveryPanel = new DeliveryPanel(root);
    auto *experimentPanel = new ExperimentPanel(tabs);
    tabs->addTab(ordersPanel,"01  Orders"); tabs->addTab(kitchenPanel,"02  Kitchen"); tabs->addTab(deliveryPanel,"03  Billing & Delivery");
    tabs->addTab(experimentPanel,"04  Experiments");
    layout->addWidget(tabs,1); setCentralWidget(root);

    statusLabel = new QLabel("Service ready — place an order to begin"); statusLabel->setContentsMargins(12,3,12,3);
    statusBar()->addWidget(statusLabel,1);

    connect(&controller,&RestaurantController::ordersChanged,this,&RestaurantWindow::showOrders);
    connect(&controller,&RestaurantController::kitchenChanged,this,&RestaurantWindow::showKitchen);
    connect(&controller,&RestaurantController::billsChanged,this,&RestaurantWindow::showBills);
    connect(&controller,&RestaurantController::experimentsChanged,experimentPanel,&ExperimentPanel::updateExperiments);
    connect(&controller,&RestaurantController::statusMessage,this,[this](const QString &message){
        statusLabel->setText(message);
        showToast("Service update", message, false);
    });
    connect(&controller,&RestaurantController::orderRejected,this,[this](const QString &message){
        statusLabel->setText(message);
        showToast("Order not placed", message, true);
    });
    connect(&controller,&RestaurantController::orderAccepted,ordersPanel,&OrdersPanel::clearOrder);

    connect(ordersPanel,&OrdersPanel::placeOrderRequested,&controller,&RestaurantController::placeOrder);
    connect(ordersPanel,&OrdersPanel::schedulingChanged,this,[this](const QString &algorithm){
        if (algorithm == "FCFS" || algorithm == "Round Robin")
            controller.setTerminalScheduling(algorithm);
        else
            controller.setDishScheduling(algorithm);
    });
    connect(kitchenPanel,&KitchenPanel::pauseRequested,&controller,&RestaurantController::setKitchenPaused);
    connect(deliveryPanel,&DeliveryPanel::memorySchedulingChanged,&controller,&RestaurantController::setMemoryScheduling);

    toastContainer = new QWidget(root);
    toastContainer->setAttribute(Qt::WA_StyledBackground, false);
    toastStackLayout = new QVBoxLayout(toastContainer);
    toastStackLayout->setContentsMargins(0, 0, 0, 0);
    toastStackLayout->setSpacing(8);
    toastContainer->hide();
}