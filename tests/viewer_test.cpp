#include "filters.h"
#include "image.h"
#include "viewer.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dcpixel.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmdata/dcuid.h>

#include <QAbstractButton>
#include <QAction>
#include <QDir>
#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QSemaphore>
#include <QSignalSpy>
#include <QMouseEvent>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <stdexcept>
#include <vector>

namespace {

constexpr int imageWidth = 800;
constexpr int imageHeight = 600;
const QColor rasterColor(44, 118, 188);
const QPoint impulse(500, 300);

void checkDicom(const OFCondition& result)
{
    if (result.bad()) {
        throw std::runtime_error(result.text());
    }
}

void writeDicom(const QString& path, bool demo = false)
{
    DcmFileFormat file;
    auto& dataset = *file.getDataset();
    checkDicom(dataset.putAndInsertString(DCM_SOPClassUID, UID_UltrasoundImageStorage));
    checkDicom(dataset.putAndInsertString(DCM_SOPInstanceUID, "2.25.8421906012040965298722339061"));
    checkDicom(dataset.putAndInsertString(DCM_Modality, "US"));
    checkDicom(dataset.putAndInsertString(DCM_PhotometricInterpretation, "MONOCHROME2"));
    checkDicom(dataset.putAndInsertUint16(DCM_Columns, imageWidth));
    checkDicom(dataset.putAndInsertUint16(DCM_Rows, imageHeight));
    checkDicom(dataset.putAndInsertUint16(DCM_SamplesPerPixel, 1));
    checkDicom(dataset.putAndInsertUint16(DCM_BitsAllocated, 8));
    checkDicom(dataset.putAndInsertUint16(DCM_BitsStored, 8));
    checkDicom(dataset.putAndInsertUint16(DCM_HighBit, 7));
    checkDicom(dataset.putAndInsertUint16(DCM_PixelRepresentation, 0));

    DcmItem* region = nullptr;
    checkDicom(dataset.findOrCreateSequenceItem(DCM_SequenceOfUltrasoundRegions, region, 0));
    checkDicom(region->putAndInsertUint16(DCM_RegionSpatialFormat, 1));
    checkDicom(region->putAndInsertUint16(DCM_PhysicalUnitsXDirection, 3));
    checkDicom(region->putAndInsertUint16(DCM_PhysicalUnitsYDirection, 3));
    checkDicom(region->putAndInsertUint32(DCM_RegionLocationMinX0, 2));
    checkDicom(region->putAndInsertUint32(DCM_RegionLocationMinY0, 113));
    checkDicom(region->putAndInsertUint32(DCM_RegionLocationMaxX1, imageWidth - 1));
    checkDicom(region->putAndInsertUint32(DCM_RegionLocationMaxY1, imageHeight - 1));
    constexpr double centimetresPerPixel = 0.020315;
    checkDicom(region->putAndInsertFloat64(DCM_PhysicalDeltaX, centimetresPerPixel));
    checkDicom(region->putAndInsertFloat64(DCM_PhysicalDeltaY, centimetresPerPixel));

    std::vector<Uint8> pixels(imageWidth * imageHeight, 80);
    pixels[impulse.y() * imageWidth + impulse.x()] = 176;
    if (demo) {
        // A synthetic calibration grid with speckle for comparing the smoothing filters.
        std::mt19937 random(42);
        for (int y = 0; y < imageHeight; ++y) {
            for (int x = 0; x < imageWidth; ++x) {
                const double r = std::hypot(x - 400., y - 330.);
                int level = y < 113 ? 22 : 55;
                if (r < 160) level = 110;
                if (r < 90) level = 35;
                if (std::abs(r - 90) < 2 || std::abs(r - 160) < 2) level = 215;
                if (x % 50 == 0 || y % 50 == 0) level += 18;
                if (y == 113) level = 215;
                pixels[y * imageWidth + x] = level + static_cast<int>(random() % 41) - 20;
            }
        }
    }
    auto pixelData = std::make_unique<DcmPixelData>(DcmTag(DCM_PixelData, EVR_OB));
    checkDicom(pixelData->putUint8Array(pixels.data(), static_cast<unsigned long>(pixels.size())));
    checkDicom(dataset.insert(pixelData.get()));
    pixelData.release();
#if defined(_WIN32) && defined(WIDE_CHAR_FILE_IO_FUNCTIONS)
    const OFFilename filename(path.toStdWString().c_str());
#else
    const OFFilename filename(QFile::encodeName(path).constData());
#endif
    checkDicom(file.saveFile(filename, EXS_LittleEndianExplicit));
}

bool writeOrientedJpeg(const QString& path, const QByteArray& jpeg, int orientation)
{
    // APP1, Exif identifier, and a little-endian TIFF IFD with one SHORT orientation entry.
    auto exif = QByteArray::fromHex(
        "ffe1002245786966000049492a0008000000010012010300010000000100000000000000");
    exif[28] = static_cast<char>(orientation);
    auto encoded = jpeg;
    encoded.insert(2, exif);
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(encoded) == encoded.size();
}

QAction* findAction(QMainWindow& window, const QString& text)
{
    for (auto* action : window.findChildren<QAction*>()) {
        if (action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

QSlider* findSlider(QMainWindow& window, const QString& labelText)
{
    for (auto* label : window.findChildren<QLabel*>()) {
        if (label->text() == labelText) {
            return qobject_cast<QSlider*>(label->buddy());
        }
    }
    return nullptr;
}

void showViewer(QMainWindow& window, QSize viewport = {imageWidth, imageHeight})
{
    sonoview::configureViewer(window, {});
    window.centralWidget()->setFixedSize(viewport);
    window.show();
    QCoreApplication::processEvents();
}

// The non-native dialog can still be populating its directory on the first tick.
// Retry until the dialog accepts this exact file, independently of decoding.
bool chooseFile(QAction* action, const QString& path)
{
    if (!action || !action->isEnabled()) {
        return false;
    }
    bool accepted = false;
    QTimer picker;
    QObject::connect(&picker, &QTimer::timeout, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            return;
        }
        if (dialog->acceptMode() == QFileDialog::AcceptOpen) {
            dialog->selectNameFilter("All files (*)");
        }
        // selectFile() may leave the focused file-name editor unchanged.
        // Enter the absolute path explicitly, including when the drives differ.
        auto* editor = dialog->findChild<QLineEdit*>("fileNameEdit");
        if (!editor) {
            qWarning("Cannot locate the non-native file-name editor");
            dialog->reject();
            return;
        }
        editor->setFocus();
        editor->setText(path);
        if (dialog->selectedFiles() == QStringList{path}) {
            QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            accepted = dialog->result() == QDialog::Accepted;
        }
    });
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, [] {
        qWarning("File dialog did not accept the requested path");
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            dialog->reject();
        }
    });
    picker.start(10);
    timeout.start(5000);
    action->trigger();
    return accepted;
}

