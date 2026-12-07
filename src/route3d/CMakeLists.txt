# SPDX-License-Identifier: Apache-2.0
# 3D routing (R3D-xx).
# lvd_route3d_core: the harness in 3D (positions, paths, bends, lengths, drawing instances, interference on meshes).
# No OpenCASCADE, no Qt:
# also used by the checks (CHK-07) and the command line.
add_library(lvd_route3d_core STATIC harness3d.cpp interference.cpp)
target_link_libraries(lvd_route3d_core PUBLIC lvd_core lvd_layout lvd_render_core)
target_link_libraries(lvd_route3d_core PRIVATE lvd_options)

# lvd_route3d: mechanical context from STEP and the STEP export of the harness. May include OpenCASCADE (NFR-05).
add_library(lvd_route3d STATIC context.cpp step_export.cpp)
target_link_libraries(lvd_route3d PUBLIC lvd_route3d_core lvd_io_step lvd_geom lvd_infra)
target_link_libraries(lvd_route3d PRIVATE lvd_options)
