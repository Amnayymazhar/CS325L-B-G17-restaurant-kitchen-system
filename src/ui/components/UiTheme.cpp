#include "UiTheme.h"
#include <QHeaderView>
#include <QTableWidget>

namespace UiTheme {

QString applicationStylesheet()
{
    return R"(
        QMainWindow, QWidget#root { background:#f2f5f9; color:#19283d; font-family:"Noto Sans","Inter",sans-serif; }
        QLabel { color:#40526d; }
        QLabel#heroTitle { color:white; font-size:28px; font-weight:800; }
        QLabel#heroSubtitle { color:#c8d7ef; font-size:13px; }
        QLabel#liveBadge { color:#86efac; background:rgba(16,185,129,.18); border:1px solid rgba(134,239,172,.35); border-radius:12px; padding:7px 12px; font-weight:800; }
        QFrame#hero { border-radius:16px; background:#18243a; border:1px solid #18243a; }
        QLabel#metricTitle { color:#7a8ba5; font-size:11px; font-weight:800; }
        QLabel#metricValue { color:#19283d; font-size:27px; font-weight:900; }
        QTabWidget::pane { background:white; border:1px solid #dde6f2; border-radius:14px; }
        QTabBar::tab { background:transparent; color:#75849a; padding:12px 20px; font-weight:800; }
        QTabBar::tab:selected { color:#3563c9; border-bottom:3px solid #5279d8; }
        QLineEdit,QSpinBox,QComboBox { min-height:40px; background:#fafcff; border:1px solid #d8e2ef; border-radius:9px; padding:0 11px; }
        QPushButton { min-height:41px; border:none; border-radius:9px; padding:0 16px; color:white; background:#426ed2; font-weight:800; }
        QPushButton:hover { background:#315bb9; }
        QPushButton#secondary { color:#40526d; background:#edf2f8; }
        QPushButton#pause { color:#fff; background:#e39a45; }
        QTableWidget { background:white; alternate-background-color:#f8faff; border:none; gridline-color:#edf2f8; selection-background-color:#e7edff; }
        QHeaderView::section { color:#71829b; background:#f4f7fb; border:none; border-bottom:1px solid #e1e8f2; padding:11px 8px; font-size:11px; font-weight:800; }
        QTableWidget::item { padding:8px; border-bottom:1px solid #f0f3f8; }
        QProgressBar { background:#edf2f8; color:#304157; border:none; border-radius:7px; min-height:16px; max-height:16px; text-align:center; font-size:9px; }
        QProgressBar::chunk { background:#5279d8; border-radius:7px; }
        QStatusBar { background:#edf2f8; color:#61728a; border-top:1px solid #dde6f2; }
        QPushButton#tableButton { min-height:54px; min-width:92px; max-width:92px; color:#40526d; background:#ffffff; border:1px solid #dce5ef; border-radius:8px; font-size:12px; font-weight:800; padding:4px; }
        QPushButton#tableButton:hover { border-color:#5279d8; color:#315bb9; }
        QPushButton#tableButton:checked { color:white; background:#315fb7; border-color:#315fb7; }
        QLabel#sectionTitle { color:#26364e; font-size:15px; font-weight:900; }
        QLabel#selectionSummary { color:#315fb7; background:#edf3fd; border:1px solid #dce7f7; border-radius:7px; padding:8px 10px; font-weight:800; }
        QLabel#cartTitle { color:#26364e; font-size:18px; font-weight:900; }
        QWidget#orderCart { background:white; border:1px solid #dde6f2; border-radius:12px; }
        QScrollArea#menuScroll, QScrollArea#cartScroll { background:transparent; }
        QFrame#menuCard { background:white; border:1px solid #dde6f2; border-radius:10px; }
        QFrame#menuCard:hover { border-color:#9fb3d7; }
        QLabel#menuName { color:#26364e; font-size:13px; font-weight:900; }
        QLabel#menuMeta { color:#7b8ba3; font-size:11px; }
        QPushButton#menuAdd { min-height:34px; color:#315fb7; background:#edf3fd; border:1px solid #d8e4f7; border-radius:7px; font-size:12px; }
        QPushButton#menuAdd:hover { color:white; background:#315fb7; }
        QPushButton#categoryChip { min-height:34px; color:#667791; background:#edf2f8; border:1px solid #edf2f8; border-radius:17px; font-size:12px; padding:0 13px; }
        QPushButton#categoryChip:checked { color:white; background:#315fb7; border-color:#315fb7; }
        QWidget#cartRow { background:#f7f9fc; border:1px solid #e5ebf3; border-radius:8px; }
        QLabel#cartItemName { color:#34445d; font-size:12px; font-weight:800; }
        QPushButton#quantityButton { min-height:28px; max-height:28px; color:#315fb7; background:white; border:1px solid #d8e2ef; border-radius:6px; font-size:16px; padding:0; }
        QLabel#cartSummary { color:#52647e; background:#f2f5f9; border-radius:8px; padding:10px; font-weight:800; }
        QLabel#cartSummary[error="true"] { color:#ad3d4d; background:#fff0f2; }
        QPushButton#placeOrder { min-height:46px; color:white; background:#315fb7; border-radius:8px; font-size:14px; }
        QPushButton#placeOrder:hover { background:#244f9e; }
        QLabel#heroTitle { font-size:21px; }
        QLabel#heroSubtitle { font-size:11px; }
        QLabel#liveBadge { padding:5px 9px; }
        QTabWidget::pane { margin-top:0; }
        QTabBar::tab { padding:8px 15px; }
        QScrollArea#tableScroll { background:transparent; }
        QScrollArea#menuScroll, QScrollArea#cartScroll { background:transparent; }
        QFrame#toastNotification { background:#ffffff; border:1px solid #dbe4ef; border-left:5px solid #2f7d69; border-radius:10px; }
        QFrame#toastNotification[error="true"] { border-left:5px solid #c4475a; }
        QLabel#toastMark { color:white; background:#2f7d69; border-radius:18px; font-size:18px; font-weight:900; }
        QLabel#toastMark[error="true"] { background:#c4475a; }
        QLabel#toastTitle { color:#26364e; font-size:13px; font-weight:900; }
        QLabel#toastMessage { color:#667791; font-size:12px; }
        QPushButton#toastClose { color:#7b8ba3; background:transparent; border:none; font-size:20px; padding:0; }
    )";
}

void configureTable(QTableWidget *table, const QStringList &headers)
{
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(52);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
}
}
