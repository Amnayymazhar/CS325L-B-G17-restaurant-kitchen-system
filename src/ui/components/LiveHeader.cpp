#include "LiveHeader.h"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>

LiveHeader::LiveHeader(QWidget *parent):QWidget(parent)
{
    auto *hero=new QFrame(this); hero->setObjectName("hero");
    hero->setFixedHeight(54);
    auto *layout = new QHBoxLayout(hero); layout->setContentsMargins(18,8,18,8);
    auto *titles=new QVBoxLayout;
    auto *title=new QLabel("Restaurant Operations",hero); title->setObjectName("heroTitle");
    auto *subtitle=new QLabel("Orders  →  Kitchen  →  Billing  →  Delivery",hero); subtitle->setObjectName("heroSubtitle");
    titles->addWidget(title); titles->addWidget(subtitle); layout->addLayout(titles); layout->addStretch();
    auto *live=new QLabel("●  LIVE",hero); live->setObjectName("liveBadge"); layout->addWidget(live);
    auto *outer=new QVBoxLayout(this); outer->setContentsMargins(0,0,0,0); outer->addWidget(hero);
}
