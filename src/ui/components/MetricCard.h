#pragma once
#include <QWidget>
class QLabel;

class MetricCard : public QWidget {
    Q_OBJECT
public:
    MetricCard(const QString &title, const QString &accent, const QString &initial, QWidget *parent=nullptr);
    void setValue(const QString &value);
private:
    QLabel *valueLabel = nullptr;
};
