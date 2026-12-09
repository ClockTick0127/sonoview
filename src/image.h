#pragma once

#include <cstdint>
#include <vector>

namespace sonoview {

struct Point {
    int x;
    int y;
};

struct CalibrationRegion {
    Point minimum;
    Point maximum;
    double mmPerPixelX;
    double mmPerPixelY;
};

struct Image {
    int width;
    int height;
    std::vector<std::uint8_t> pixels;
    std::vector<CalibrationRegion> calibration;
};

struct Distance {
    double value;
    bool inMillimetres;
};

Distance measure(const std::vector<CalibrationRegion>& regions, Point first, Point second);

}  // namespace sonoview
