#include "filters.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace sonoview {
namespace {

bool isCanceled(const std::atomic_bool* canceled)
{
    return canceled && canceled->load(std::memory_order_relaxed);
}

template<typename Channel>
cv::Mat medianFilter(const cv::Mat& input, int kernelSize, const std::atomic_bool* canceled)
{
    const int radius = kernelSize / 2;
    cv::Mat padded;
    cv::copyMakeBorder(input, padded, radius, radius, radius, radius, cv::BORDER_REPLICATE);
    cv::Mat output(input.size(), input.type());

    const int channels = input.channels();
    std::array<Channel, 25> neighborhood;
    const auto end = neighborhood.begin() + kernelSize * kernelSize;
    const auto middle = neighborhood.begin() + (end - neighborhood.begin()) / 2;
    for (int y = 0; y < input.rows && !isCanceled(canceled); ++y) {
        auto* destination = output.ptr<Channel>(y);
        for (int x = 0; x < input.cols; ++x) {
            for (int channel = 0; channel < channels; ++channel) {
                auto sample = neighborhood.begin();
                for (int dy = 0; dy < kernelSize; ++dy) {
                    const auto* row = padded.ptr<Channel>(y + dy) + x * channels + channel;
                    for (int dx = 0; dx < kernelSize; ++dx) {
                        *sample++ = row[dx * channels];
                    }
                }
                std::nth_element(neighborhood.begin(), middle, end);
                destination[x * channels + channel] = *middle;
            }
        }
    }
    return output;
}

template<typename Channel>
bool hasTransparency(const cv::Mat& pixels)
{
    constexpr auto opaque = std::numeric_limits<Channel>::max();
    for (int y = 0; y < pixels.rows; ++y) {
        const auto* row = pixels.ptr<cv::Vec<Channel, 4>>(y);
        for (int x = 0; x < pixels.cols; ++x) {
            if (row[x][3] != opaque) {
                return true;
            }
        }
    }
    return false;
}

cv::Mat transparencyNeighborhood(const cv::Mat& alpha, FilterSettings settings, int maximum)
{
    cv::Mat mask;
    cv::compare(alpha, cv::Scalar(maximum), mask, cv::CMP_LT);

    const int radius = settings.kernelSize / 2;
    cv::Mat1b footprint(settings.kernelSize, settings.kernelSize, uchar{1});
    if (settings.kind == ImageFilter::Bilateral) {
        for (int dy = -radius; dy <= radius; ++dy) {
            for (int dx = -radius; dx <= radius; ++dx) {
                footprint(dy + radius, dx + radius) = dx * dx + dy * dy <= radius * radius;
            }
        }
    }
    cv::dilate(mask, mask, footprint);
    return mask;
}

template<typename Channel>
struct Neighbor {
    const cv::Vec<Channel, 4>* pixel;
    double spatialWeight;
};

template<typename Channel>
Channel weightedMedian(Neighbor<Channel>* first, Neighbor<Channel>* last, int channel)
{
    std::sort(first, last, [channel](const auto& a, const auto& b) {
        return (*a.pixel)[channel] < (*b.pixel)[channel];
    });

    double total = 0;
    for (auto* sample = first; sample != last; ++sample) {
        total += (*sample->pixel)[3];
    }
    double cumulative = 0;
    for (auto* sample = first; sample != last; ++sample) {
        cumulative += (*sample->pixel)[3];
        if (cumulative > total / 2) {
            return (*sample->pixel)[channel];
        }
    }
    return (*first->pixel)[channel];
}

template<typename Channel>
void filterTransparent(const cv::Mat& pixels, cv::Mat& filtered, const cv::Mat& mask,
                       FilterSettings settings, const std::atomic_bool* canceled)
{
    const int radius = settings.kernelSize / 2;
    const bool median = settings.kind == ImageFilter::Median || settings.kind == ImageFilter::OpenCvMedian;
    const bool bilateral = settings.kind == ImageFilter::Bilateral;
    const auto kernel = cv::getGaussianKernel(settings.kernelSize, 0, CV_64F);
    const double spatialSigma = settings.kernelSize / 2.0;
    const double colorSigma = std::max(1, settings.colorSigma) * (std::numeric_limits<Channel>::max() / 255.0);
    std::array<double, 25> spatialWeights{};
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const int squaredDistance = dx * dx + dy * dy;
            auto& weight = spatialWeights[(dy + radius) * settings.kernelSize + dx + radius];
            if (bilateral) {
                if (squaredDistance <= radius * radius) {
                    weight = std::exp(-squaredDistance / (2 * spatialSigma * spatialSigma));
                }
            } else {
                weight = kernel.at<double>(dy + radius) * kernel.at<double>(dx + radius);
            }
        }
    }

    const auto bounds = cv::boundingRect(mask);
    const int border = median ? cv::BORDER_REPLICATE : cv::BORDER_DEFAULT;
    using Pixel = cv::Vec<Channel, 4>;
    for (int y = bounds.y; y < bounds.y + bounds.height && !isCanceled(canceled); ++y) {
        const auto* maskRow = mask.ptr<uchar>(y);
        const auto* original = pixels.ptr<Pixel>(y);
        auto* output = filtered.ptr<cv::Vec<Channel, 3>>(y);
        std::array<const Pixel*, 5> rows;
        for (int dy = 0; dy < settings.kernelSize; ++dy) {
            rows[dy] = pixels.ptr<Pixel>(cv::borderInterpolate(y + dy - radius, pixels.rows, border));
        }
        for (int x = bounds.x; x < bounds.x + bounds.width; ++x) {
            if (maskRow[x] == 0) {
                continue;
            }
            const auto& center = original[x];
            auto& destination = output[x];
            if (center[3] == 0) {
                destination = {center[0], center[1], center[2]};
                continue;
            }

            std::array<int, 5> columns;
            for (int dx = 0; dx < settings.kernelSize; ++dx) {
                const int column = x + dx - radius;
                columns[dx] = column >= 0 && column < pixels.cols
                    ? column : cv::borderInterpolate(column, pixels.cols, border);
            }
            std::array<Neighbor<Channel>, 25> neighbors;
            auto* end = neighbors.data();
            for (int dy = 0; dy < settings.kernelSize; ++dy) {
                for (int dx = 0; dx < settings.kernelSize; ++dx) {
                    const double spatial = spatialWeights[dy * settings.kernelSize + dx];
                    const auto& sample = rows[dy][columns[dx]];
                    if (sample[3] != 0 && spatial > 0) {
                        *end++ = {&sample, spatial};
                    }
                }
            }
            if (median) {
                // OpenCV's median cannot weight samples, so both choices share this path.
                for (int channel = 0; channel < 3; ++channel) {
                    destination[channel] = weightedMedian(neighbors.data(), end, channel);
                }
                continue;
            }

            std::array<double, 3> sums{};
            double total = 0;
            for (auto* neighbor = neighbors.data(); neighbor != end; ++neighbor) {
                const auto& sample = *neighbor->pixel;
                double weight = neighbor->spatialWeight * sample[3];
                if (bilateral) {
                    const double distance = std::abs(sample[0] - center[0])
                        + std::abs(sample[1] - center[1]) + std::abs(sample[2] - center[2]);
                    weight *= std::exp(-distance * distance / (2 * colorSigma * colorSigma));
                }
                for (int channel = 0; channel < 3; ++channel) {
                    sums[channel] += sample[channel] * weight;
                }
                total += weight;
            }
            for (int channel = 0; channel < 3; ++channel) {
                destination[channel] = static_cast<Channel>(std::lround(sums[channel] / total));
            }
        }
    }
}

