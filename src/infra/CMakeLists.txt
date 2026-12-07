# SPDX-License-Identifier: Apache-2.0
add_library(lvd_infra STATIC log.cpp paths.cpp)
# Development fallback: look for data/ in the source tree and the current directory. OFF for release builds, which
# read data/ only from $LVDHARNESS_DATA or the installation (infra/paths.h).
if(LVD_DEV_DATA_FALLBACK)
  target_compile_definitions(lvd_infra PRIVATE LVD_DEV_DATA_FALLBACK LVD_SOURCE_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
endif()
target_link_libraries(lvd_infra PUBLIC lvd_core spdlog::spdlog fmt::fmt)
target_link_libraries(lvd_infra PRIVATE lvd_options)
