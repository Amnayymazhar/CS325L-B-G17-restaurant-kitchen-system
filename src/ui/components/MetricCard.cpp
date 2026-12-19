#include "MetricCard.h"
#include <QLabel>
#include <QVBoxLayout>

MetricCard::MetricCard(const QString &title, const QString &accent, const QString &initial, QWidget *parent)
    : QWidget(parent)
{
    setObjectName("metricCard");
    setMinimumHeight(52);
    setMaximumHeight(58);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 5, 12, 5);
    layout->setSpacing(1);
    auto *caption = new QLabel(title.toUpper(), this);
    caption->setObjectName("metricTitle");
    valueLabel = new QLabel(initial, this);
    valueLabel->setObjectName("metricValue");
    layout->addWidget(caption);
    layout->addWidget(valueLabel);
    setStyleSheet(QString("#metricCard { background: #ffffff; border: 1px solid #dfe7f4; border-left: 5px solid %1; border-radius: 16px; }").arg(accent));
}

void MetricCard::setValue(const QString &value) { valueLabel->setText(value); }
