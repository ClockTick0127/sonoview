#include "dicom.h"

#include <QAction>
#include <QApplication>
#include <QException>
#include <QFileDialog>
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
#include <QStatusBar>
#include <QToolBar>
#include <QWheelEvent>
#include <QWidget>
#include <QtConcurrentRun>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>

namespace {

struct Appearance {
    int brightness;
    int contrast;
};

template<typename Channel>
auto appearanceLevels(Appearance appearance)
{
    constexpr int maximum = std::numeric_limits<Channel>::max();
    constexpr double midpoint = maximum / 2.0;
    const double offset = appearance.brightness * maximum / 100.0;
    const double gain = 1.0 + appearance.contrast / 100.0;
    std::array<Channel, maximum + 1> levels{};
    for (int level = 0; level <= maximum; ++level) {
        const double adjusted = midpoint + (level - midpoint) * gain + offset;
        levels[level] = static_cast<Channel>(std::lround(std::clamp(adjusted, 0.0,
                                                                    static_cast<double>(maximum))));
    }
    return levels;
}

template<typename Pixel, typename Transform>
QImage adjustPixels(const QImage& source, QImage::Format format, Transform transform)
{
    QImage adjusted = source.convertToFormat(format);
    auto* pixels = adjusted.bits();
    if (!pixels) {
        return {};
    }
    for (int y = 0; y < adjusted.height(); ++y) {
        auto* row = reinterpret_cast<Pixel*>(pixels + y * adjusted.bytesPerLine());
        for (int x = 0; x < adjusted.width(); ++x) {
            row[x] = transform(row[x]);
        }
    }
    return adjusted;
}

QImage adjustImage(const QImage& source, Appearance appearance)
{
    if (source.format() == QImage::Format_Grayscale16 || source.depth() == 64) {
        const auto levels = appearanceLevels<quint16>(appearance);
        return adjustPixels<QRgba64>(source, QImage::Format_RGBA64, [&levels](QRgba64 pixel) {
            return QRgba64::fromRgba64(levels[pixel.red()], levels[pixel.green()],
                                       levels[pixel.blue()], pixel.alpha());
        });
    }

    const auto levels = appearanceLevels<quint8>(appearance);
    return adjustPixels<QRgb>(source, QImage::Format_ARGB32, [&levels](QRgb pixel) {
        return qRgba(levels[qRed(pixel)], levels[qGreen(pixel)], levels[qBlue(pixel)],
                     qAlpha(pixel));
    });
}

class ImageView : public QWidget {
    Q_OBJECT

public:
    ImageView(QStatusBar& status, QWidget* parent)
        : QWidget(parent), status_(status)
    {
        setMinimumSize(400, 300);
        connect(&appearanceWatcher_, &QFutureWatcher<QImage>::finished,
                this, &ImageView::finishAppearanceUpdate);
    }

    void open(const QString& path)
    {
        QImage preview;
        std::vector<sonoview::CalibrationRegion> calibration;
        QImageIOHandler::Transformations orientation;
        QImageReader reader(path);
        reader.setDecideFormatFromContent(true);
        const auto format = reader.format();
        if (format == "png" || format == "jpeg") {
            orientation = reader.transformation();
            reader.setAutoTransform(true);
            preview = reader.read();
            if (preview.isNull()) {
                throw std::runtime_error(reader.errorString().toStdString());
            }
        } else {
            auto image = sonoview::readDicom(path.toStdWString());
            preview = QImage(image.width, image.height, QImage::Format_Grayscale8);
            if (preview.isNull()) {
                throw std::runtime_error("Cannot allocate the image preview.");
            }
            for (int y = 0; y < image.height; ++y) {
                const auto offset = static_cast<std::size_t>(y) * image.width;
                std::memcpy(preview.scanLine(y), image.pixels.data() + offset, image.width);
            }
            calibration = std::move(image.calibration);
        }
        preview_ = std::move(preview);
        calibration_ = std::move(calibration);
        orientation_ = orientation;
        setAppearance(0, 0);
        fitImage();
        clearMeasurement();
    }