bool openImage(QMainWindow& window, const QString& path, bool waitForLoad = true)
{
    QSignalSpy opened(window.centralWidget(), SIGNAL(imageOpened()));
    QSignalSpy failed(window.centralWidget(), SIGNAL(imageOpenFailed(QString,bool)));
    QTimer warnings;
    QObject::connect(&warnings, &QTimer::timeout, [] {
        if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            warning->reject();
        }
    });
    warnings.start(10);
    if (!chooseFile(findAction(window, "Open image"), path)) {
        return false;
    }
    if (!waitForLoad) {
        return true;
    }
    if (!QTest::qWaitFor([&] { return !opened.isEmpty() || !failed.isEmpty(); }, 5000)) {
        qWarning("No image load completion signal after file selection");
        return false;
    }
    return opened.count() == 1 && failed.isEmpty();
}

QPointF pixelCenter(QPoint pixel)
{
    return QPointF(pixel) + QPointF(0.5, 0.5);
}

void mouse(QWidget& view, QEvent::Type type, QPointF position,
           Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent event(type, position, view.mapToGlobal(position), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(&view, &event);
}

QString measure(QMainWindow& window, QPointF first, QPointF second)
{
    findAction(window, "Clear measurement")->trigger();
    auto& view = *window.centralWidget();
    for (const auto position : {first, second}) {
        mouse(view, QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
        mouse(view, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
    }
    return window.statusBar()->currentMessage();
}

class BlockingThreadPool {
public:
    explicit BlockingThreadPool(QThreadPool& pool)
        : pool_(pool), maximum_(pool.maxThreadCount()), gate_(std::make_shared<QSemaphore>())
    {
        pool_.setMaxThreadCount(1);
        pool_.start([gate = gate_] { gate->acquire(); });
    }

    ~BlockingThreadPool() { release(); }

    void release()
    {
        if (gate_) {
            gate_->release();
            gate_.reset();
            pool_.setMaxThreadCount(maximum_);
        }
    }

private:
    Q_DISABLE_COPY(BlockingThreadPool)
    QThreadPool& pool_;
    int maximum_;
    std::shared_ptr<QSemaphore> gate_;
};

const QString insideDistance = "Distance  2.873 mm    |    (100, 200) to (110, 210)";
const QString outsideDistance = "Distance  14.142 px    |    (1, 200) to (11, 210)";
const QString rasterDistance = "Distance  14.142 px    |    (100, 200) to (110, 210)";

}  // namespace

class ViewerTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void fileLoading_data();
    void fileLoading();
    void latestImageLoad_data();
    void latestImageLoad();
    void imageLoadWhileFiltering();
    void jpegOrientation_data();
    void jpegOrientation();
    void navigationMeasurements();
    void measurementBoundaries();
    void measurementExport();
    void calibrationAccuracy();
    void dicomSeries();
    void demoFiles();
    void restoreOriginal_data();
    void restoreOriginal();
    void filterAlgorithms();
    void highDepthBilateralTransparency();
    void medianEquivalence_data();
    void medianEquivalence();
    void filterWorkflow_data();
    void filterWorkflow();

private:
    QTemporaryDir fixtures_;
    QByteArray jpeg_;
};

void ViewerTest::initTestCase()
{
    QVERIFY(fixtures_.isValid());
    QImage image(imageWidth, imageHeight, QImage::Format_RGB32);
    image.fill(rasterColor);
    image.setPixelColor(impulse, QColor(180, 210, 230));
    QVERIFY(image.save(fixtures_.filePath("raster.png"), "PNG"));
    QBuffer buffer(&jpeg_);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&buffer, "JPEG", 95));
    buffer.close();
    QVERIFY(writeOrientedJpeg(fixtures_.filePath("raster.jpg"), jpeg_, 1));
    try {
        writeDicom(fixtures_.filePath("ultrasound.dcm"));
    } catch (const std::exception& error) {
        QFAIL(error.what());
    }
}

