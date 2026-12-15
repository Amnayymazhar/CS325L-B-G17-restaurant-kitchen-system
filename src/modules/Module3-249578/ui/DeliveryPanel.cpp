#include "DeliveryPanel.h"
#include "../../../ui/components/UiTheme.h"
#include <QLabel>
#include <QComboBox>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QTableWidget>
#include <QVBoxLayout>

DeliveryPanel::DeliveryPanel(QWidget *parent):QWidget(parent)
{
    auto *layout=new QVBoxLayout(this); layout->setContentsMargins(18,18,18,15);
    auto *flow=new QLabel("BILLING PIPELINE  •  2 riders  •  dispatches automatically when dishes are ready");
    flow->setStyleSheet("color:#75869f;font-weight:800;padding:2px 3px 8px;");
    auto *toolbar=new QHBoxLayout;
    auto *memoryAlgorithm=new QComboBox(this);
    memoryAlgorithm->addItems({"First Fit","Best Fit"});
    memoryAlgorithm->setToolTip("Select the allocator used for bill-record memory blocks");
    toolbar->addWidget(flow,1);
    toolbar->addWidget(new QLabel("Allocator:"));
    toolbar->addWidget(memoryAlgorithm);
    layout->addLayout(toolbar);
    connect(memoryAlgorithm,&QComboBox::currentTextChanged,this,&DeliveryPanel::memorySchedulingChanged);
    auto *table=new QTableWidget(this); table->setObjectName("billingTable");
    UiTheme::configureTable(table,{"ORDER","TOTAL","RIDER","DELIVERY","STATUS","PAYMENT","WASTE"});
    layout->addWidget(table,1);
}

void DeliveryPanel::updateBills(const BillList &bills)
{
    auto *table=findChild<QTableWidget*>("billingTable"); table->setRowCount(bills.size());
    for(int row=0;row<bills.size();++row){
        const auto &b=bills[bills.size() - 1 - row];
        table->setItem(row,0,new QTableWidgetItem(QString("#%1").arg(b.order)));
        table->setItem(row,1,new QTableWidgetItem(QString("$%1").arg(b.total,0,'f',2)));
        table->setItem(row,2,new QTableWidgetItem(b.status.contains("Rider")||b.status=="Out for delivery"?"Assigned":"—"));
        auto *progress=new QProgressBar; progress->setRange(0,100); progress->setValue(b.progress);
        progress->setFormat(b.status=="Delivered"?"DELIVERED":QString("%p%")); table->setCellWidget(row,3,progress);
        auto *state=new QTableWidgetItem(b.status);
        if(b.status=="Delivered") state->setForeground(QColor("#16845f"));
        if(b.status.contains("failed",Qt::CaseInsensitive)) state->setForeground(QColor("#c4475a"));
        table->setItem(row,4,state);
        table->setItem(row,5,new QTableWidgetItem(b.paid?"Paid":"Unpaid"));
        table->setItem(row,6,new QTableWidgetItem(QString("%1 B").arg(b.fragmentationBytes)));
    }
}
