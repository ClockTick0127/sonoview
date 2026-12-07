#include "dicom.h"

#include <QAction>
#include <QApplication>
#include <QFileDialog>
#include <QImage>
#include <QKeySequence>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QStatusBar>
#include <QToolBar>
#include <QWheelEvent>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

namespace {

class ImageView : public QWidget {
public:
    ImageView(QStatusBar& status, QWidget* parent)
        : QWidget(parent), status_(status)
    {
        setMinimumSize(400, 300);
    }

    void open(const QString& path)
    {
        auto image = sonoview::readDicom(path.toStdWString());
        QImage preview(image.width, image.height, QImage::Format_Grayscale8);
        if (preview.isNull()) {
            throw std::runtime_error("Cannot allocate the image preview.");
        }
        for (int y = 0; y < image.height; ++y) {
            const auto offset = static_cast<std::size_t>(y) * image.width;
            std::memcpy(preview.scanLine(y), image.pixels.data() + offset, image.width);
        }
        image_ = std::move(image);
        preview_ = std::move(preview);
        fitImage();
        clearMeasurement();
    }

    void fitImage()
    {
        zoom_ = 1.0;
        imageCenter_ = QPointF(image_.width / 2.0, image_.height / 2.0);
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

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(16, 18, 22));
        if (preview_.isNull()) {
            painter.setPen(Qt::white);
            painter.drawText(rect(), Qt::AlignCenter, tr("Open a DICOM image"));
            return;
        }

        const auto target = imageRect();
        painter.drawImage(target, preview_);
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
            static_cast<int>((pos.x() - target.left()) * image_.width / target.width()),
            static_cast<int>((pos.y() - target.top()) * image_.height / target.height())};
        if (!first_ || second_) {
            first_ = point;
            second_.reset();
            status_.showMessage(tr("Select the second point"));
        } else {
            second_ = point;
            const auto distance = sonoview::measure(image_, *first_, *second_);
            const auto unit = distance.inMillimetres ? tr("mm") : tr("px");
            status_.showMessage(tr("Distance  %1 %2    |    (%3, %4) to (%5, %6)")
                                    .arg(distance.value, 0, 'f', 3)
                                    .arg(unit)
                                    .arg(first_->x)
                                    .arg(first_->y)
                                    .arg(point.x)
                                    .arg(point.y));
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
    double imageScale() const
    {
        return zoom_ * std::min(static_cast<double>(width()) / image_.width,
                               static_cast<double>(height()) / image_.height);
    }

    QPointF viewportCenter() const
    {
        return {width() / 2.0, height() / 2.0};
    }

    void clampImageCenter()
    {
        const double scale = imageScale();
        const double halfWidth = std::min(width() / (2 * scale), image_.width / 2.0);
        const double halfHeight = std::min(height() / (2 * scale), image_.height / 2.0);
        imageCenter_.setX(std::clamp(imageCenter_.x(), halfWidth, image_.width - halfWidth));
        imageCenter_.setY(std::clamp(imageCenter_.y(), halfHeight, image_.height - halfHeight));
    }

    QRectF imageRect() const
    {
        const double scale = imageScale();
        return {viewportCenter() - imageCenter_ * scale,
                QSizeF(image_.width * scale, image_.height * scale)};
    }

    QPointF widgetPoint(const QRectF& target, sonoview::Point point) const
    {
        return {target.left() + (point.x + 0.5) * target.width() / image_.width,
                target.top() + (point.y + 0.5) * target.height() / image_.height};
    }

    QStatusBar& status_;
    sonoview::Image image_{};
    QImage preview_;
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
    auto* open = toolbar->addAction(QObject::tr("Open DICOM"));
    open->setShortcut(QKeySequence::Open);
    auto* fit = toolbar->addAction(QObject::tr("Fit image"));
    fit->setShortcut(Qt::Key_F);
    fit->setEnabled(false);
    auto* clear = toolbar->addAction(QObject::tr("Clear measurement"));
    clear->setShortcut(Qt::Key_Escape);
    clear->setEnabled(false);

    const auto openFile = [&](const QString& path) {
        try {
            view->open(path);
            fit->setEnabled(true);
            clear->setEnabled(true);
        } catch (const sonoview::UnsupportedDicom& error) {
            QMessageBox::warning(&window, QObject::tr("Unsupported DICOM format"),
                                 QString::fromUtf8(error.what()));
        } catch (const std::exception& error) {
            QMessageBox::warning(&window, QObject::tr("Cannot open DICOM"),
                                 QString::fromUtf8(error.what()));
        }
    };
    QObject::connect(open, &QAction::triggered, &window, [&] {
        const auto path = QFileDialog::getOpenFileName(
            &window, QObject::tr("Open DICOM"), {}, QObject::tr("DICOM (*.dcm *.dicom);;All files (*)"));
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
