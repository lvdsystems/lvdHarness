# SPDX-License-Identifier: Apache-2.0
# Formboard / needle bed geometry, peg list and DXF (FRM-01..07).
add_library(lvd_formboard STATIC formboard.cpp)
target_link_libraries(lvd_formboard PUBLIC lvd_core lvd_layout lvd_lib lvd_draw lvd_label)
target_link_libraries(lvd_formboard PRIVATE lvd_options)