cv::Mat filterPixels(const cv::Mat& pixels, FilterSettings settings, const std::atomic_bool* canceled)
{
    cv::Mat result;
    switch (settings.kind) {
    case ImageFilter::Gaussian:
        cv::GaussianBlur(pixels, result, cv::Size(settings.kernelSize, settings.kernelSize), 0);
        return result;
    case ImageFilter::Median:
        return pixels.depth() == CV_16U ? medianFilter<quint16>(pixels, settings.kernelSize, canceled)
                                        : medianFilter<quint8>(pixels, settings.kernelSize, canceled);
    case ImageFilter::OpenCvMedian:
        cv::medianBlur(pixels, result, settings.kernelSize);
        return result;
    case ImageFilter::Bilateral:
        if (pixels.depth() == CV_16U) {
            // Keep the 16-bit samples while using the same sigma scale as 8-bit images.
            constexpr double scale = 255.0 / 65535.0;
            cv::Mat floating;
            pixels.convertTo(floating, CV_32F, scale);
            cv::bilateralFilter(floating, result, settings.kernelSize, settings.colorSigma,
                                settings.kernelSize / 2.0);
            result.convertTo(result, pixels.type(), 1.0 / scale);
        } else {
            cv::bilateralFilter(pixels, result, settings.kernelSize, settings.colorSigma,
                                settings.kernelSize / 2.0);
        }
        return result;
    case ImageFilter::None:
        return pixels;
    }
    throw std::invalid_argument("Unsupported image filter.");
}

}  // namespace

