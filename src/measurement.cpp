#include "image.h"

#include <cmath>

namespace sonoview {
namespace {

bool contains(const CalibrationRegion& region, Point point)
{
    return point.x >= region.minimum.x && point.x <= region.maximum.x
        && point.y >= region.minimum.y && point.y <= region.maximum.y;
}

}  // namespace

Distance measure(const std::vector<CalibrationRegion>& regions, Point first, Point second)
{
    const double dx = static_cast<double>(second.x) - first.x;
    const double dy = static_cast<double>(second.y) - first.y;
    const CalibrationRegion* calibration = nullptr;

    for (const auto& region : regions) {
        if (!contains(region, first) || !contains(region, second)) {
            continue;
        }
        if (calibration && (calibration->mmPerPixelX != region.mmPerPixelX
                            || calibration->mmPerPixelY != region.mmPerPixelY)) {
            return {std::hypot(dx, dy), false};
        }
        calibration = &region;
    }

    if (calibration) {
        return {std::hypot(dx * calibration->mmPerPixelX, dy * calibration->mmPerPixelY),
                true};
    }
    return {std::hypot(dx, dy), false};
}

}  // namespace sonoview
