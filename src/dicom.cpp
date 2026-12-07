#include "dicom.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmdata/dcpixel.h>

#include <cmath>
#include <string>

namespace sonoview {
namespace {

std::vector<CalibrationRegion> readCalibration(DcmDataset& dataset, Uint16 width, Uint16 height)
{
    constexpr Uint16 spatialFormat2D = 1;
    constexpr Uint16 centimetres = 3;
    constexpr double mmPerCentimetre = 10.0;

    std::vector<CalibrationRegion> regions;
    DcmSequenceOfItems* sequence = nullptr;
    if (dataset.findAndGetSequence(DCM_SequenceOfUltrasoundRegions, sequence).bad()) {
        return regions;
    }

    for (unsigned long index = 0; index < sequence->card(); ++index) {
        DcmItem& item = *sequence->getItem(index);
        Uint16 spatialFormat = 0, unitsX = 0, unitsY = 0;
        Uint32 minX = 0, minY = 0, maxX = 0, maxY = 0;
        Float64 deltaX = 0, deltaY = 0;

        if (item.findAndGetUint16(DCM_RegionSpatialFormat, spatialFormat).bad()
            || spatialFormat != spatialFormat2D
            || item.findAndGetUint16(DCM_PhysicalUnitsXDirection, unitsX).bad()
            || item.findAndGetUint16(DCM_PhysicalUnitsYDirection, unitsY).bad()
            || unitsX != centimetres || unitsY != centimetres
            || item.findAndGetUint32(DCM_RegionLocationMinX0, minX).bad()
            || item.findAndGetUint32(DCM_RegionLocationMinY0, minY).bad()
            || item.findAndGetUint32(DCM_RegionLocationMaxX1, maxX).bad()
            || item.findAndGetUint32(DCM_RegionLocationMaxY1, maxY).bad()
            || minX > maxX || minY > maxY || maxX >= width || maxY >= height
            || item.findAndGetFloat64(DCM_PhysicalDeltaX, deltaX).bad()
            || item.findAndGetFloat64(DCM_PhysicalDeltaY, deltaY).bad()) {
            continue;
        }

        const double scaleX = std::abs(deltaX) * mmPerCentimetre;
        const double scaleY = std::abs(deltaY) * mmPerCentimetre;
        if (scaleX > 0 && std::isfinite(scaleX) && scaleY > 0 && std::isfinite(scaleY)) {
            regions.push_back({{static_cast<int>(minX), static_cast<int>(minY)},
                               {static_cast<int>(maxX), static_cast<int>(maxY)},
                               scaleX, scaleY});
        }
    }
    return regions;
}

}  // namespace

Image readDicom(const std::filesystem::path& path)
{
    DcmFileFormat file;
#if defined(_WIN32) && defined(WIDE_CHAR_FILE_IO_FUNCTIONS)
    const OFFilename filename(path.c_str());
#else
    const auto narrowPath = path.string();
    const OFFilename filename(narrowPath.c_str());
#endif
    const auto loaded = file.loadFile(filename);
    if (loaded.bad()) {
        throw std::runtime_error(std::string("Cannot read DICOM: ") + loaded.text());
    }

    auto& dataset = *file.getDataset();
    OFString photo;
    if (dataset.findAndGetOFString(DCM_PhotometricInterpretation, photo).bad()) {
        throw std::runtime_error("Missing Photometric Interpretation.");
    }
    if (photo != "MONOCHROME2") {
        throw UnsupportedDicom("Photometric Interpretation is " + std::string(photo.c_str())
                               + ". This viewer supports MONOCHROME2.");
    }

    Sint32 frames = 1;
    if (dataset.tagExists(DCM_NumberOfFrames)
        && dataset.findAndGetSint32(DCM_NumberOfFrames, frames).bad()) {
        throw std::runtime_error("Invalid Number of Frames.");
    }
    if (frames != 1) {
        throw UnsupportedDicom("Expected a single frame.");
    }

    Uint16 width = 0, height = 0;
    Uint16 samples = 0, allocated = 0, stored = 0, highBit = 0, representation = 0;
    if (dataset.findAndGetUint16(DCM_Columns, width).bad() || width == 0
        || dataset.findAndGetUint16(DCM_Rows, height).bad() || height == 0
        || dataset.findAndGetUint16(DCM_SamplesPerPixel, samples).bad()
        || dataset.findAndGetUint16(DCM_BitsAllocated, allocated).bad()
        || dataset.findAndGetUint16(DCM_BitsStored, stored).bad()
        || dataset.findAndGetUint16(DCM_HighBit, highBit).bad()
        || dataset.findAndGetUint16(DCM_PixelRepresentation, representation).bad()) {
        throw std::runtime_error("Missing or invalid image pixel attributes.");
    }
    if (samples != 1 || allocated != 8 || stored != 8 || highBit != 7 || representation != 0) {
        throw UnsupportedDicom("Expected one unsigned 8-bit sample per pixel.");
    }
    if (!DcmXfer(dataset.getOriginalXfer()).usesNativeFormat()) {
        throw UnsupportedDicom("Expected native, uncompressed Pixel Data.");
    }

    DcmElement* pixelElement = nullptr;
    dataset.findAndGetElement(DCM_PixelData, pixelElement);
    auto* pixelData = dynamic_cast<DcmPixelData*>(pixelElement);
    const auto pixelCount = static_cast<Uint32>(width) * height;
    const auto paddedCount = pixelCount + pixelCount % 2;
    if (!pixelData || pixelData->getLength() != paddedCount) {
        throw std::runtime_error("Pixel Data size does not match Rows and Columns.");
    }

    Image image{width, height, std::vector<std::uint8_t>(paddedCount), {}};
    Uint32 fragment = 0;
    OFString decodedPhoto;
    const auto decoded = pixelData->getUncompressedFrame(
        &dataset, 0, fragment, image.pixels.data(), paddedCount, decodedPhoto);
    if (decoded.bad()) {
        throw std::runtime_error(std::string("Cannot load Pixel Data: ") + decoded.text());
    }
    image.pixels.resize(pixelCount);
    image.calibration = readCalibration(dataset, width, height);
    return image;
}

}  // namespace sonoview
