# SPDX-License-Identifier: Apache-2.0
# STEP (and IGES) import and export on top of geom/ through the OCCT data-exchange toolkits (R3D-01, STP-01..04).
# Copied from lvdCAD io/step_iges, see docs/PROVENANCE.md.
add_library(lvd_io_step STATIC sha256.cpp linked_source.cpp healing.cpp step_import.cpp step_export.cpp)
target_link_libraries(lvd_io_step PUBLIC lvd_geom lvd_core lvd_infra
  TKDESTEP TKDEIGES TKXCAF TKLCAF TKCDF TKBinXCAF TKXSBase TKDE)
target_link_libraries(lvd_io_step PRIVATE lvd_options)