#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QGenericPlugin>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <stdexcept>

#include <windows.h>

#include <psapi.h>


void sample(int cycle, qint64 ms)
{
    PROCESS_MEMORY_COUNTERS_EX m{};
    DWORD handles = 0;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m), sizeof m) ||
        !GetProcessHandleCount(GetCurrentProcess(), &handles))
        throw std::runtime_error("Process metrics failed");
    QFile f("cycles.csv");
    if (!f.open(QIODevice::Append))
        throw std::runtime_error("Cannot write samples");
    if (cycle == 0)
        f.write("cycle,ms,private_bytes,working_set,handles\n");
    f.write(
        QString("%1,%2,%3,%4,%5\n").arg(cycle).arg(ms).arg(m.PrivateUsage).arg(m.WorkingSetSize).arg(handles).toUtf8());
}
namespace
{
void record(const QString &line)
{
    QFile out("checks.txt");
    if (out.open(QIODevice::Append))
        out.write(line.toUtf8() + '\n');
}

void require(bool condition, const char *description)
{
    if (!condition)
        throw std::runtime_error(description);
}

template <class Condition> void waitFor(Condition condition, const char *failure)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition())
    {
        require(elapsed.elapsed() < 15000, failure);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(15);
    }
}

QAction *action(QMainWindow *window, const QString &label)
{
    for (auto *a : window->findChildren<QAction *>())
        if (a->text() == label && a->isEnabled())
            return a;
    throw std::runtime_error("Missing or disabled viewer action");
}

void choose(QAction *a, const QString &path)
{
    QTimer drive, limit;
    bool accepted = false;
    QObject::connect(&drive, &QTimer::timeout, [&] {
        auto *d = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!d)
            return;
        auto *edit = d->findChild<QLineEdit *>("fileNameEdit");
        if (!edit)
            return;
        edit->setFocus();
        edit->setText(path);
        if (d->selectedFiles() == QStringList{path})
        {
            QMetaObject::invokeMethod(d, "accept", Qt::DirectConnection);
            accepted = d->result() == QDialog::Accepted;
        }
    });
    QObject::connect(&limit, &QTimer::timeout, [] {
        if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
            d->reject();
    });
    drive.start(30);
    limit.start(10000);
    a->trigger();
    require(accepted, "File dialog did not accept exact path");
}

void click(QWidget *view, int x, int y)
{
    const QPointF p(x + .5, y + .5);
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
        QMouseEvent e(type, p, view->mapToGlobal(p), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
    }
}

