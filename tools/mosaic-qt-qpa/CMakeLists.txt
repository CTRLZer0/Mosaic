cmake_minimum_required(VERSION 3.24)

project(MosaicQtQPA LANGUAGES CXX OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui)

if(NOT TARGET Qt6::CorePrivate OR NOT TARGET Qt6::GuiPrivate)
    message(FATAL_ERROR
        "MosaicQtQPA requires the private Qt Core/Gui development targets from the exact guest Qt SDK")
endif()

# QPA is private ABI. The first production facade is deliberately scoped to
# Qt 6.8.x (FreeCAD 1.1.3 currently ships Qt 6.8.3). Never silently compile a
# 6.8 facade against another minor release: add a dedicated family instead.
if(NOT Qt6_VERSION VERSION_GREATER_EQUAL "6.8.0" OR
   NOT Qt6_VERSION VERSION_LESS "6.9.0")
    message(FATAL_ERROR
        "This MosaicQtQPA facade is for Qt 6.8.x; detected Qt ${Qt6_VERSION}")
endif()

add_library(qmosaic MODULE
    MosaicQtQPA.mm
    MosaicQtInputPump.mm
    MosaicQtInputPump.h
    metadata.json)

set_target_properties(qmosaic PROPERTIES
    OUTPUT_NAME "qmosaic"
    PREFIX "lib"
    SUFFIX ".dylib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/MosaicQtQPA/6.8/platforms")

target_include_directories(qmosaic PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../src/core/include"
    "${CMAKE_CURRENT_LIST_DIR}/../../src/graphics/include")

target_compile_definitions(qmosaic PRIVATE
    MOSAIC_QT_QPA_FAMILY="6.8"
    MOSAIC_QT_QPA_BUILD_VERSION="${Qt6_VERSION}")

target_compile_options(qmosaic PRIVATE
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wall>
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wextra>
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wpedantic>
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

target_link_libraries(qmosaic PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::CorePrivate
    Qt6::GuiPrivate
    "-framework Foundation"
    "-framework CoreFoundation"
    "-framework IOSurface")

# The produced binary is a macOS/arm64 Qt plugin. Mosaic's normal guest
# preparation pipeline later patches and signs it for the isolated iOS runner,
# just like the application's own Qt plugins. The plugin must therefore remain
# a normal dynamically loadable Qt module here instead of linking iOS UIKit.
