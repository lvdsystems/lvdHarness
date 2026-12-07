# SPDX-License-Identifier: Apache-2.0
# Spreadsheet exchange: CSV and XLSX (own zip writer copied from lvdCAD).
add_library(lvd_table STATIC zip.cpp table.cpp unzip.cpp)
target_link_libraries(lvd_table PUBLIC lvd_core)
target_link_libraries(lvd_table PRIVATE lvd_options)
