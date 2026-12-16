#pragma once
#include "../../../domain/Records.h"
#include <QWidget>

class KitchenPanel : public QWidget {
    Q_OBJECT
public:
    explicit KitchenPanel(QWidget *parent=nullptr);
    void updateKitchen(const DishList &dishes);

signals:
    void pauseRequested(bool paused);
};
