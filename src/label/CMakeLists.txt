# SPDX-License-Identifier: Apache-2.0
# Labels: rules, positions, printer data, serial numbers, barcodes (LBL-01..07). Qt-free.
find_package(ZXing CONFIG REQUIRED)
add_library(lvd_label STATIC label.cpp barcode.cpp)
target_link_libraries(lvd_label PUBLIC lvd_core lvd_lib lvd_layout lvd_table)
target_link_libraries(lvd_label PRIVATE lvd_options ZXing::ZXing)
