# SPDX-License-Identifier: Apache-2.0
# Spreadsheet wire list import/export (IO-01, IO-02); cut list and pin-out tables (DRW-05, DRW-06);
# connector pin names from a spreadsheet (NET-04); the connection list workbook (IO-08).
add_library(lvd_exchange STATIC wirelist.cpp production.cpp pin_names.cpp connection_list.cpp)
target_link_libraries(lvd_exchange PUBLIC lvd_core lvd_lib lvd_table lvd_checks)
target_link_libraries(lvd_exchange PRIVATE lvd_options)
