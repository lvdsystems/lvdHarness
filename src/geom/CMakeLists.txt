# SPDX-License-Identifier: Apache-2.0
# Kernel abstraction (copied from lvdCAD, see docs/PROVENANCE.md). With io/step and route3d the only modules that
# include OpenCASCADE (NFR-05).
add_library(lvd_geom STATIC shape.cpp kernel.cpp topology.cpp tessellate.cpp bodies.cpp measure.cpp)
target_link_libraries(lvd_geom PUBLIC lvd_core lvd_infra
  TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKPrim TKBO TKBool TKMesh
  TKShHealing TKFillet TKOffset TKBinL)
target_link_libraries(lvd_geom PRIVATE lvd_options)