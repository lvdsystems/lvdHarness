# SPDX-License-Identifier: Apache-2.0
# Drawing helpers without Qt: DXF R12 writer (DRW-08), DXF reader for imported title blocks (DRW-01).
add_library(lvd_draw STATIC dxf_writer.cpp dxf_reader.cpp)
target_link_libraries(lvd_draw PUBLIC lvd_core PRIVATE lvd_options)
