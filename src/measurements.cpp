#include "measurements.h"

#include <QAction>
#include <QFileDialog>
#include <QHeaderView>
#include <QMainWindow>
#include <QMessageBox>
#include <QSaveFile>
#include <QTableWidget>
#include <QToolBar>

namespace sonoview {
namespace {

const QStringList columns{"Image", "X1", "Y1", "X2", "Y2", "Distance", "Unit"};

QByteArray csvRow(QStringList fields)
{
    for (auto& field : fields) {
        if (field.contains(',') || field.contains('"') || field.contains('\r') || field.contains('\n')) {
            field = '"' + field.replace("\"", "\"\"") + '"';
        }
    }
    return fields.join(',').toUtf8() + "\r\n";
}

}  // namespace

Measurements::Measurements(QMainWindow& window, QToolBar& toolbar)
    : QDockWidget(tr("Measurements"), &window),
      table_(new QTableWidget(0, columns.size(), this))
{
    setFeatures(QDockWidget::DockWidgetClosable);
    table_->setHorizontalHeaderLabels(columns);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setAlternatingRowColors(true);
    table_->horizontalHeader()->setDefaultSectionSize(76);
    table_->setColumnWidth(5, 110);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->verticalHeader()->setDefaultSectionSize(24);
    setWidget(table_);
    window.addDockWidget(Qt::BottomDockWidgetArea, this);
    window.resizeDocks({this}, {155}, Qt::Vertical);

    toolbar.addSeparator();
    toolbar.addAction(toggleViewAction());
    save_ = toolbar.addAction(tr("Export CSV"), this, &Measurements::exportCsv);
    save_->setShortcut(QKeySequence::Save);
    save_->setEnabled(false);
    clear_ = toolbar.addAction(tr("Clear list"), this, [this] {
        if (QMessageBox::question(this, tr("Clear measurements"),
                tr("Remove all measurements from the list?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
            table_->setRowCount(0);
            save_->setEnabled(false);
            clear_->setEnabled(false);
        }
    });
    clear_->setEnabled(false);
}

void Measurements::append(const QStringList& fields)
{
    Q_ASSERT(fields.size() == columns.size());
    const int row = table_->rowCount();
    table_->insertRow(row);
    for (int col = 0; col < fields.size(); ++col) {
        auto* item = new QTableWidgetItem(fields[col]);
        if (col == 0) {
            item->setToolTip(fields[col]);
        } else {
            item->setTextAlignment(Qt::AlignCenter);
        }
        table_->setItem(row, col, item);
    }
    table_->scrollToBottom();
    save_->setEnabled(true);
    clear_->setEnabled(true);
}

void Measurements::exportCsv()
{
    QFileDialog dialog(this, tr("Export CSV"), "measurements.csv", tr("CSV files (*.csv)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("csv");
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QSaveFile file(dialog.selectedFiles().first());
    const auto write = [&file](const QByteArray& bytes) {
        return file.write(bytes) == bytes.size();
    };
    bool ok = file.open(QIODevice::WriteOnly) && write("\xef\xbb\xbf" + csvRow(columns));
    for (int row = 0; ok && row < table_->rowCount(); ++row) {
        QStringList fields;
        for (int col = 0; col < table_->columnCount(); ++col) {
            fields << table_->item(row, col)->text();
        }
        ok = write(csvRow(fields));
    }
    if (!ok || !file.commit()) {
        QMessageBox::warning(this, tr("Cannot export CSV"), file.errorString());
    }
}

}  // namespace sonoview
