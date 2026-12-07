#pragma once

#include "image.h"

#include <filesystem>
#include <stdexcept>

namespace sonoview {

class UnsupportedDicom : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

Image readDicom(const std::filesystem::path& path);

}  // namespace sonoview
