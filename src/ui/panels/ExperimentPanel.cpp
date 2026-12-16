#include "ExperimentPanel.h"

#include <QGridLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QVBoxLayout>

static const QColor kBlue("#5279d8");
static const QColor kOrange("#eb9c4a");
static const QColor kGreen("#37a887");
static const QColor kPurple("#8c69d6");

class ExperimentChart final : public QWidget
{
public:
    explicit ExperimentChart(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumSize(320, 220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setChart(QString chartTitle, QString horizontalLabel, QString verticalLabel,
                  QVector<ExperimentLine> chartLines)
    {
        title = std::move(chartTitle);
        xLabel = std::move(horizontalLabel);
        yLabel = std::move(verticalLabel);
        lines = std::move(chartLines);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), QColor("#ffffff"));
        painter.setPen(QColor("#26364d"));
        QFont heading = painter.font();
        heading.setBold(true);
        heading.setPointSize(10);
        painter.setFont(heading);
        painter.drawText(QRect(14, 8, width() - 28, 20), Qt::AlignLeft, title);

        QRectF plot(48, 36, width() - 68, height() - 82);
        if (plot.width() < 80 || plot.height() < 60)
            return;

        double maxX = 1.0;
        double maxY = 1.0;
        bool hasPoint = false;
        for (const ExperimentLine &line : lines) {
            for (const QPointF &point : line.points) {
                if (!hasPoint) {
                    maxX = point.x();
                    maxY = point.y();
                    hasPoint = true;
                } else {
                    maxX = qMax(maxX, point.x());
                    maxY = qMax(maxY, point.y());
                }
            }
        }
        maxX = qMax(1.0, maxX);
        maxY = qMax(1.0, maxY * 1.12);

        painter.setPen(QPen(QColor("#e8edf4"), 1));
        for (int tick = 0; tick <= 4; ++tick) {
            const qreal y = plot.bottom() - plot.height() * tick / 4.0;
            const qreal x = plot.left() + plot.width() * tick / 4.0;
            painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
        painter.setPen(QPen(QColor("#8492a6"), 1.2));
        painter.drawLine(plot.bottomLeft(), plot.bottomRight());
        painter.drawLine(plot.topLeft(), plot.bottomLeft());

        const QColor colors[] = {kBlue, kOrange, kGreen, kPurple};
        for (int index = 0; index < lines.size(); ++index) {
            const ExperimentLine &line = lines[index];
            const QColor color = colors[index % 4];
            QPainterPath path;
            bool first = true;
            for (const QPointF &point : line.points) {
                const QPointF mapped(plot.left() + point.x() / maxX * plot.width(),
                                     plot.bottom() - point.y() / maxY * plot.height());
                if (first) {
                    path.moveTo(mapped);
                    first = false;
                } else {
                    path.lineTo(mapped);
                }
                painter.setBrush(color);
                painter.setPen(Qt::NoPen);
                painter.drawEllipse(mapped, 3.2, 3.2);
            }
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(color, 2.2));
            painter.drawPath(path);
        }

        painter.setPen(QColor("#75869f"));
        QFont caption = painter.font();
        caption.setPointSize(8);
        painter.setFont(caption);
        painter.drawText(QRectF(plot.left(), plot.bottom() + 8, plot.width(), 16), Qt::AlignCenter, xLabel);
        painter.save();
        painter.translate(14, plot.center().y());
        painter.rotate(-90);
        painter.drawText(QRectF(-plot.height() / 2, -8, plot.height(), 16), Qt::AlignCenter, yLabel);
        painter.restore();

        int legendX = 48;
        const int legendY = height() - 18;
        for (int index = 0; index < lines.size(); ++index) {
            const QColor color = colors[index % 4];
            painter.setPen(QPen(color, 2.5));
            painter.drawLine(legendX, legendY, legendX + 16, legendY);
            painter.setPen(QColor("#75869f"));
            const QString label = lines[index].name;
            painter.drawText(legendX + 21, legendY + 4, label);
            legendX += 28 + painter.fontMetrics().horizontalAdvance(label);
        }
    }

private:
    QString title;
    QString xLabel;
    QString yLabel;
    QVector<ExperimentLine> lines;
};
ExperimentPanel::ExperimentPanel(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QGridLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setHorizontalSpacing(14);
    layout->setVerticalSpacing(14);

    terminalChart = new ExperimentChart(this);
    kitchenChart = new ExperimentChart(this);
    memoryChart = new ExperimentChart(this);
    pauseChart = new ExperimentChart(this);
    layout->addWidget(terminalChart, 0, 0);
    layout->addWidget(kitchenChart, 0, 1);
    layout->addWidget(memoryChart, 1, 0);
    layout->addWidget(pauseChart, 1, 1);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    layout->setRowStretch(0, 1);
    layout->setRowStretch(1, 1);
}

void ExperimentPanel::updateExperiments(const ExperimentSnapshot &snapshot)
{
    terminalChart->setChart("Terminal scheduling", "Number of orders", "Average wait (ms)",
        {snapshot.fcfsWaiting, snapshot.roundRobinWaiting});
    kitchenChart->setChart("Dish scheduling", "Number of dishes", "Average turnaround (ms)",
        {snapshot.sjfTurnaround, snapshot.priorityTurnaround});
    memoryChart->setChart("Bill memory allocation", "Bill records", "Memory wasted (bytes)",
        {snapshot.firstFitWaste, snapshot.bestFitWaste});
    pauseChart->setChart("Kitchen pause impact", "Pause time (seconds)", "Average completion (seconds)",
        {snapshot.pauseCompletion});
}
