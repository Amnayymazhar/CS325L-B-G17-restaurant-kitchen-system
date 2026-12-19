#pragma once

#include <QString>

class QTableWidget;

namespace UiTheme {
QString applicationStylesheet();
void configureTable(QTableWidget *table, const QStringList &headers);
}
