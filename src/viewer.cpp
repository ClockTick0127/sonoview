#include "viewer.h"

#include "dicom.h"
#include "filters.h"
#include "measurements.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QException>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImage>
#include <QImageReader>
#include <QKeySequence>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QWheelEvent>
#include <QWidget>
#include <QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace {

using sonoview::FilterSettings;
using sonoview::ImageFilter;

struct Appearance {
    int brightness = 0;
    int contrast = 0;
    FilterSettings filter;

    bool isOriginal() const
    {
        return brightness == 0 && contrast == 0 && filter.kind == ImageFilter::None;
    }
};

template<typename Channel>
auto appearanceLevels(Appearance appearance)
{
    constexpr int maximum = std::numeric_limits<Channel>::max();
    constexpr double midpoint = maximum / 2.0;
    const double offset = appearance.brightness * maximum / 100.0;
    const double gain = 1.0 + appearance.contrast / 100.0;
    std::vector<Channel> levels(maximum + 1);
    for (int level = 0; level <= maximum; ++level) {
        const double adjusted = midpoint + (level - midpoint) * gain + offset;
        levels[level] = static_cast<Channel>(std::lround(std::clamp(adjusted, 0.0,
                                                                    static_cast<double>(maximum))));
    }
    return levels;
}

template<typename Pixel, typename Transform>
QImage adjustPixels(const QImage& source, QImage::Format format, const std::atomic_bool& canceled,
                    Transform transform)
{
    QImage adjusted = source.convertToFormat(format);
    auto* pixels = adjusted.bits();
    if (!pixels) {
        return {};
    }
    for (int y = 0; y < adjusted.height(); ++y) {
        if (canceled.load(std::memory_order_relaxed)) {
            return {};
        }
        auto* row = reinterpret_cast<Pixel*>(pixels + y * adjusted.bytesPerLine());
        for (int x = 0; x < adjusted.width(); ++x) {
            row[x] = transform(row[x]);
        }
    }
    return adjusted;
}

QImage adjustImage(const QImage& source, Appearance appearance, const std::atomic_bool& canceled)
{
    if (source.format() == QImage::Format_Grayscale16 || source.depth() == 64) {
        const auto levels = appearanceLevels<quint16>(appearance);
        return adjustPixels<QRgba64>(source, QImage::Format_RGBA64, canceled, [&levels](QRgba64 pixel) {
            return QRgba64::fromRgba64(levels[pixel.red()], levels[pixel.green()],
                                       levels[pixel.blue()], pixel.alpha());
        });
    }

    const auto levels = appearanceLevels<quint8>(appearance);
    return adjustPixels<QRgb>(source, QImage::Format_ARGB32, canceled, [&levels](QRgb pixel) {
        return qRgba(levels[qRed(pixel)], levels[qGreen(pixel)], levels[qBlue(pixel)],
                     qAlpha(pixel));
    });
}

bool sameFilter(FilterSettings first, FilterSettings second)
{
    if (first.kind != second.kind) {
        return false;
    }
    return first.kind == ImageFilter::None || (first.kernelSize == second.kernelSize
        && (first.kind != ImageFilter::Bilateral || first.colorSigma == second.colorSigma));
}

struct FilteredPreview {
    FilterSettings filter;
    QImage image;
};

struct ProcessedImage {
    QImage filtered;
    QImage display;
};

class AppearanceJob {
public:
    explicit AppearanceJob(const QImage& source) : source_(source) {}

    QImage takeSource()
    {
        const std::lock_guard lock(mutex_);
        return std::exchange(source_, QImage{});
    }

    void cancel()
    {
        canceled_.store(true, std::memory_order_relaxed);
        // Release the image even if the task is still waiting for a worker.
        const std::lock_guard lock(mutex_);
        source_ = {};
    }

    const std::atomic_bool& canceled() const { return canceled_; }

private:
    std::mutex mutex_;
    QImage source_;
    std::atomic_bool canceled_{false};
};

ProcessedImage processImage(const std::shared_ptr<AppearanceJob>& job, Appearance appearance,
                            bool needsFilter)
{
    const auto source = job->takeSource();
    const auto& canceled = job->canceled();
    if (source.isNull() || canceled.load(std::memory_order_relaxed)) {
        return {};
    }

    const auto filtered = needsFilter ? sonoview::applyFilter(source, appearance.filter, &canceled)
                                      : source;
    if (filtered.isNull() || (appearance.brightness == 0 && appearance.contrast == 0)) {
        return {filtered, filtered};
    }
    return {filtered, adjustImage(filtered, appearance, canceled)};
}

