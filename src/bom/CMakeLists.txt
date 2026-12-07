# SPDX-License-Identifier: Apache-2.0
# Engineering BOM (BOM-01..04, BOM-07).
add_library(lvd_bom STATIC bom.cpp)
target_link_libraries(lvd_bom PUBLIC lvd_core lvd_lib lvd_table lvd_label)
target_link_libraries(lvd_bom PRIVATE lvd_options)