void ViewerTest::fileLoading_data()
{
    QTest::addColumn<QString>("fixture");
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QColor>("expectedColor");
    QTest::newRow("PNG with a JPEG suffix") << QString("raster.png") << QString("png.jpg") << rasterColor;
    QTest::newRow("JPEG without a suffix") << QString("raster.jpg") << QString("jpeg") << rasterColor;
    QTest::newRow("DICOM with a PNG suffix") << QString("ultrasound.dcm") << QString("dicom.png")
                                           << QColor(80, 80, 80);
}

void ViewerTest::fileLoading()
{
    QFETCH(QString, fixture);
    QFETCH(QString, fileName);
    QFETCH(QColor, expectedColor);
    const auto path = fixtures_.filePath(fileName);
    QVERIFY(QFile::copy(fixtures_.filePath(fixture), path));

    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, path));
    const auto pixel = window.centralWidget()->grab().toImage().pixelColor(500, 100);
    QVERIFY(std::abs(pixel.red() - expectedColor.red()) <= 3);
    QVERIFY(std::abs(pixel.green() - expectedColor.green()) <= 3);
    QVERIFY(std::abs(pixel.blue() - expectedColor.blue()) <= 3);
}

void ViewerTest::latestImageLoad_data()
{
    QTest::addColumn<bool>("obsoleteFails");
    QTest::newRow("superseded image") << false;
    QTest::newRow("superseded error") << true;
}

void ViewerTest::latestImageLoad()
{
    QFETCH(bool, obsoleteFails);
    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, fixtures_.filePath("ultrasound.dcm")));
    const auto first = pixelCenter({100, 200});
    const auto second = pixelCenter({110, 210});
    QCOMPARE(measure(window, first, second), insideDistance);
    const auto previous = window.centralWidget()->grab().toImage();

    const auto invalidPath = fixtures_.filePath("broken.jpg");
    QFile invalid(invalidPath);
    QVERIFY(invalid.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(invalid.write("not an image"), qint64(12));
    invalid.close();

    auto* pool = qApp->findChild<QThreadPool*>("sonoviewImageLoadPool", Qt::FindDirectChildrenOnly);
    QVERIFY(pool);
    QVERIFY(pool->waitForDone(5000));
    BlockingThreadPool blocker(*pool);

    QSignalSpy opened(window.centralWidget(), SIGNAL(imageOpened()));
    QVERIFY(opened.isValid());
    QSignalSpy failed(window.centralWidget(), SIGNAL(imageOpenFailed(QString,bool)));
    QVERIFY(failed.isValid());
    // Close any warning so that a leaked superseded error fails the test instead of blocking it.
    QTimer warnings;
    QObject::connect(&warnings, &QTimer::timeout, &window, [] {
        if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            warning->reject();
        }
    });

    const auto obsolete = obsoleteFails ? invalidPath : fixtures_.filePath("raster.jpg");
    QVERIFY(openImage(window, obsolete, false));
    QVERIFY(openImage(window, fixtures_.filePath("raster.png"), false));
    auto* indicator = window.statusBar()->findChild<QLabel*>("imageLoadingIndicator");
    QVERIFY(indicator && !indicator->isHidden());
    QCOMPARE(window.centralWidget()->grab().toImage(), previous);
    QCOMPARE(window.statusBar()->currentMessage(), insideDistance);

    warnings.start(10);
    blocker.release();
    QTRY_VERIFY_WITH_TIMEOUT(indicator->isHidden(), 5000);
    QVERIFY(pool->waitForDone(5000));
    QCoreApplication::processEvents();
    QCOMPARE(opened.count(), 1);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(window.centralWidget()->grab().toImage().pixelColor(500, 100), rasterColor);
    QCOMPARE(measure(window, first, second), rasterDistance);
    warnings.stop();

    const auto lastImage = window.centralWidget()->grab().toImage();
    QVERIFY(!openImage(window, invalidPath));
    QCOMPARE(failed.count(), 1);
    QCOMPARE(opened.count(), 1);
    QCOMPARE(window.centralWidget()->grab().toImage(), lastImage);
    QCOMPARE(window.statusBar()->currentMessage(), rasterDistance);
}

void ViewerTest::imageLoadWhileFiltering()
{
    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, fixtures_.filePath("ultrasound.dcm")));
    auto* brightness = findSlider(window, "&Brightness");
    QVERIFY(brightness);

    auto* appearancePool = QThreadPool::globalInstance();
    QVERIFY(appearancePool->waitForDone(5000));
    BlockingThreadPool blocker(*appearancePool);
    brightness->setValue(50);

    QVERIFY(openImage(window, fixtures_.filePath("raster.png")));
    const auto loaded = window.centralWidget()->grab().toImage();
    QCOMPARE(loaded.pixelColor(500, 100), rasterColor);
    QCOMPARE(brightness->value(), 0);

    blocker.release();
    QVERIFY(appearancePool->waitForDone(5000));
    QCoreApplication::processEvents();
    QCOMPARE(window.centralWidget()->grab().toImage(), loaded);
}