struct ImageLoadResult {
    QString fileName;
    QImage preview;
    std::vector<sonoview::CalibrationRegion> calibration;
    QImageIOHandler::Transformations orientation;
    QString error;
    bool unsupportedDicom = false;
};

QThreadPool* imageLoadPool()
{
    auto* app = QCoreApplication::instance();
    auto* pool = app->findChild<QThreadPool*>("sonoviewImageLoadPool", Qt::FindDirectChildrenOnly);
    if (!pool) {
        pool = new QThreadPool(app);
        pool->setObjectName("sonoviewImageLoadPool");
        pool->setMaxThreadCount(1);
        QObject::connect(app, &QCoreApplication::aboutToQuit, pool, [pool] { pool->waitForDone(); });
    }
    return pool;
}

ImageLoadResult loadImage(const QString& path)
{
    ImageLoadResult result;
    try {
        result.fileName = QFileInfo(path).fileName();
        QImageReader reader(path);
        reader.setDecideFormatFromContent(true);
        const auto format = reader.format();
        if (format == "png" || format == "jpeg") {
            result.orientation = reader.transformation();
            reader.setAutoTransform(true);
            result.preview = reader.read();
            if (result.preview.isNull()) {
                throw std::runtime_error(reader.errorString().toStdString());
            }
        } else {
            auto image = sonoview::readDicom(path.toStdWString());
            result.preview = QImage(image.width, image.height, QImage::Format_Grayscale8);
            if (result.preview.isNull()) {
                throw std::runtime_error("Cannot allocate the image preview.");
            }
            for (int y = 0; y < image.height; ++y) {
                const auto offset = static_cast<std::size_t>(y) * image.width;
                std::memcpy(result.preview.scanLine(y), image.pixels.data() + offset, image.width);
            }
            result.calibration = std::move(image.calibration);
        }
    } catch (const sonoview::UnsupportedDicom& error) {
        result.error = QString::fromUtf8(error.what());
        result.unsupportedDicom = true;
    } catch (const std::exception& error) {
        result.error = QString::fromUtf8(error.what());
    }
    return result;
}

class ImageView : public QWidget {
    Q_OBJECT

public:
    ImageView(QStatusBar& status, QWidget* parent)
        : QWidget(parent), status_(status), loadingIndicator_(new QLabel(tr("Loading image..."), &status))
    {
        setMinimumSize(400, 300);
        loadingIndicator_->setObjectName("imageLoadingIndicator");
        status_.addPermanentWidget(loadingIndicator_);
        loadingIndicator_->hide();
        connect(&loadWatcher_, &QFutureWatcher<ImageLoadResult>::finished, this, &ImageView::finishImageLoad);
    }

    ~ImageView() override
    {
        abandonAppearanceUpdate();
    }

    void open(const QString& path)
    {
        pendingImagePath_ = path;
        loadingIndicator_->show();
        if (!loadingImage_) {
            startImageLoad();
        }
    }

    void setAppearance(Appearance appearance)
    {
        ++appearanceRevision_;
        if (appearance.isOriginal()) {
            abandonAppearanceUpdate();
            pendingAppearance_.reset();
            filteredPreview_.reset();
            adjustedPreview_ = {};
            update();
            return;
        }

        if (appearanceWatcher_ && !sameFilter(activeFilter_, appearance.filter)) {
            abandonAppearanceUpdate();
        }
        pendingAppearance_ = appearance;
        startAppearanceUpdate();
    }

    void showOriginal(bool enabled)
    {
        showOriginal_ = enabled;
        update();
    }

    void fitImage()
    {
        zoom_ = 1.0;
        imageCenter_ = QPointF(preview_.width() / 2.0, preview_.height() / 2.0);
        panPosition_.reset();
        unsetCursor();
        update();
    }

