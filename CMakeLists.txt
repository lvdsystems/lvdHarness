# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.25)
project(lvdharness VERSION 0.4.0 LANGUAGES CXX)

# Prerelease label ("dev", "alpha", "rc1" or empty for a final release). Single source of truth for the version
# (generated lvd/version.h). vcpkg.json carries the same version-string.
set(LVD_VERSION_LABEL "")
if(LVD_VERSION_LABEL)
  set(LVD_VERSION_FULL "${PROJECT_VERSION}-${LVD_VERSION_LABEL}")
  set(LVD_IS_PRERELEASE 1)
else()
  set(LVD_VERSION_FULL "${PROJECT_VERSION}")
  set(LVD_IS_PRERELEASE 0)
endif()
configure_file(${CMAKE_SOURCE_DIR}/src/infra/version.h.in ${CMAKE_BINARY_DIR}/generated/lvd/version.h @ONLY)
file(READ ${CMAKE_SOURCE_DIR}/vcpkg.json _lvd_vcpkg_json)
if(NOT _lvd_vcpkg_json MATCHES "\"version-string\": \"${LVD_VERSION_FULL}\"")
  message(WARNING "vcpkg.json version-string differs from ${LVD_VERSION_FULL}; update it")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(LVD_BUILD_TESTS "Build unit tests" ON)
option(LVD_BUILD_APP "Build the Qt6 application (needs Qt 6.6+ on CMAKE_PREFIX_PATH)" ON)
option(LVD_SANITIZE "Enable ASan/UBSan (Linux, Clang/GCC)" OFF)
option(LVD_DEV_DATA_FALLBACK "Also look for data/ in the source tree and the current directory (OFF in release presets)" ON)

# Warning and hygiene flags: no new warnings at -Wall -Wextra -Wpedantic / W4.
add_library(lvd_options INTERFACE)
if(MSVC)
  target_compile_options(lvd_options INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus)
  target_compile_definitions(lvd_options INTERFACE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(lvd_options INTERFACE -Wall -Wextra -Wpedantic)
endif()
if(LVD_SANITIZE AND NOT MSVC)
  target_compile_options(lvd_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(lvd_options INTERFACE -fsanitize=address,undefined)
endif()

find_package(fmt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(OpenCASCADE CONFIG REQUIRED)  # LGPL-2.1 with exception, linked dynamically; only geom, io/step, route3d
if(LVD_BUILD_TESTS)
  enable_testing()  # before src/app: the GUI test is registered there
  find_package(GTest CONFIG REQUIRED)
endif()

include_directories(${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)

add_subdirectory(src/core)    # data model, file format, undo, validation (no Qt, no OCCT)
add_subdirectory(src/draw)    # drawing output without Qt: DXF writer (DRW-08)
add_subdirectory(src/infra)   # logging, data paths, version
add_subdirectory(src/script)  # sandboxed Lua 5.4 (copied from lvdCAD)
add_subdirectory(src/lib)     # part library: records and Lua generators
add_subdirectory(src/layout)  # topology, routing, lengths (NET-17..19)
add_subdirectory(src/formboard)  # needle bed (FRM-xx)
add_subdirectory(src/checks)  # design checks (CHK-xx)
add_subdirectory(src/table)   # CSV / XLSX
add_subdirectory(src/label)   # labels, barcodes (LBL-xx)
add_subdirectory(src/bom)     # engineering BOM
add_subdirectory(src/exchange)  # wire list import/export
add_subdirectory(src/mcp)     # MCP server and harness tools for AI agents (AI-02..05)
if(LVD_BUILD_APP)
  # Found here, before src/render, so that the GUI targets see Qt6::GuiPrivate (QRhi) too.
  set(QT_NO_PRIVATE_MODULE_WARNING ON)
  find_package(Qt6 6.6 COMPONENTS Core Gui GuiPrivate ShaderTools Widgets PrintSupport Svg Network LinguistTools REQUIRED)
endif()
add_subdirectory(src/geom)    # OpenCASCADE kernel abstraction (M3, from lvdCAD)
add_subdirectory(src/io/step) # STEP import/export (R3D-01, STP-xx)
add_subdirectory(src/render)  # 3D scene and Qt RHI renderer (from lvdCAD)
add_subdirectory(src/route3d) # 3D routing: mechanical context, harness paths (R3D-xx)
add_subdirectory(cli)

if(LVD_BUILD_APP)
  qt_standard_project_setup()
  add_subdirectory(src/app)
endif()

if(LVD_BUILD_TESTS)
  add_subdirectory(tests/unit)
endif()