void verify()
{
    QMainWindow *window = nullptr;
    for (auto *w : QApplication::topLevelWidgets())
        if (auto *main = qobject_cast<QMainWindow *>(w))
            window = main;
    require(window && window->centralWidget(), "No main window");
    require(QGuiApplication::platformName() == "offscreen", "Expected offscreen Qt platform");
    record("Offscreen platform, Qt " + QString::fromLatin1(qVersion()));
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    auto *view = window->centralWidget();
    view->setFixedSize(800, 600);
    const auto demo = QCoreApplication::applicationDirPath() + "/demo/";
    const int seconds = qEnvironmentVariableIntValue("SOAK_SECONDS");
    const auto mode = qEnvironmentVariable("SOAK_MODE", "full");
    record("Mode " + mode);
    const bool filtersOnly = mode == "filters" || mode == "pixels";
    QAction dialogOnly;
    QObject::connect(&dialogOnly, &QAction::triggered, window, [window] {
        QFileDialog::getOpenFileName(window, "Open image", {},
                                     "Images (*.dcm *.dicom *.png *.jpg *.jpeg);;All files (*)");
    });
    QAction saveOnly;
    QObject::connect(&saveOnly, &QAction::triggered, window, [window] {
        QFileDialog dialog(window, "Export CSV", "measurements.csv", "CSV files (*.csv)");
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("csv");
        dialog.exec();
    });
    require(seconds > 0 && seconds <= 86400, "Invalid duration");
    QElapsedTimer timer;
    timer.start();
    sample(0, 0);
    int cycle = 0;
    do
    {
        ++cycle;
        if (mode == "confirm")
        {
            QTimer::singleShot(30, [] {
                if (auto *d = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                    d->button(QMessageBox::Yes)->click();
            });
            require(QMessageBox::question(window, "Clear measurements", "Remove all measurements from the list?",
                     QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes, "Confirmation failed");
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            sample(cycle, timer.elapsed());
            continue;
        }
        if (mode == "dialogs")
        {
            choose(&dialogOnly, demo + "grid.dcm");
            choose(&saveOnly, QDir::current().absoluteFilePath("result.csv"));
            choose(&dialogOnly, demo + "viewer.png");
            require(window->windowTitle() == "SonoView", "Unexpected image load in control");
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            sample(cycle, timer.elapsed());
            continue;
        }
        const auto id = QString("#%1").arg(filtersOnly ? 1 : 2 * cycle - 1);
        if (!filtersOnly || cycle == 1)
            choose(action(window, "Open image"), demo + "grid.dcm");
        waitFor([&] { return window->windowTitle() == id + " grid.dcm - SonoView"; }, "DICOM decode");
        QCoreApplication::processEvents();
        const auto original = view->grab().toImage();
        require(original.size() == QSize(800, 600) && original.pixelColor(100, 113).red() > 170 &&
                    original.pixelColor(100, 50).red() < 100,
                "Unexpected calibration grid pixels");

        QComboBox *filter = nullptr;
        for (auto *box : window->findChildren<QComboBox *>())
            if (box->findText("Gaussian") >= 0)
                filter = box;
        require(filter && filter->isEnabled(), "No filter selector");
        for (auto name : {"Gaussian", "Median (C++)", "Median (OpenCV)", "Bilateral"})
        {
            filter->setCurrentText(name);
            waitFor([&] { return view->grab().toImage() != original; }, "Filter did not change pixels");
            action(window, "Restore original")->trigger();
            waitFor([&] { return view->grab().toImage() == original; }, "Original image mismatch");
        }
        if (mode == "pixels")
        {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            sample(cycle, timer.elapsed());
            continue;
        }
        click(view, 100, 50);
        click(view, 200, 50);
        click(view, 310, 330);
        click(view, 490, 330);
        auto *table = window->findChild<QTableWidget *>();
        require(table && table->rowCount() == 2 && table->columnCount() == 7, "Measurement list");
        const QStringList rows{id + " grid.dcm,100,50,200,50,100.000,px", id + " grid.dcm,310,330,490,330,36.567,mm"};
        for (int row = 0; row < 2; ++row)
        {
            QStringList fields;
            for (int col = 0; col < 7; ++col)
            {
                require(table->item(row, col), "Missing cell");
                fields << table->item(row, col)->text();
            }
            require(fields.join(',') == rows[row], "Measurement value or original coordinate mismatch");
        }
        if (!filtersOnly)
        {
            const auto path = QDir::current().absoluteFilePath("result.csv");
            require(!QFile::exists(path), "Expected clean output directory");
            choose(action(window, "Export CSV"), path);
            QFile actual(path), expected(demo + "example.csv");
            require(actual.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly) &&
                        actual.readAll() == expected.readAll().replace("#1 grid.dcm", id.toUtf8() + " grid.dcm"),
                    "CSV byte mismatch");
            require(actual.remove(), "Remove temporary CSV");

            choose(action(window, "Open image"), demo + "viewer.png");
            waitFor([&] { return window->windowTitle() == QString("#%1 viewer.png - SonoView").arg(2 * cycle); },
                    "PNG decode");
            require(table->rowCount() == 2, "Lost previous measurements");
        }

        QTimer::singleShot(30, [] {
            if (auto *d = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                d->button(QMessageBox::Yes)->click();
        });
        action(window, "Clear list")->trigger();
        require(table->rowCount() == 0, "List did not clear");
        if (filtersOnly)
            action(window, "Clear measurement")->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        sample(cycle, timer.elapsed());
    } while (timer.elapsed() < seconds * 1000LL);
    record(QString("PASS cycles %1").arg(cycle));
    require(window->close(), "Window refused close");
    record("PASS window close");
}
} // namespace

class ViewerCheck final : public QGenericPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QGenericPluginFactoryInterface_iid FILE "keys.json")
  public:
    QObject *create(const QString &name, const QString &) override
    {
        if (name != "sonoviewcheck")
            return nullptr;
        QTimer::singleShot(0, qApp, [] {
            try
            {
                verify();
            }
            catch (const std::exception &e)
            {
                record(QString("FAIL ") + e.what());
                QCoreApplication::exit(1);
            }
        });
        return new QObject;
    }
};
#include "check.moc"
