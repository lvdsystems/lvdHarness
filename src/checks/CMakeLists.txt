# SPDX-License-Identifier: Apache-2.0
# Design checks that need the part library (CHK-01..11).
add_library(lvd_checks STATIC checks.cpp explain.cpp)
target_link_libraries(lvd_checks PUBLIC lvd_core lvd_lib lvd_layout lvd_route3d_core)
target_link_libraries(lvd_checks PRIVATE lvd_options)
