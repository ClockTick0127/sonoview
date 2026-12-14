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
#include <QMouseEvent>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <stdexcept>

namespace {
void record(const QString &line) {
    QFile out("checks.txt");
    if (out.open(QIODevice::Append))
        out.write(line.toUtf8() + '\n');
}

void require(bool condition, const char *description) {
    if (!condition)
        throw std::runtime_error(description);
}

template<class Condition>
void waitFor(Condition condition, const char *failure) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition()) {
        require(elapsed.elapsed() < 15000, failure);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(15);
    }
}

QAction *action(QMainWindow *window, const QString &label) {
    for (auto *a : window->findChildren<QAction*>())
        if (a->text() == label && a->isEnabled())
            return a;
    throw std::runtime_error("Missing or disabled viewer action");
}

void choose(QAction *a, const QString &path) {
    QTimer drive, limit;
    bool accepted = false;
    QObject::connect(&drive, &QTimer::timeout, [&] {
        auto *d = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!d) return;
        auto *edit = d->findChild<QLineEdit*>("fileNameEdit");
        if (!edit) return;
        edit->setFocus();
        edit->setText(path);
        if (d->selectedFiles() == QStringList{path}) {
            QMetaObject::invokeMethod(d, "accept", Qt::DirectConnection);
            accepted = d->result() == QDialog::Accepted;
        }
    });
    QObject::connect(&limit, &QTimer::timeout, [] {
        if (auto *d = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            d->reject();
    });
    drive.start(30);
    limit.start(10000);
    a->trigger();
    require(accepted, "File dialog did not accept exact path");
}

void click(QWidget *view, int x, int y) {
    const QPointF p(x + .5, y + .5);
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, p, view->mapToGlobal(p), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
    }
}

void verify() {
    QMainWindow *window = nullptr;
    for (auto *w : QApplication::topLevelWidgets())
        if (auto *main = qobject_cast<QMainWindow*>(w)) window = main;
    require(window && window->centralWidget(), "No main window");
    require(QGuiApplication::platformName() == qEnvironmentVariable("QT_QPA_PLATFORM"), "Expected Windows Qt platform");
    record(QGuiApplication::platformName() + " platform, Qt " + QString::fromLatin1(qVersion()));
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    auto *view = window->centralWidget();
    view->setFixedSize(800, 600);
    const auto demo = QCoreApplication::applicationDirPath() + "/demo/";
    choose(action(window, "Open image"), demo + "grid.dcm");
    waitFor([&]{ return window->windowTitle() == "#1 grid.dcm - SonoView"; }, "DICOM decode");
    QCoreApplication::processEvents();
    const auto original = view->grab().toImage();
    require(original.size() == QSize(800,600) && original.pixelColor(100,113).red() > 170 &&
            original.pixelColor(100,50).red() < 100, "Unexpected calibration grid pixels");
    record("PASS Open image -> grid.dcm, 800 x 600, reference pixels");
    QComboBox *filter = nullptr;
    for (auto *box : window->findChildren<QComboBox*>())
        if (box->findText("Gaussian") >= 0) filter = box;
    require(filter && filter->isEnabled(), "No filter selector");
    for (auto name : {"Gaussian", "Median (C++)", "Median (OpenCV)", "Bilateral"}) {
        filter->setCurrentText(name);
        waitFor([&]{return view->grab().toImage() != original;}, "Filter did not change pixels");
        action(window, "Restore original")->trigger();
        waitFor([&]{return view->grab().toImage() == original;}, "Original image mismatch");
        record(QString("PASS %1 changed pixels; restore exact").arg(name));
    }
    click(view,100,50);
    click(view,200,50);
    click(view,310,330);
    click(view,490,330);
    auto *table = window->findChild<QTableWidget*>();
    require(table && table->rowCount() == 2 && table->columnCount() == 7, "Measurement list");
    const QStringList rows{"#1 grid.dcm,100,50,200,50,100.000,px",
                           "#1 grid.dcm,310,330,490,330,36.567,mm"};
    for (int row = 0; row < 2; ++row) {
        QStringList fields;
        for (int col = 0; col < 7; ++col) {
            require(table->item(row, col), "Missing cell");
            fields << table->item(row, col)->text();
        }
        require(fields.join(',') == rows[row], "Measurement value or original coordinate mismatch");
        record("PASS " + fields.join(','));
    }
    const auto path = QDir::current().absoluteFilePath("result.csv");
    require(!QFile::exists(path), "Expected clean output directory");
    choose(action(window, "Export CSV"), path);
    QFile actual(path), expected(demo + "example.csv");
    require(actual.open(QIODevice::ReadOnly) && expected.open(QIODevice::ReadOnly)
            && actual.size() == 113 && actual.readAll() == expected.readAll(), "CSV byte mismatch");
    record("PASS Export CSV equals 113-byte example.csv");
    require(window->grab().save("viewer.png"), "Cannot capture measurement window");
    choose(action(window, "Open image"), demo + "viewer.png");
    waitFor([&]{return window->windowTitle() == "#2 viewer.png - SonoView";}, "PNG decode");
    require(table->rowCount() == 2, "Lost previous measurements");
    record("PASS PNG switch preserves both rows");
    require(window->close(), "Window refused close");
    record("PASS window close");
}
} // namespace

class ViewerCheck final : public QGenericPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QGenericPluginFactoryInterface_iid FILE "keys.json")
public:
    QObject *create(const QString &name, const QString &) override {
        if (name != "sonoviewcheck") return nullptr;
        QTimer::singleShot(0, qApp, [] {
            try {
                verify();
            } catch (const std::exception &e) {
                record(QString("FAIL ") + e.what());
                QCoreApplication::exit(1);
            }
        });
        return new QObject;
    }
};
#include "check.moc"
