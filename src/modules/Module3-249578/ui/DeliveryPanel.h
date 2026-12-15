#pragma once
#include "../../../domain/Records.h"
#include <QWidget>

class DeliveryPanel : public QWidget {
    Q_OBJECT
public:
    explicit DeliveryPanel(QWidget *parent=nullptr);
    void updateBills(const BillList &bills);
signals:
    void memorySchedulingChanged(const QString &algorithm);
};
