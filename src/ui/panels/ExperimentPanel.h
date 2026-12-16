#pragma once

#include "../../domain/Records.h"
#include <QWidget>

class ExperimentChart;

class ExperimentPanel final : public QWidget
{
    Q_OBJECT

public:
    explicit ExperimentPanel(QWidget *parent = nullptr);
    void updateExperiments(const ExperimentSnapshot &snapshot);

private:
    ExperimentChart *terminalChart = nullptr;
    ExperimentChart *kitchenChart = nullptr;
    ExperimentChart *memoryChart = nullptr;
    ExperimentChart *pauseChart = nullptr;
};