void ViewerTest::jpegOrientation_data()
{
    QTest::addColumn<int>("orientation");
    QTest::addColumn<QPoint>("first");
    QTest::addColumn<QPoint>("second");
    QTest::newRow("normal") << 1 << QPoint(5, 7) << QPoint(15, 17);
    QTest::newRow("mirror horizontal") << 2 << QPoint(794, 7) << QPoint(784, 17);
    QTest::newRow("rotate 180") << 3 << QPoint(794, 592) << QPoint(784, 582);
    QTest::newRow("mirror vertical") << 4 << QPoint(5, 592) << QPoint(15, 582);
    QTest::newRow("transpose") << 5 << QPoint(7, 5) << QPoint(17, 15);
    QTest::newRow("rotate 90 clockwise") << 6 << QPoint(592, 5) << QPoint(582, 15);
    QTest::newRow("transverse") << 7 << QPoint(592, 794) << QPoint(582, 784);
    QTest::newRow("rotate 90 counterclockwise") << 8 << QPoint(7, 794) << QPoint(17, 784);
}

void ViewerTest::jpegOrientation()
{
    QFETCH(int, orientation);
    QFETCH(QPoint, first);
    QFETCH(QPoint, second);
    const auto path = fixtures_.filePath(QString("orientation-%1.jpg").arg(orientation));
    QVERIFY(writeOrientedJpeg(path, jpeg_, orientation));
    QMainWindow window;
    showViewer(window, orientation >= 5 ? QSize(imageHeight, imageWidth) : QSize(imageWidth, imageHeight));
    QVERIFY(openImage(window, path));
    QCOMPARE(measure(window, pixelCenter(first), pixelCenter(second)),
             QString("Distance  14.142 px    |    (5, 7) to (15, 17)"));
}

void ViewerTest::navigationMeasurements()
{
    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, fixtures_.filePath("ultrasound.dcm")));
    const auto firstInside = pixelCenter({100, 200});
    const auto secondInside = pixelCenter({110, 210});
    const auto firstOutside = pixelCenter({1, 200});
    const auto secondOutside = pixelCenter({11, 210});
    QCOMPARE(measure(window, firstOutside, secondOutside), outsideDistance);
    QCOMPARE(measure(window, firstInside, secondInside), insideDistance);

    auto& view = *window.centralWidget();
    const QPointF anchor(55.5, 205.5);
    QWheelEvent wheel(anchor, view.mapToGlobal(anchor), {}, QPoint(0, 480), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&view, &wheel);
    const QPointF dragStart(300, 250);
    const QPointF drag(59, 64);
    mouse(view, QEvent::MouseButtonPress, dragStart, Qt::RightButton, Qt::RightButton);
    mouse(view, QEvent::MouseMove, dragStart + drag, Qt::NoButton, Qt::RightButton);
    mouse(view, QEvent::MouseButtonRelease, dragStart + drag, Qt::RightButton, Qt::NoButton);

    constexpr double zoom = 2.0736; // Four standard wheel increments at 1.2x each.
    const auto mapped = [&](QPointF point) { return anchor + (point - anchor) * zoom + drag; };
    QCOMPARE(window.statusBar()->currentMessage(), insideDistance);
    QCOMPARE(view.grab().toImage().pixelColor(mapped(firstInside).toPoint()), QColor(100, 225, 240));
    QCOMPARE(measure(window, mapped(firstInside), mapped(secondInside)), insideDistance);
    QCOMPARE(measure(window, mapped(firstOutside), mapped(secondOutside)), outsideDistance);

    QVERIFY(openImage(window, fixtures_.filePath("raster.png")));
    QCOMPARE(measure(window, firstInside, secondInside), rasterDistance);
}

