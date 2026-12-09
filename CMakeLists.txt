cmake_minimum_required(VERSION 3.24)
project(SonoView VERSION 0.1.0 LANGUAGES CXX)

option(SONOVIEW_BUILD_VIEWER "Build the Qt Widgets viewer" OFF)

find_package(DCMTK CONFIG REQUIRED)

add_library(sonoview_core src/dicom.cpp src/measurement.cpp)
target_compile_features(sonoview_core PUBLIC cxx_std_17)
target_include_directories(sonoview_core PUBLIC src)
target_link_libraries(sonoview_core PRIVATE DCMTK::dcmdata)

add_executable(sonoview-check src/check.cpp)
target_link_libraries(sonoview-check PRIVATE sonoview_core)

if(SONOVIEW_BUILD_VIEWER)
    find_package(Qt6 6.5 CONFIG REQUIRED COMPONENTS Concurrent Widgets)
    qt_add_executable(sonoview WIN32 src/viewer.cpp)
    set_target_properties(sonoview PROPERTIES AUTOMOC ON)
    target_link_libraries(sonoview PRIVATE sonoview_core Qt6::Concurrent Qt6::Widgets)
endif()
