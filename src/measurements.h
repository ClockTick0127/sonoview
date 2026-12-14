#pragma once

#include <QDockWidget>

class QMainWindow;
class QTableWidget;
class QToolBar;

namespace sonoview {

class Measurements final : public QDockWidget {
public:
    Measurements(QMainWindow& window, QToolBar& toolbar);
    void append(const QStringList& fields);

private:
    void exportCsv();
    QTableWidget* table_;
    QAction* save_;
    QAction* clear_;
};

}  // namespace sonoview