void ViewerTest::measurementBoundaries()
{
    QImage image(9, 7, QImage::Format_RGB32);
    image.fill(rasterColor);
    const auto path = fixtures_.filePath("click-boundary.png");
    QVERIFY(image.save(path, "PNG"));

    QMainWindow window;
    showViewer(window, {400, 300});
    QVERIFY(openImage(window, path));
    auto& view = *window.centralWidget();

    constexpr double scale = 300.0 / 7;
    const double right = (200 - 4.5 * scale) + 9 * scale;
    const QPointF imageEdge(right, 150);
    mouse(view, QEvent::MouseButtonPress, imageEdge, Qt::LeftButton, Qt::LeftButton);
    mouse(view, QEvent::MouseButtonRelease, imageEdge, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(window.statusBar()->currentMessage(), QString("Select two points on the image"));

    const QPointF lastColumn(std::nextafter(right, 0.0), 150);
    QCOMPARE(measure(window, lastColumn, {200, 150}),
             QString("Distance  4.000 px    |    (8, 3) to (4, 3)"));

    findAction(window, "Clear measurement")->trigger();
    const auto original = view.grab().toImage();
    const QPointF dragStart(30, 30);
    mouse(view, QEvent::MouseButtonPress, dragStart, Qt::RightButton, Qt::RightButton);
    view.setFixedWidth(0);
    QCOMPARE(view.width(), 0);

    QWheelEvent wheel(dragStart, view.mapToGlobal(dragStart), {}, QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&view, &wheel);
    QVERIFY(!wheel.isAccepted());
    mouse(view, QEvent::MouseMove, dragStart, Qt::NoButton, Qt::RightButton);
    mouse(view, QEvent::MouseButtonRelease, dragStart, Qt::RightButton, Qt::NoButton);
    view.setFixedWidth(400);
    QCoreApplication::processEvents();
    QCOMPARE(view.grab().toImage(), original);
    QCOMPARE(measure(window, lastColumn, {200, 150}),
             QString("Distance  4.000 px    |    (8, 3) to (4, 3)"));
}

void ViewerTest::measurementExport()
{
    QMainWindow window;
    showViewer(window);
    auto* table = window.findChild<QTableWidget*>();
    auto* save = findAction(window, "Export CSV");
    auto* clear = findAction(window, "Clear list");
    QVERIFY(table && save && clear);
    QVERIFY(!save->isEnabled() && !clear->isEnabled());
    const QString name = QString::fromUtf8(u8"\uac80\uc0ac,01.dcm");
    const auto path = fixtures_.filePath(name);
    QVERIFY(QFile::copy(fixtures_.filePath("ultrasound.dcm"), path));
    QVERIFY(openImage(window, path));
    QCOMPARE(measure(window, pixelCenter({100, 200}), pixelCenter({110, 210})), insideDistance);
    QCOMPARE(measure(window, pixelCenter({1, 200}), pixelCenter({11, 210})), outsideDistance);
    findAction(window, "Clear measurement")->trigger();
    QCOMPARE(table->rowCount(), 2);
    QVERIFY(save->isEnabled() && clear->isEnabled());

    const auto jpeg = fixtures_.filePath("rotated.jpg");
    QVERIFY(writeOrientedJpeg(jpeg, jpeg_, 3));
    QVERIFY(openImage(window, jpeg));
    QFile broken(fixtures_.filePath("bad.dcm"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("broken");
    broken.close();
    QVERIFY(!openImage(window, broken.fileName()));
    measure(window, pixelCenter({794, 592}), pixelCenter({784, 582}));
    QCOMPARE(table->rowCount(), 3);
    const QList<QStringList> expected{
        {"#1 " + name, "100", "200", "110", "210", "2.873", "mm"},
        {"#1 " + name, "1", "200", "11", "210", "14.142", "px"},
        {"#2 rotated.jpg", "5", "7", "15", "17", "14.142", "px"}};
    QByteArray bytes = "\xef\xbb\xbfImage,X1,Y1,X2,Y2,Distance,Unit\r\n";
    for (int row = 0; row < expected.size(); ++row) {
        auto fields = expected[row];
        for (int col = 0; col < fields.size(); ++col) {
            QCOMPARE(table->item(row, col)->text(), fields[col]);
        }
        if (row < 2) {
            fields[0] = "\"" + fields[0] + "\"";
        }
        bytes += fields.join(',').toUtf8() + "\r\n";
    }
    const auto output = fixtures_.filePath("results.csv");
    QVERIFY(chooseFile(save, output));
    QFile csv(output);
    QVERIFY(csv.open(QIODevice::ReadOnly));
    QCOMPARE(csv.readAll(), bytes);
    QTimer::singleShot(0, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            box->button(QMessageBox::Yes)->click();
        }
    });
    clear->trigger();
    QCOMPARE(table->rowCount(), 0);
    QVERIFY(!save->isEnabled() && !clear->isEnabled());
}

void ViewerTest::calibrationAccuracy()
{
    const sonoview::CalibrationRegion region{{2, 3}, {5, 7}, 2., 2.5};
    const auto distance = sonoview::measure({region}, {2, 3}, {5, 7});
    QVERIFY(distance.inMillimetres);
    QCOMPARE(distance.value, std::hypot(6., 10.));
    const sonoview::CalibrationRegion other{{0, 0}, {8, 8}, 1., 1.};
    const auto ambiguous = sonoview::measure({region, other}, {2, 3}, {5, 7});
    QVERIFY(!ambiguous.inMillimetres);
    QCOMPARE(ambiguous.value, 5.);
    QCOMPARE(sonoview::measure({}, {7, 8}, {7, 8}).value, 0.);
}

void ViewerTest::dicomSeries()
{
    const auto path = qEnvironmentVariable("SONOVIEW_CASES");
    if (path.isEmpty()) {
        QSKIP("Set SONOVIEW_CASES to the private DICOM test directory");
    }
    const QDir cases(path);
    const auto supported = cases.entryInfoList({"0-*.dcm"}, QDir::Files);
    const auto unsupported = cases.entryInfoList({"3-*.dcm"}, QDir::Files);
    QVERIFY(supported.size() >= 30);
    QVERIFY(!unsupported.isEmpty());
    QMainWindow window;
    showViewer(window);
    QSignalSpy failed(window.centralWidget(), SIGNAL(imageOpenFailed(QString,bool)));
    for (int pass = 1; pass <= 3; ++pass) {
        for (const auto& file : supported) {
            QVERIFY(openImage(window, file.absoluteFilePath()));
            QVERIFY(window.windowTitle().endsWith(file.fileName() + " - SonoView"));
            QVERIFY(!window.centralWidget()->grab().isNull());
        }
        qInfo() << "pass" << pass << "loaded" << supported.size();
    }
    QVERIFY(failed.isEmpty());
    const auto previous = window.centralWidget()->grab().toImage();
    const auto title = window.windowTitle();
    for (const auto& file : unsupported) {
        QVERIFY(!openImage(window, file.absoluteFilePath()));
        QCOMPARE(failed.count(), 1);
        QVERIFY(failed.takeFirst().at(1).toBool());
        QCOMPARE(window.windowTitle(), title);
        QCOMPARE(window.centralWidget()->grab().toImage(), previous);
    }
    QFile truncated(fixtures_.filePath("truncated.dcm"));
    QFile source(supported.first().absoluteFilePath());
    QVERIFY(source.open(QIODevice::ReadOnly));
    QVERIFY(truncated.open(QIODevice::WriteOnly));
    QCOMPARE(truncated.write(source.read(160)), 160);
    truncated.close();
    QVERIFY(!openImage(window, truncated.fileName()));
    QCOMPARE(failed.count(), 1);
    QVERIFY(!failed.takeFirst().at(1).toBool());
    QCOMPARE(window.centralWidget()->grab().toImage(), previous);
    qInfo() << "unsupported" << unsupported.size() << "truncated" << 1;
}

void ViewerTest::demoFiles()
{
    const auto path = qEnvironmentVariable("SONOVIEW_DEMO");
    if (path.isEmpty()) {
        QSKIP("Set SONOVIEW_DEMO to an empty output directory for the synthetic demo");
    }
    const QDir output(path);
    QVERIFY(output.isEmpty());
    const auto sample = output.filePath("grid.dcm");
    writeDicom(sample, true);
    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, sample));
    auto* filter = window.findChild<QComboBox*>();
    QVERIFY(filter);
    filter->setCurrentText("Gaussian");
    QCOMPARE(filter->currentText(), QString("Gaussian"));
    QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
    QCoreApplication::processEvents();
    measure(window, pixelCenter({100, 50}), pixelCenter({200, 50}));
    measure(window, pixelCenter({310, 330}), pixelCenter({490, 330}));
    QVERIFY(chooseFile(findAction(window, "Export CSV"), output.filePath("example.csv")));
    window.centralWidget()->setMinimumSize(400, 300);
    window.centralWidget()->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    window.resize(1060, 840);
    QCoreApplication::processEvents();
    QVERIFY(window.grab().save(output.filePath("viewer.png")));
}