    void setAppearance(int brightness, int contrast)
    {
        ++appearanceRevision_;
        if (brightness == 0 && contrast == 0) {
            pendingAppearance_.reset();
            adjustedPreview_ = {};
            update();
            return;
        }

        pendingAppearance_ = Appearance{brightness, contrast};
        startAppearanceUpdate();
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
    void appearanceFailed();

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
        painter.drawImage(target, adjustedPreview_.isNull() ? preview_ : adjustedPreview_);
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
        if (preview_.isNull() || !imageRect().contains(event->position())) {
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
        const double oldScale = imageScale();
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
        if (!target.contains(pos) || pos.x() >= target.right() || pos.y() >= target.bottom()) {
            return;
        }

        const sonoview::Point point{
            static_cast<int>((pos.x() - target.left()) * preview_.width() / target.width()),
            static_cast<int>((pos.y() - target.top()) * preview_.height() / target.height())};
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
            status_.showMessage(tr("Distance  %1 %2    |    (%3, %4) to (%5, %6)")
                                    .arg(distance.value, 0, 'f', 3)
                                    .arg(unit)
                                    .arg(first.x)
                                    .arg(first.y)
                                    .arg(second.x)
                                    .arg(second.y));
        }
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!panPosition_) {
            return;
        }
        imageCenter_ -= (event->position() - *panPosition_) / imageScale();
        panPosition_ = event->position();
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
        if (!preview_.isNull()) {
            clampImageCenter();
        }
    }

private:
    void startAppearanceUpdate()
    {
        if (activeAppearanceRevision_ || !pendingAppearance_) {
            return;
        }

        const auto appearance = *pendingAppearance_;
        pendingAppearance_.reset();
        activeAppearanceRevision_ = appearanceRevision_;
        appearanceWatcher_.setFuture(QtConcurrent::run(adjustImage, preview_, appearance));
    }

    void finishAppearanceUpdate()
    {
        QImage adjusted;
        try {
            adjusted = appearanceWatcher_.future().takeResult();
        } catch (const QException&) {
            // Handle a failed background computation like a failed image allocation.
        }

        const bool current = activeAppearanceRevision_ == appearanceRevision_;
        activeAppearanceRevision_.reset();
        if (!current) {
            adjusted = {};
            startAppearanceUpdate();
            return;
        }

        if (adjusted.isNull()) {
            setAppearance(0, 0);
            emit appearanceFailed();
            return;
        }

        adjustedPreview_ = std::move(adjusted);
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
    QImage preview_;
    QImage adjustedPreview_;
    QFutureWatcher<QImage> appearanceWatcher_;
    std::optional<Appearance> pendingAppearance_;
    quint64 appearanceRevision_ = 0;
    std::optional<quint64> activeAppearanceRevision_;
    std::vector<sonoview::CalibrationRegion> calibration_;
    QImageIOHandler::Transformations orientation_;
    double zoom_ = 1.0;
    QPointF imageCenter_;
    std::optional<QPointF> panPosition_;
    std::optional<sonoview::Point> first_;
    std::optional<sonoview::Point> second_;
};

}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QMainWindow window;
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

    const auto resetAppearanceControls = [&] {
        const QSignalBlocker blockBrightness(brightness);
        const QSignalBlocker blockContrast(contrast);
        brightness->setValue(0);
        contrast->setValue(0);
        restore->setEnabled(false);
    };
    const auto updateAppearance = [&] {
        view->setAppearance(brightness->value(), contrast->value());
        restore->setEnabled(brightness->value() != 0 || contrast->value() != 0);
    };
    QObject::connect(brightness, &QSlider::valueChanged, &window, updateAppearance);
    QObject::connect(contrast, &QSlider::valueChanged, &window, updateAppearance);
    QObject::connect(restore, &QAction::triggered, &window, [&] {
        view->setAppearance(0, 0);
        resetAppearanceControls();
    });
    QObject::connect(view, &ImageView::appearanceFailed, &window, [&] {
        resetAppearanceControls();
        QMessageBox::warning(&window, QObject::tr("Cannot adjust image"),
                             QObject::tr("Cannot allocate the adjusted image preview."));
    });

    const auto openFile = [&](const QString& path) {
        try {
            view->open(path);
            fit->setEnabled(true);
            clear->setEnabled(true);
            brightness->setEnabled(true);
            contrast->setEnabled(true);
            resetAppearanceControls();
        } catch (const sonoview::UnsupportedDicom& error) {
            QMessageBox::warning(&window, QObject::tr("Unsupported DICOM format"),
                                 QString::fromUtf8(error.what()));
        } catch (const std::exception& error) {
            QMessageBox::warning(&window, QObject::tr("Cannot open image"),
                                 QString::fromUtf8(error.what()));
        }
    };
    QObject::connect(open, &QAction::triggered, &window, [&] {
        const auto path = QFileDialog::getOpenFileName(
            &window, QObject::tr("Open image"), {},
            QObject::tr("Images (*.dcm *.dicom *.png *.jpg *.jpeg);;All files (*)"));
        if (!path.isEmpty()) {
            openFile(path);
        }
    });
    QObject::connect(fit, &QAction::triggered, view, &ImageView::fitImage);
    QObject::connect(clear, &QAction::triggered, view, &ImageView::clearMeasurement);

    window.show();
    const auto args = app.arguments();
    if (args.size() > 1) {
        openFile(args.at(1));
    }
    return app.exec();
}

#include "viewer.moc"
