#include "KitchenPanel.h"
#include "../../../ui/components/UiTheme.h"
#include <QLabel>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

KitchenPanel::KitchenPanel(QWidget *parent):QWidget(parent)
{
    auto *layout=new QVBoxLayout(this); layout->setContentsMargins(18,18,18,15);
    auto *header = new QHBoxLayout;
    auto *flow=new QLabel("LIVE FLOW  •  2 chef threads / 3 stoves  •  SJF / priority queue  •  completed dishes remain visible");
    flow->setStyleSheet("color:#75869f;font-weight:800;padding:2px 3px 8px;");
    auto *pauseButton = new QPushButton("Pause kitchen", this);
    header->addWidget(flow, 1);
    header->addWidget(pauseButton);
    layout->addLayout(header);
    connect(pauseButton, &QPushButton::clicked, this, [this, pauseButton, paused = false]() mutable {
        paused = !paused;
        pauseButton->setText(paused ? "Resume kitchen" : "Pause kitchen");
        emit pauseRequested(paused);
    });
    auto *table=new QTableWidget(this); table->setObjectName("kitchenTable");
    UiTheme::configureTable(table,{"ORDER","DISH","CHEF PID","STOVE","COOKING","STATE"});
    layout->addWidget(table,1);
}

void KitchenPanel::updateKitchen(const DishList &dishes)
{
    auto *table=findChild<QTableWidget*>("kitchenTable"); table->setRowCount(dishes.size());
    for(int row=0;row<dishes.size();++row){
        const auto &d=dishes[dishes.size() - 1 - row];
        table->setItem(row,0,new QTableWidgetItem(QString("#%1").arg(d.order)));
        table->setItem(row,1,new QTableWidgetItem(d.name));
        table->setItem(row,2,new QTableWidgetItem(d.processId?QString::number(d.processId):"—"));
        table->setItem(row,3,new QTableWidgetItem(d.stoveNumber
            ? QString::number(d.stoveNumber) : "—"));
        auto *progress=new QProgressBar; progress->setRange(0,100); progress->setValue(d.progress);
        progress->setFormat(d.status=="Ready"?"READY":QString("%p%")); table->setCellWidget(row,4,progress);
        auto *state=new QTableWidgetItem(d.status);
        if(d.status=="Ready") state->setForeground(QColor("#16845f"));
        if(d.status=="Cooking") state->setForeground(QColor("#3e78d1"));
        if(d.status.contains("error",Qt::CaseInsensitive)) state->setForeground(QColor("#c4475a"));
        table->setItem(row,5,state);
    }
}