void ViewerTest::restoreOriginal_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QString>("distance");
    QTest::newRow("PNG") << QString("raster.png") << rasterDistance;
    QTest::newRow("JPEG") << QString("raster.jpg") << rasterDistance;
    QTest::newRow("DICOM") << QString("ultrasound.dcm") << insideDistance;
}

void ViewerTest::restoreOriginal()
{
    QFETCH(QString, fileName);
    QFETCH(QString, distance);
    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, fixtures_.filePath(fileName)));
    auto& view = *window.centralWidget();
    const auto first = pixelCenter({100, 200});
    const auto second = pixelCenter({110, 210});
    QCOMPARE(measure(window, first, second), distance);
    const auto original = view.grab().toImage();
    const QPoint probe(500, 100);
    const auto color = original.pixelColor(probe);

    auto* brightness = findSlider(window, "&Brightness");
    auto* contrast = findSlider(window, "&Contrast");
    auto* restore = findAction(window, "Restore original");
    QVERIFY(brightness && contrast && restore);
    QVERIFY(!restore->isEnabled());
    brightness->setValue(20);
    const auto brighten = [](int channel) { return std::min(channel + 51, 255); };
    const QColor brighter(brighten(color.red()), brighten(color.green()), brighten(color.blue()));
    QTRY_COMPARE_WITH_TIMEOUT(view.grab().toImage().pixelColor(probe), brighter, 5000);
    contrast->setValue(50);
    QTRY_VERIFY_WITH_TIMEOUT(view.grab().toImage().pixelColor(probe) != brighter, 5000);
    QCOMPARE(window.statusBar()->currentMessage(), distance);
    QCOMPARE(measure(window, first, second), distance);

    brightness->setValue(-20);
    restore->trigger();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
    QCoreApplication::processEvents();
    QCOMPARE(brightness->value(), 0);
    QCOMPARE(contrast->value(), 0);
    QVERIFY(!restore->isEnabled());
    QCOMPARE(view.grab().toImage(), original);
    QCOMPARE(window.statusBar()->currentMessage(), distance);
}

