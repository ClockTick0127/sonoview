#include "dicom.h"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <string>

namespace {

#ifdef _WIN32
using Argument = wchar_t;
#else
using Argument = char;
#endif

int coordinate(const Argument* argument, int limit)
{
    const std::basic_string<Argument> text(argument);
    std::size_t used = 0;
    const int value = std::stoi(text, &used);
    if (used != text.size() || value < 0 || value >= limit) {
        throw std::invalid_argument("Measurement coordinates must be inside the image.");
    }
    return value;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 2 && argc != 6) {
        std::cerr << "Usage: sonoview-check FILE [X1 Y1 X2 Y2]\n";
        return 1;
    }

    try {
        const auto image = sonoview::readDicom(argv[1]);
        const auto range = std::minmax_element(image.pixels.begin(), image.pixels.end());
        std::cout << image.width << " x " << image.height << " | MONOCHROME2 | 8-bit | 1 frame\n"
                  << "Loaded " << image.pixels.size() << " pixels (range "
                  << static_cast<int>(*range.first) << '-' << static_cast<int>(*range.second) << ")\n";
        if (argc == 6) {
            const sonoview::Point first{coordinate(argv[2], image.width),
                                        coordinate(argv[3], image.height)};
            const sonoview::Point second{coordinate(argv[4], image.width),
                                         coordinate(argv[5], image.height)};
            const auto distance = sonoview::measure(image.calibration, first, second);
            std::cout << std::fixed << std::setprecision(3) << distance.value
                      << (distance.inMillimetres ? " mm\n" : " px\n");
        }
    } catch (const sonoview::UnsupportedDicom& error) {
        std::cerr << "Unsupported DICOM format: " << error.what() << '\n';
        return 3;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
