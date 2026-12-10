#pragma once

#include <QImage>

#include <atomic>

namespace sonoview {

enum class ImageFilter {
    None,
    Gaussian,
    Median,
    OpenCvMedian,
    Bilateral
};

struct FilterSettings {
    ImageFilter kind = ImageFilter::None;
    int kernelSize = 3;
    int colorSigma = 30;
};

QImage applyFilter(const QImage& source, FilterSettings settings,
                   const std::atomic_bool* canceled = nullptr);

}  // namespace sonoview