void ViewerTest::filterAlgorithms()
{
    QImage source(9, 9, QImage::Format_Grayscale8);
    source.fill(40);
    source.scanLine(4)[4] = 64;
    const auto original = source.copy();
    const auto gaussian = sonoview::applyFilter(source, {sonoview::ImageFilter::Gaussian, 3});
    QCOMPARE(gaussian.constScanLine(4)[4], 46);
    const auto median = sonoview::applyFilter(source, {sonoview::ImageFilter::Median, 3});
    QCOMPARE(median.constScanLine(4)[4], 40);
    const auto lowSigma = sonoview::applyFilter(source, {sonoview::ImageFilter::Bilateral, 3, 1});
    const auto highSigma = sonoview::applyFilter(source, {sonoview::ImageFilter::Bilateral, 3, 30});
    QCOMPARE(lowSigma.constScanLine(4)[4], 64);
    QVERIFY(highSigma.constScanLine(4)[4] < lowSigma.constScanLine(4)[4]);
    QVERIFY(highSigma.constScanLine(4)[4] > 40);
    QCOMPARE(source, original);

    QImage highDepth(9, 9, QImage::Format_Grayscale16);
    constexpr quint16 level = 30113;
    for (int y = 0; y < highDepth.height(); ++y) {
        auto* row = reinterpret_cast<quint16*>(highDepth.scanLine(y));
        std::fill_n(row, highDepth.width(), level);
    }
    const auto result = sonoview::applyFilter(highDepth, {sonoview::ImageFilter::Bilateral, 5});
    QCOMPARE(result.format(), QImage::Format_Grayscale16);
    QCOMPARE(reinterpret_cast<const quint16*>(result.constScanLine(4))[4], level);

    for (auto format : {QImage::Format_RGBA8888, QImage::Format_RGBA64}) {
        QImage transparentRed(3, 3, format);
        transparentRed.fill(QColor(255, 0, 0, 0));
        transparentRed.setPixelColor(1, 1, Qt::blue);
        QImage transparentGreen(3, 3, format);
        transparentGreen.fill(QColor(0, 255, 0, 0));
        transparentGreen.setPixelColor(1, 1, Qt::blue);
        for (auto filter : {sonoview::ImageFilter::Gaussian, sonoview::ImageFilter::Median,
                            sonoview::ImageFilter::OpenCvMedian, sonoview::ImageFilter::Bilateral}) {
            const auto first = sonoview::applyFilter(transparentRed, {filter, 3, 255});
            const auto second = sonoview::applyFilter(transparentGreen, {filter, 3, 255});
            QCOMPARE(first.pixelColor(1, 1), QColor(Qt::blue));
            QCOMPARE(second.pixelColor(1, 1), QColor(Qt::blue));
            QCOMPARE(first.pixelColor(0, 0).alpha(), 0);
        }

        QImage opaque(9, 9, format);
        for (int y = 0; y < opaque.height(); ++y) {
            for (int x = 0; x < opaque.width(); ++x) {
                opaque.setPixelColor(x, y, QColor::fromRgba64(x * 714 + y * 912,
                    x * 623 + y * 714, x * 813 + y * 429, 65535));
            }
        }
        auto sparse = opaque.copy();
        sparse.setPixelColor(0, 0, QColor(255, 128, 64, 0));
        auto otherHiddenColor = sparse.copy();
        otherHiddenColor.setPixelColor(0, 0, QColor(32, 2, 4, 0));
        for (auto filter : {sonoview::ImageFilter::Gaussian, sonoview::ImageFilter::Median,
                            sonoview::ImageFilter::OpenCvMedian, sonoview::ImageFilter::Bilateral}) {
            const auto regular = sonoview::applyFilter(opaque, {filter, 5, 65});
            const auto masked = sonoview::applyFilter(sparse, {filter, 5, 65});
            QCOMPARE(masked.pixelColor(0, 0), sparse.pixelColor(0, 0));
            const auto otherMasked = sonoview::applyFilter(otherHiddenColor, {filter, 5, 65});
            for (int y = 0; y < opaque.height(); ++y) {
                for (int x = 0; x < opaque.width(); ++x) {
                    if (x != 0 || y != 0) {
                        QCOMPARE(masked.pixelColor(x, y), otherMasked.pixelColor(x, y));
                    }
                    if (x > 2 || y > 2
                        || (filter == sonoview::ImageFilter::Bilateral && x * x + y * y > 4)) {
                        QCOMPARE(masked.pixelColor(x, y), regular.pixelColor(x, y));
                    }
                }
            }
        }

        transparentRed.setPixelColor(0, 1, QColor(255, 0, 0, 32));
        const auto mixed = sonoview::applyFilter(transparentRed, {sonoview::ImageFilter::Gaussian, 3});
        QCOMPARE(mixed.pixelColor(0, 1).alpha(), 32);
        QVERIFY(mixed.pixelColor(1, 1).red() > 0);
        QVERIFY(mixed.pixelColor(1, 1).blue() > 225);
    }
}

void ViewerTest::highDepthBilateralTransparency()
{
    QImage opaque(64, 64, QImage::Format_RGBA64);
    std::mt19937 random(20261211);
    for (int y = 0; y < opaque.height(); ++y) {
        for (int x = 0; x < opaque.width(); ++x) {
            const auto red = static_cast<quint16>(30000 + random() % 9000);
            const auto green = static_cast<quint16>(30000 + random() % 9000);
            const auto blue = static_cast<quint16>(30000 + random() % 9000);
            opaque.setPixelColor(x, y, QColor::fromRgba64(red, green, blue));
        }
    }

    auto transparent = opaque.copy();
    const auto corner = opaque.pixelColor(0, 0).rgba64();
    transparent.setPixelColor(0, 0, QColor::fromRgba64(corner.red(), corner.green(), corner.blue(), 0));
    const sonoview::FilterSettings settings{sonoview::ImageFilter::Bilateral, 5, 30};
    const auto regular = sonoview::applyFilter(opaque, settings);
    const auto masked = sonoview::applyFilter(transparent, settings);
    QCOMPARE(masked.pixelColor(0, 0), transparent.pixelColor(0, 0));
    for (int y = 0; y < opaque.height(); ++y) {
        for (int x = 0; x < opaque.width(); ++x) {
            if (x * x + y * y > 4) {
                QCOMPARE(masked.pixelColor(x, y), regular.pixelColor(x, y));
            }
        }
    }
}