    void clearMeasurement()
    {
        first_.reset();
        second_.reset();
        if (!preview_.isNull()) {
            status_.showMessage(tr("Select two points on the image"));
        }
        update();
    }

signals:
    void measurementCompleted(const QStringList& fields);
    void appearanceFailed();
    void imageOpened();
    void imageOpenFailed(const QString& error, bool unsupportedDicom);

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(16, 18, 22));
        if (preview_.isNull()) {
            painter.setPen(Qt::white);
            painter.drawText(rect(), Qt::AlignCenter, tr("Open an image"));
            return;
        }

        const auto target = imageRect();
        const auto& display = showOriginal_ || adjustedPreview_.isNull() ? preview_ : adjustedPreview_;
        painter.drawImage(target, display);
        if (!first_) {
            return;
        }

        painter.setRenderHint(QPainter::Antialiasing);
        painter.setClipRect(target);
        const QColor marker(100, 225, 240);
        painter.setPen(QPen(marker, 2));
        painter.setBrush(marker);
        const auto first = widgetPoint(target, *first_);
        if (second_) {
            const auto second = widgetPoint(target, *second_);
            painter.drawLine(first, second);
            painter.drawEllipse(second, 3.5, 3.5);
        }
        painter.drawEllipse(first, 3.5, 3.5);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        const double oldScale = imageScale();
        if (oldScale <= 0 || !imageRect().contains(event->position())) {
            event->ignore();
            return;
        }

        const int angleDelta = event->angleDelta().y();
        const double steps = angleDelta != 0 ? angleDelta / 120.0 : event->pixelDelta().y() / 120.0;
        if (steps == 0) {
            event->ignore();
            return;
        }

        const auto cursorOffset = event->position() - viewportCenter();
        zoom_ = std::clamp(zoom_ * std::pow(1.2, steps), 1.0, 16.0);
        imageCenter_ += cursorOffset / oldScale - cursorOffset / imageScale();
        clampImageCenter();
        update();
        event->accept();
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (preview_.isNull() || panPosition_) {
            return;
        }
        if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
            panPosition_ = event->position();
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (event->button() != Qt::LeftButton) {
            return;
        }
        const auto target = imageRect();
        const auto pos = event->position();
        if (!(pos.x() >= target.left() && pos.x() < target.right()
              && pos.y() >= target.top() && pos.y() < target.bottom())) {
            return;
        }

        const int x = static_cast<int>((pos.x() - target.left()) * preview_.width() / target.width());
        const int y = static_cast<int>((pos.y() - target.top()) * preview_.height() / target.height());
        const sonoview::Point point{std::clamp(x, 0, preview_.width() - 1),
                                   std::clamp(y, 0, preview_.height() - 1)};
        if (!first_ || second_) {
            first_ = point;
            second_.reset();
            status_.showMessage(tr("Select the second point"));
        } else {
            second_ = point;
            const auto first = originalImagePoint(*first_);
            const auto second = originalImagePoint(*second_);
            const auto distance = sonoview::measure(calibration_, first, second);
            const auto unit = distance.inMillimetres ? tr("mm") : tr("px");
            const auto value = QString::number(distance.value, 'f', 3);
            status_.showMessage(tr("Distance  %1 %2    |    (%3, %4) to (%5, %6)")
                                    .arg(value)
                                    .arg(unit)
                                    .arg(first.x)
                                    .arg(first.y)
                                    .arg(second.x)
                                    .arg(second.y));
            emit measurementCompleted({imageId_, QString::number(first.x), QString::number(first.y),
                                       QString::number(second.x), QString::number(second.y), value, unit});
        }
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!panPosition_) {
            return;
        }
        const auto delta = event->position() - *panPosition_;
        panPosition_ = event->position();
        const double scale = imageScale();
        if (scale <= 0) {
            return;
        }

        imageCenter_ -= delta / scale;
        clampImageCenter();
        update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (panPosition_ && !(event->buttons() & (Qt::MiddleButton | Qt::RightButton))) {
            panPosition_.reset();
            unsetCursor();
        }
    }

    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        clampImageCenter();
    }

