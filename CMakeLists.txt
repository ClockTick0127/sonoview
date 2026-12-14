cmake_minimum_required(VERSION 3.24)
option(SONOVIEW_BUILD_VIEWER "Build the Qt Widgets viewer" OFF)
if(SONOVIEW_BUILD_VIEWER)
    list(APPEND VCPKG_MANIFEST_FEATURES viewer)
endif()

project(SonoView VERSION 1.0.0 LANGUAGES CXX)
include(CTest)

find_package(DCMTK CONFIG REQUIRED)

add_library(sonoview_core src/dicom.cpp src/measurement.cpp)
target_compile_features(sonoview_core PUBLIC cxx_std_17)
target_include_directories(sonoview_core PUBLIC src)
target_link_libraries(sonoview_core PRIVATE DCMTK::dcmdata)

add_executable(sonoview-check src/check.cpp)
target_link_libraries(sonoview-check PRIVATE sonoview_core)

if(SONOVIEW_BUILD_VIEWER)
    find_package(Qt6 6.5 CONFIG REQUIRED COMPONENTS Concurrent Gui Widgets)
    find_package(OpenCV 4 CONFIG REQUIRED COMPONENTS core imgproc)

    add_library(sonoview_filters STATIC src/filters.cpp)
    target_compile_features(sonoview_filters PUBLIC cxx_std_17)
    target_include_directories(sonoview_filters PUBLIC src)
    target_link_libraries(sonoview_filters PUBLIC Qt6::Gui PRIVATE opencv_core opencv_imgproc)

    qt_add_executable(sonoview WIN32 src/main.cpp src/viewer.cpp src/measurements.cpp)
    set_target_properties(sonoview PROPERTIES AUTOMOC ON)
    target_link_libraries(sonoview PRIVATE sonoview_core sonoview_filters Qt6::Concurrent Qt6::Widgets)

    if(BUILD_TESTING)
        find_package(Qt6 6.5 CONFIG REQUIRED COMPONENTS Test)
        add_executable(sonoview-viewer-tests tests/viewer_test.cpp src/viewer.cpp src/measurements.cpp)
        set_target_properties(sonoview-viewer-tests PROPERTIES AUTOMOC ON)
        target_link_libraries(sonoview-viewer-tests PRIVATE
            sonoview_core sonoview_filters DCMTK::dcmdata Qt6::Concurrent Qt6::Test Qt6::Widgets)

        foreach(test_case IN ITEMS fileLoading latestImageLoad imageLoadWhileFiltering jpegOrientation
                                   navigationMeasurements measurementBoundaries restoreOriginal filterAlgorithms
                                   highDepthBilateralTransparency
                                   medianEquivalence filterWorkflow measurementExport calibrationAccuracy)
            add_test(NAME sonoview.viewer.${test_case} COMMAND sonoview-viewer-tests ${test_case} -o ${test_case}.qtlog,txt)
            set_tests_properties(sonoview.viewer.${test_case} PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1"
                ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
                TIMEOUT 30)
        endforeach()
    endif()
endif()