QImage applyFilter(const QImage& source, FilterSettings settings, const std::atomic_bool* canceled)
{
    if (isCanceled(canceled)) {
        return {};
    }
    if (source.isNull() || settings.kind == ImageFilter::None) {
        return source;
    }
    if (settings.kernelSize != 3 && settings.kernelSize != 5) {
        throw std::invalid_argument("Filter kernel must be 3 or 5 pixels wide.");
    }

    const auto originalFormat = source.format();
    const bool grayscale = originalFormat == QImage::Format_Grayscale8
        || originalFormat == QImage::Format_Grayscale16;
    const bool highDepth = originalFormat == QImage::Format_Grayscale16 || source.depth() == 64;
    const auto format = grayscale ? originalFormat
        : highDepth ? QImage::Format_RGBA64 : QImage::Format_RGBA8888;
    QImage result = source.convertToFormat(format);
    auto* data = result.bits();
    if (!data) {
        return {};
    }

    const int depth = highDepth ? CV_16U : CV_8U;
    cv::Mat pixels(result.height(), result.width(), CV_MAKETYPE(depth, grayscale ? 1 : 4),
                   data, static_cast<std::size_t>(result.bytesPerLine()));
    if (grayscale) {
        filterPixels(pixels, settings, canceled).copyTo(pixels);
    } else {
        const bool hasAlpha = source.hasAlphaChannel()
            && (highDepth ? hasTransparency<quint16>(pixels) : hasTransparency<quint8>(pixels));
        cv::Mat colors;
        cv::cvtColor(pixels, colors, cv::COLOR_RGBA2RGB);
        cv::Mat mask;
        if (hasAlpha) {
            cv::Mat alpha;
            cv::extractChannel(pixels, alpha, 3);
            const int maximum = highDepth ? std::numeric_limits<quint16>::max()
                                          : std::numeric_limits<quint8>::max();
            mask = transparencyNeighborhood(alpha, settings, maximum);
            if (highDepth && settings.kind == ImageFilter::Bilateral) {
                // The floating-point bilateral filter uses the image-wide RGB range.
                cv::Mat invisible;
                cv::compare(alpha, cv::Scalar(0), invisible, cv::CMP_EQ);
                colors.setTo(cv::Scalar::all(0), invisible);
            }
        }
        if (isCanceled(canceled)) {
            return {};
        }

        const bool allAffected = hasAlpha && static_cast<std::size_t>(cv::countNonZero(mask)) == pixels.total();
        auto filtered = allAffected ? std::move(colors) : filterPixels(colors, settings, canceled);
        if (isCanceled(canceled)) {
            return {};
        }
        if (hasAlpha) {
            // Keep the regular filter output wherever every contributing sample is opaque.
            if (highDepth) {
                filterTransparent<quint16>(pixels, filtered, mask, settings, canceled);
            } else {
                filterTransparent<quint8>(pixels, filtered, mask, settings, canceled);
            }
            if (isCanceled(canceled)) {
                return {};
            }
        }
        // Copy only RGB channels so transparent pixels retain their original alpha.
        constexpr int channels[] = {0, 0, 1, 1, 2, 2};
        cv::mixChannels(&filtered, 1, &pixels, 1, channels, 3);
    }
    return isCanceled(canceled) ? QImage{} : std::move(result);
}

}  // namespace sonoview
