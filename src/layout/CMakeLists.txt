# SPDX-License-Identifier: Apache-2.0
# Harness topology, wire routing, lengths and bundle diameters (NET-17..19).
add_library(lvd_layout STATIC layout.cpp)
target_link_libraries(lvd_layout PUBLIC lvd_core lvd_lib)
target_link_libraries(lvd_layout PRIVATE lvd_options)