private:
    void startImageLoad()
    {
        const auto path = std::exchange(pendingImagePath_, {});
        loadingImage_ = true;
        loadWatcher_.setFuture(QtConcurrent::run(imageLoadPool(), loadImage, path));
    }

    void finishImageLoad()
    {
        // Decoders finish independently of the UI. Keep a single waiting path, always the latest.
        if (!pendingImagePath_.isEmpty()) {
            startImageLoad();
            return;
        }

        loadingImage_ = false;
        loadingIndicator_->hide();
        ImageLoadResult result;
        try {
            result = loadWatcher_.future().takeResult();
        } catch (const QException&) {
            result.error = tr("The image could not be loaded.");
        }
        if (!result.error.isEmpty() || result.preview.isNull()) {
            emit imageOpenFailed(result.error.isEmpty() ? tr("The image could not be loaded.") : result.error,
                                 result.unsupportedDicom);
            return;
        }

        // Assign only on success. A pending or rejected file must never label the visible image.
        imageId_ = QString("#%1 ").arg(++imageNumber_) + result.fileName;
        window()->setWindowTitle(imageId_ + " - SonoView");
        preview_ = std::move(result.preview);
        calibration_ = std::move(result.calibration);
        orientation_ = result.orientation;
        setAppearance({});
        fitImage();
        clearMeasurement();
        emit imageOpened();
    }

    void abandonAppearanceUpdate()
    {
        if (appearanceWatcher_) {
            appearanceJob_->cancel();
            appearanceWatcher_->disconnect(this);
            appearanceWatcher_->deleteLater();
            appearanceWatcher_ = nullptr;
            appearanceJob_.reset();
        }
    }

    void startAppearanceUpdate()
    {
        if (appearanceWatcher_ || !pendingAppearance_) {
            return;
        }

        const auto appearance = *pendingAppearance_;
        pendingAppearance_.reset();
        const auto revision = appearanceRevision_;
        const bool useCached = filteredPreview_ && sameFilter(filteredPreview_->filter, appearance.filter);
        const bool needsFilter = appearance.filter.kind != ImageFilter::None && !useCached;
        const auto& source = useCached ? filteredPreview_->image : preview_;
        activeFilter_ = appearance.filter;
        appearanceJob_ = std::make_shared<AppearanceJob>(source);
        appearanceWatcher_ = new QFutureWatcher<ProcessedImage>(this);
        connect(appearanceWatcher_, &QFutureWatcher<ProcessedImage>::finished, this,
                [this, appearance, revision, needsFilter] {
                    finishAppearanceUpdate(appearance, revision, needsFilter);
                });
        appearanceWatcher_->setFuture(QtConcurrent::run(processImage, appearanceJob_, appearance,
                                                        needsFilter));
    }

    void finishAppearanceUpdate(Appearance appearance, quint64 revision, bool needsFilter)
    {
        auto* watcher = std::exchange(appearanceWatcher_, nullptr);
        watcher->deleteLater();
        appearanceJob_.reset();

        ProcessedImage processed;
        try {
            processed = watcher->future().takeResult();
        } catch (const QException&) {
            // A failed background task leaves no preview to display.
        }

        const bool current = revision == appearanceRevision_;
        const bool filterStillNeeded = pendingAppearance_
            && sameFilter(appearance.filter, pendingAppearance_->filter);
        if (needsFilter && !processed.filtered.isNull() && (current || filterStillNeeded)) {
            filteredPreview_ = FilteredPreview{appearance.filter, std::move(processed.filtered)};
        }

        if (!current) {
            processed = {};
            startAppearanceUpdate();
            return;
        }

        if (processed.display.isNull()) {
            setAppearance({});
            emit appearanceFailed();
            return;
        }

        adjustedPreview_ = std::move(processed.display);
        update();
    }

    sonoview::Point originalImagePoint(sonoview::Point point) const
    {
        using Orientation = QImageIOHandler;
        int width = preview_.width();
        int height = preview_.height();
        // Undo Qt's rotation first, then undo the reflections in the original axes.
        if (orientation_.testFlag(Orientation::TransformationRotate90)) {
            point = {point.y, width - 1 - point.x};
            std::swap(width, height);
        }
        if (orientation_.testFlag(Orientation::TransformationMirror)) {
            point.x = width - 1 - point.x;
        }
        if (orientation_.testFlag(Orientation::TransformationFlip)) {
            point.y = height - 1 - point.y;
        }
        return point;
    }

    double imageScale() const
    {
        if (preview_.isNull()) {
            return 0;
        }
        return zoom_ * std::min(static_cast<double>(width()) / preview_.width(),
                               static_cast<double>(height()) / preview_.height());
    }

    QPointF viewportCenter() const
    {
        return {width() / 2.0, height() / 2.0};
    }

    void clampImageCenter()
    {
        const double scale = imageScale();
        if (scale <= 0) {
            return;
        }
        const double halfWidth = std::min(width() / (2 * scale), preview_.width() / 2.0);
        const double halfHeight = std::min(height() / (2 * scale), preview_.height() / 2.0);
        imageCenter_.setX(std::clamp(imageCenter_.x(), halfWidth, preview_.width() - halfWidth));
        imageCenter_.setY(std::clamp(imageCenter_.y(), halfHeight, preview_.height() - halfHeight));
    }

    QRectF imageRect() const
    {
        const double scale = imageScale();
        return {viewportCenter() - imageCenter_ * scale,
                QSizeF(preview_.width() * scale, preview_.height() * scale)};
    }

    QPointF widgetPoint(const QRectF& target, sonoview::Point point) const
    {
        return {target.left() + (point.x + 0.5) * target.width() / preview_.width(),
                target.top() + (point.y + 0.5) * target.height() / preview_.height()};
    }

    QStatusBar& status_;
    QLabel* loadingIndicator_;
    QFutureWatcher<ImageLoadResult> loadWatcher_;
    QString pendingImagePath_;
    bool loadingImage_ = false;
    quint64 imageNumber_ = 0;
    QString imageId_;
    QImage preview_;
    QImage adjustedPreview_;
    bool showOriginal_ = false;
    QFutureWatcher<ProcessedImage>* appearanceWatcher_ = nullptr;
    FilterSettings activeFilter_;
    std::shared_ptr<AppearanceJob> appearanceJob_;
    std::optional<Appearance> pendingAppearance_;
    std::optional<FilteredPreview> filteredPreview_;
    quint64 appearanceRevision_ = 0;
    std::vector<sonoview::CalibrationRegion> calibration_;
    QImageIOHandler::Transformations orientation_;
    double zoom_ = 1.0;
    QPointF imageCenter_;
    std::optional<QPointF> panPosition_;
    std::optional<sonoview::Point> first_;
    std::optional<sonoview::Point> second_;
};

}  // namespace

