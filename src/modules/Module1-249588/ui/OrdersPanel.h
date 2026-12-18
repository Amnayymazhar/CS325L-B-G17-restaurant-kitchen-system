#pragma once
#include "../../../domain/Records.h"
#include <QWidget>
#include <QMap>
class QSpinBox;
class QLineEdit;
class QComboBox;
class QTableWidget;
class QLineEdit;
class QLabel;
class QGridLayout;
class QVBoxLayout;
class QPushButton;
class QTableWidget;
class QScrollArea;
class QResizeEvent;

class OrdersPanel : public QWidget {
    Q_OBJECT
public:
    explicit OrdersPanel(QWidget *parent=nullptr);
    void updateOrders(const OrderList &orders);

public slots:
    void clearOrder();
signals:
    void placeOrderRequested(int table, const QString &dishes, int deliverySeconds);
    void schedulingChanged(const QString &algorithm);

private:
    struct MenuItem {
        QString name;
        double price;
        QString category;
    };

    void rebuildMenu();
    void refreshCart();
    void resizeEvent(QResizeEvent *event) override;
    void addItem(const QString &itemName);
    void removeItem(const QString &itemName);

    QGridLayout *menuLayout = nullptr;
    QVBoxLayout *cartLayout = nullptr;
    QLabel *cartSummary = nullptr;
    QPushButton *placeButton = nullptr;
    QTableWidget *ordersTable = nullptr;
    int selectedTable = 1;
    QString selectedCategory = "All";
    QMap<QString, int> cart;
};
