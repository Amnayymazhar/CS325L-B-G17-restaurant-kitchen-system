#include "OrdersPanel.h"
#include "../../../ui/components/UiTheme.h"

#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSpinBox>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
const QList<restaurant::domain::MenuItem> menuItems = [] {
    QList<restaurant::domain::MenuItem> result;
    for (const restaurant::domain::MenuItem &item : restaurant::domain::menuCatalog())
        result.append(item);
    return result;
}();

QString categoryFor(const QString &name)
{
    if (name.contains("Pizza", Qt::CaseInsensitive)) return "Pizza";
    if (name.contains("Pasta", Qt::CaseInsensitive)) return "Pasta";
    if (name.contains("Burger", Qt::CaseInsensitive)) return "Burgers";
    if (name.contains("Salad", Qt::CaseInsensitive) || name.contains("Soup", Qt::CaseInsensitive))
        return "Starters";
    if (name.contains("Lemonade", Qt::CaseInsensitive)) return "Drinks";
    return "Sides";
}
}

OrdersPanel::OrdersPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName("ordersTerminal");
    setMinimumHeight(420);

    auto *mainLayout = new QHBoxLayout(this);
    mainLayout->setContentsMargins(10, 8, 10, 8);
    mainLayout->setSpacing(12);

    auto *left = new QWidget(this);
    left->setObjectName("orderMenuPane");
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(8);

    auto *tableRow = new QHBoxLayout;
    tableRow->setSpacing(8);
    auto *tableTitle = new QLabel("Table", left);
    tableTitle->setObjectName("sectionTitle");
    auto *tableInput = new QSpinBox(left);
    tableInput->setRange(1, 20);
    tableInput->setValue(1);
    tableInput->setFixedWidth(110);
    tableRow->addWidget(tableTitle);
    tableRow->addWidget(tableInput);
    auto *scheduleLabel = new QLabel("Scheduling", left);
    scheduleLabel->setObjectName("sectionTitle");
    auto *schedulePicker = new QComboBox(left);
    schedulePicker->addItems({"SJF", "Priority", "FCFS", "Round Robin"});
    schedulePicker->setCurrentText("SJF");
    schedulePicker->setMaximumWidth(150);
    tableRow->addWidget(scheduleLabel);
    tableRow->addWidget(schedulePicker);
    tableRow->addStretch();
    leftLayout->addLayout(tableRow);
    connect(tableInput, qOverload<int>(&QSpinBox::valueChanged), this, [this](int table) {
        selectedTable = table;
    });
    connect(schedulePicker, &QComboBox::currentTextChanged,
            this, &OrdersPanel::schedulingChanged);

    auto *menuTitle = new QLabel("Choose dishes", left);
    menuTitle->setObjectName("sectionTitle");
    leftLayout->addWidget(menuTitle);

    auto *menuScroll = new QScrollArea(left);
    menuScroll->setObjectName("menuScroll");
    menuScroll->setWidgetResizable(true);
    menuScroll->setFrameShape(QFrame::NoFrame);
    auto *menuContainer = new QWidget;
    menuLayout = new QGridLayout(menuContainer);
    menuLayout->setContentsMargins(0, 0, 4, 0);
    menuLayout->setHorizontalSpacing(8);
    menuLayout->setVerticalSpacing(8);
    menuScroll->setWidget(menuContainer);
    leftLayout->addWidget(menuScroll, 2);

    ordersTable = new QTableWidget(left);
    ordersTable->setObjectName("ordersTable");
    UiTheme::configureTable(ordersTable, {"ORDER", "TABLE", "DISHES", "STATUS", "WAIT"});
    ordersTable->setMinimumHeight(170);
    leftLayout->addWidget(ordersTable, 1);

    auto *right = new QWidget(this);
    right->setObjectName("orderCart");
    right->setMinimumWidth(270);
    right->setMaximumWidth(330);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(12, 12, 12, 12);
    rightLayout->setSpacing(8);

    auto *cartTitle = new QLabel("Current order", right);
    cartTitle->setObjectName("cartTitle");
    rightLayout->addWidget(cartTitle);

    auto *cartScroll = new QScrollArea(right);
    cartScroll->setObjectName("cartScroll");
    cartScroll->setWidgetResizable(true);
    cartScroll->setFrameShape(QFrame::NoFrame);
    auto *cartContainer = new QWidget;
    cartLayout = new QVBoxLayout(cartContainer);
    cartLayout->setContentsMargins(0, 0, 0, 0);
    cartLayout->setSpacing(6);
    cartLayout->addStretch();
    cartScroll->setWidget(cartContainer);
    rightLayout->addWidget(cartScroll, 1);

    auto *clearButton = new QPushButton("Clear order", right);
    clearButton->setObjectName("secondary");
    rightLayout->addWidget(clearButton);
    connect(clearButton, &QPushButton::clicked, this, &OrdersPanel::clearOrder);

    cartSummary = new QLabel("No items selected", right);
    cartSummary->setObjectName("cartSummary");
    rightLayout->addWidget(cartSummary);

    placeButton = new QPushButton("Place order", right);
    placeButton->setObjectName("placeOrder");
    rightLayout->addWidget(placeButton);
    connect(placeButton, &QPushButton::clicked, this, [this] {
        if (cart.isEmpty()) {
            cartSummary->setText("Select at least one item");
            cartSummary->setProperty("error", true);
            cartSummary->style()->unpolish(cartSummary);
            cartSummary->style()->polish(cartSummary);
            return;
        }
        QStringList dishes;
        for (const auto &item : menuItems) {
            const int quantity = cart.value(item.name, 0);
            for (int i = 0; i < quantity; ++i)
                dishes.append(item.name);
        }
        emit placeOrderRequested(selectedTable, dishes.join(", "), 45);
    });

    mainLayout->addWidget(left, 1);
    mainLayout->addWidget(right);
    rebuildMenu();
    refreshCart();
}

void OrdersPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    rebuildMenu();
}

void OrdersPanel::rebuildMenu()
{
    if (!menuLayout)
        return;
    while (QLayoutItem *item = menuLayout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    int columns = width() < 760 ? 2 : 3;
    if (width() < 560)
        columns = 1;

    int column = 0;
    int row = 0;
    for (const auto &item : menuItems) {
        if (selectedCategory != "All" && categoryFor(item.name) != selectedCategory)
            continue;

        auto *card = new QFrame(menuLayout->parentWidget());
        card->setObjectName("menuCard");
        card->setMinimumHeight(92);
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(10, 8, 10, 8);
        cardLayout->setSpacing(4);
        auto *name = new QLabel(item.name, card);
        name->setObjectName("menuName");
        name->setWordWrap(true);
        auto *meta = new QLabel(QString("%1  •  $%2")
            .arg(categoryFor(item.name)).arg(item.price, 0, 'f', 2), card);
        meta->setObjectName("menuMeta");
        auto *duration = new QLabel(QString("Ready in %1 sec").arg(item.cookSeconds), card);
        duration->setObjectName("menuMeta");
        auto *add = new QPushButton("+ Add", card);
        add->setObjectName("menuAdd");
        add->setFixedHeight(32);
        cardLayout->addWidget(name);
        cardLayout->addWidget(meta);
        cardLayout->addWidget(duration);
        cardLayout->addWidget(add);
        connect(add, &QPushButton::clicked, this, [this, name = item.name] { addItem(name); });
        menuLayout->addWidget(card, row, column);
        if (++column >= columns) {
            column = 0;
            ++row;
        }
    }
}