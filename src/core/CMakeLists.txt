# SPDX-License-Identifier: Apache-2.0
# Harness data model. Depends on the C++ standard library only (no Qt, no OCCT, no infra).
add_library(lvd_core STATIC harness_io.cpp document.cpp ops.cpp validate.cpp naming.cpp compare.cpp)
target_include_directories(lvd_core PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(lvd_core PRIVATE lvd_options)