void sonoview::configureViewer(QMainWindow& window, const QString& initialPath)
{
    window.setWindowTitle("SonoView");
    window.resize(1120, 780);

    auto* view = new ImageView(*window.statusBar(), &window);
    window.setCentralWidget(view);
    auto* toolbar = window.addToolBar(QObject::tr("Image tools"));
    toolbar->setMovable(false);
    auto* open = toolbar->addAction(QObject::tr("Open image"));
    open->setShortcut(QKeySequence::Open);
    auto* fit = toolbar->addAction(QObject::tr("Fit image"));
    fit->setShortcut(Qt::Key_F);
    fit->setEnabled(false);
    auto* clear = toolbar->addAction(QObject::tr("Clear measurement"));
    clear->setShortcut(Qt::Key_Escape);
    clear->setEnabled(false);

    toolbar->addSeparator();
    const auto addSlider = [toolbar](const QString& text) {
        auto* label = new QLabel(text, toolbar);
        auto* slider = new QSlider(Qt::Horizontal, toolbar);
        label->setBuddy(slider);
        slider->setRange(-100, 100);
        slider->setMinimumWidth(104);
        slider->setEnabled(false);
        toolbar->addWidget(label);
        toolbar->addWidget(slider);
        return slider;
    };
    auto* brightness = addSlider(QObject::tr("&Brightness"));
    auto* contrast = addSlider(QObject::tr("&Contrast"));
    auto* restore = toolbar->addAction(QObject::tr("Restore original"));
    restore->setEnabled(false);

    window.addToolBarBreak();
    auto* filters = window.addToolBar(QObject::tr("Image filters"));
    filters->setMovable(false);
    auto* filterLabel = new QLabel(QObject::tr("&Filter"), filters);
    auto* filter = new QComboBox(filters);
    filterLabel->setBuddy(filter);
    filter->addItem(QObject::tr("None"), static_cast<int>(ImageFilter::None));
    filter->addItem(QObject::tr("Gaussian"), static_cast<int>(ImageFilter::Gaussian));
    filter->addItem(QObject::tr("Median (C++)"), static_cast<int>(ImageFilter::Median));
    filter->addItem(QObject::tr("Median (OpenCV)"), static_cast<int>(ImageFilter::OpenCvMedian));
    filter->addItem(QObject::tr("Bilateral"), static_cast<int>(ImageFilter::Bilateral));
    filter->setEnabled(false);
    filters->addWidget(filterLabel);
    filters->addWidget(filter);

    auto* kernelLabel = new QLabel(QObject::tr("&Kernel size"), filters);
    auto* kernel = new QComboBox(filters);
    kernelLabel->setBuddy(kernel);
    kernel->addItem("3 x 3", 3);
    kernel->addItem("5 x 5", 5);
    kernel->setEnabled(false);
    filters->addWidget(kernelLabel);
    filters->addWidget(kernel);

    auto* sigmaLabel = new QLabel(QObject::tr("Color &sigma"), filters);
    auto* colorSigma = new QSpinBox(filters);
    sigmaLabel->setBuddy(colorSigma);
    colorSigma->setRange(1, 255);
    colorSigma->setValue(FilterSettings{}.colorSigma);
    colorSigma->setEnabled(false);
    filters->addWidget(sigmaLabel);
    filters->addWidget(colorSigma);
    auto* compare = filters->addAction(QObject::tr("Show original"));
    compare->setCheckable(true);
    compare->setEnabled(false);

    auto* measurements = new Measurements(window, *filters);
    QObject::connect(view, &ImageView::measurementCompleted, measurements, &Measurements::append);

    const auto resetAppearanceControls = [brightness, contrast, filter, kernel, colorSigma, compare, restore] {
        const QSignalBlocker blockBrightness(brightness);
        const QSignalBlocker blockContrast(contrast);
        const QSignalBlocker blockFilter(filter);
        const QSignalBlocker blockKernel(kernel);
        const QSignalBlocker blockSigma(colorSigma);
        brightness->setValue(0);
        contrast->setValue(0);
        filter->setCurrentIndex(0);
        kernel->setCurrentIndex(0);
        colorSigma->setValue(FilterSettings{}.colorSigma);
        kernel->setEnabled(false);
        colorSigma->setEnabled(false);
        compare->setChecked(false);
        compare->setEnabled(false);
        restore->setEnabled(false);
    };
    const auto updateAppearance = [view, brightness, contrast, filter, kernel, colorSigma, compare, restore] {
        const auto kind = static_cast<ImageFilter>(filter->currentData().toInt());
        kernel->setEnabled(kind != ImageFilter::None);
        colorSigma->setEnabled(kind == ImageFilter::Bilateral);
        const Appearance appearance{brightness->value(), contrast->value(),
                                    {kind, kernel->currentData().toInt(), colorSigma->value()}};
        view->setAppearance(appearance);
        const bool adjusted = !appearance.isOriginal();
        if (!adjusted) {
            compare->setChecked(false);
        }
        compare->setEnabled(adjusted);
        restore->setEnabled(adjusted);
    };
    QObject::connect(brightness, &QSlider::valueChanged, &window, updateAppearance);
    QObject::connect(contrast, &QSlider::valueChanged, &window, updateAppearance);
    QObject::connect(filter, &QComboBox::currentIndexChanged, &window, updateAppearance);
    QObject::connect(kernel, &QComboBox::currentIndexChanged, &window, updateAppearance);
    QObject::connect(colorSigma, &QSpinBox::valueChanged, &window, updateAppearance);
    QObject::connect(compare, &QAction::toggled, view, &ImageView::showOriginal);
    QObject::connect(restore, &QAction::triggered, &window, [view, resetAppearanceControls] {
        view->setAppearance({});
        resetAppearanceControls();
    });
    QObject::connect(view, &ImageView::appearanceFailed, &window, [&window, resetAppearanceControls] {
        resetAppearanceControls();
        QMessageBox::warning(&window, QObject::tr("Cannot process image"),
                             QObject::tr("The image could not be processed with the current settings."));
    });

    QObject::connect(view, &ImageView::imageOpened, &window,
                     [fit, clear, brightness, contrast, filter, resetAppearanceControls] {
        fit->setEnabled(true);
        clear->setEnabled(true);
        brightness->setEnabled(true);
        contrast->setEnabled(true);
        filter->setEnabled(true);
        resetAppearanceControls();
    });
    QObject::connect(view, &ImageView::imageOpenFailed, &window,
                     [&window](const QString& error, bool unsupportedDicom) {
        const auto title = unsupportedDicom ? QObject::tr("Unsupported DICOM format")
                                            : QObject::tr("Cannot open image");
        QMessageBox::warning(&window, title, error);
    });
    const auto openFile = [view](const QString& path) { view->open(path); };
    QObject::connect(open, &QAction::triggered, &window, [&window, openFile] {
        const auto path = QFileDialog::getOpenFileName(
            &window, QObject::tr("Open image"), {},
            QObject::tr("Images (*.dcm *.dicom *.png *.jpg *.jpeg);;All files (*)"));
        if (!path.isEmpty()) {
            openFile(path);
        }
    });
    QObject::connect(fit, &QAction::triggered, view, &ImageView::fitImage);
    QObject::connect(clear, &QAction::triggered, view, &ImageView::clearMeasurement);

    if (!initialPath.isEmpty()) {
        QTimer::singleShot(0, &window, [openFile, initialPath] { openFile(initialPath); });
    }
}

#include "viewer.moc"
