# SPDX-License-Identifier: Apache-2.0
# Part library (LIB-01..05, LIB-11): JSON part records and sandboxed Lua generators.
add_library(lvd_lib STATIC part.cpp library.cpp flat_cable.cpp)
target_link_libraries(lvd_lib PUBLIC lvd_core lvd_infra lvd_script)
target_link_libraries(lvd_lib PRIVATE lvd_options)