void ViewerTest::medianEquivalence_data()
{
    QTest::addColumn<int>("format");
    QTest::addColumn<int>("kernel");
    QTest::addColumn<bool>("translucent");
    QTest::addColumn<int>("width");
    for (const auto format : {QImage::Format_Grayscale8, QImage::Format_Grayscale16,
                              QImage::Format_RGBA8888, QImage::Format_RGBA64}) {
        for (int kernel : {3, 5}) {
            QTest::addRow("format-%d-kernel-%d-opaque", static_cast<int>(format), kernel)
                << static_cast<int>(format) << kernel << false << 13;
            if (format == QImage::Format_RGBA8888 || format == QImage::Format_RGBA64) {
                QTest::addRow("format-%d-kernel-%d-translucent", static_cast<int>(format), kernel)
                    << static_cast<int>(format) << kernel << true << 13;
            }
        }
    }
    for (int kernel : {3, 5}) {
        for (int width : {15, 16, 17, 33}) {
            QTest::addRow("gray8-width-%d-kernel-%d", width, kernel)
                << static_cast<int>(QImage::Format_Grayscale8) << kernel << false << width;
        }
        // Opaque RGB data has three bytes per pixel, so these widths straddle 16 bytes.
        for (int width : {5, 6}) {
            QTest::addRow("rgb8-width-%d-kernel-%d", width, kernel)
                << static_cast<int>(QImage::Format_RGBA8888) << kernel << false << width;
        }
    }
}

void ViewerTest::medianEquivalence()
{
    QFETCH(int, format);
    QFETCH(int, kernel);
    QFETCH(bool, translucent);
    QFETCH(int, width);
    QImage source(width, 9, static_cast<QImage::Format>(format));
    for (int y = 0; y < source.height(); ++y) {
        for (int x = 0; x < source.width(); ++x) {
            const auto sample = static_cast<quint16>((x * 2251 + y * 5121) % 65536);
            const auto alpha = static_cast<quint16>(translucent ? 12000 + x * 3500 : 65535);
            source.setPixelColor(x, y, QColor::fromRgba64(sample, 65535 - sample, sample / 2, alpha));
        }
    }
    const auto original = source.copy();
    const auto manual = sonoview::applyFilter(source, {sonoview::ImageFilter::Median, kernel});
    const auto opencv = sonoview::applyFilter(source, {sonoview::ImageFilter::OpenCvMedian, kernel});
    QCOMPARE(manual, opencv);
    QCOMPARE(source, original);
    QCOMPARE(manual.size(), original.size());
    QCOMPARE(manual.format(), original.format());
    QVERIFY(manual != original);
    for (int y = 0; y < source.height(); ++y) {
        for (int x = 0; x < source.width(); ++x) {
            QCOMPARE(manual.pixelColor(x, y).rgba64().alpha(), original.pixelColor(x, y).rgba64().alpha());
        }
    }
}

void ViewerTest::filterWorkflow_data()
{
    restoreOriginal_data();
}

void ViewerTest::filterWorkflow()
{
    QFETCH(QString, fileName);
    QFETCH(QString, distance);
    QMainWindow window;
    showViewer(window);
    QVERIFY(openImage(window, fixtures_.filePath(fileName)));
    auto& view = *window.centralWidget();
    const auto first = pixelCenter({100, 200});
    const auto second = pixelCenter({110, 210});
    QCOMPARE(measure(window, first, second), distance);
    const auto original = view.grab().toImage();

    QComboBox* filter = nullptr;
    QComboBox* kernel = nullptr;
    QSpinBox* sigma = nullptr;
    for (auto* label : window.findChildren<QLabel*>()) {
        if (label->text() == "&Filter") {
            filter = qobject_cast<QComboBox*>(label->buddy());
        } else if (label->text() == "&Kernel size") {
            kernel = qobject_cast<QComboBox*>(label->buddy());
        } else if (label->text() == "Color &sigma") {
            sigma = qobject_cast<QSpinBox*>(label->buddy());
        }
    }
    auto* compare = findAction(window, "Show original");
    auto* restore = findAction(window, "Restore original");
    QVERIFY(filter && kernel && sigma && compare && restore);
    QCOMPARE(filter->currentText(), QString("None"));
    QVERIFY(!kernel->isEnabled() && !sigma->isEnabled());

    filter->setCurrentText("Gaussian");
    QVERIFY(kernel->isEnabled() && !sigma->isEnabled());
    const auto originalColor = original.pixelColor(impulse);
    QTRY_VERIFY_WITH_TIMEOUT(view.grab().toImage().pixelColor(impulse) != originalColor, 5000);
    const auto gaussian = view.grab().toImage();
    QCOMPARE(measure(window, first, second), distance);
    compare->setChecked(true);
    QCOMPARE(view.grab().toImage(), original);
    compare->setChecked(false);
    QCOMPARE(view.grab().toImage(), gaussian);

    kernel->setCurrentText("5 x 5");
    QTRY_VERIFY_WITH_TIMEOUT(view.grab().toImage().pixelColor(impulse) != gaussian.pixelColor(impulse), 5000);
    filter->setCurrentText("Bilateral");
    QVERIFY(sigma->isEnabled());
    sigma->setValue(100);
    restore->trigger();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
    QCoreApplication::processEvents();
    QCOMPARE(filter->currentText(), QString("None"));
    QCOMPARE(view.grab().toImage(), original);
    QCOMPARE(window.statusBar()->currentMessage(), distance);
}

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    ViewerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "viewer_test.moc"
