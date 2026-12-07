# SPDX-License-Identifier: Apache-2.0
# 3D view (copied from lvdCAD, see docs/PROVENANCE.md).
# lvd_render_core: pure CPU part (camera, scene, culling, picking, sections). No Qt, no GPU.
add_library(lvd_render_core STATIC camera.cpp scene.cpp picking.cpp edges.cpp section.cpp select.cpp section_cap.cpp)
target_link_libraries(lvd_render_core PUBLIC lvd_core)
target_link_libraries(lvd_render_core PRIVATE lvd_options)

# lvd_render: Qt RHI renderer. Only built together with the GUI.
if(LVD_BUILD_APP)
  # Qt6 with GuiPrivate and ShaderTools is found in the top-level CMakeLists.txt.
  add_library(lvd_render STATIC renderer.cpp)
  # QRhi is Qt semi-public API (rhi/qrhi.h): build against the exact Qt version that is shipped.
  target_link_libraries(lvd_render PUBLIC lvd_render_core Qt6::Gui Qt6::GuiPrivate)
  target_link_libraries(lvd_render PRIVATE lvd_options lvd_infra)
  qt_add_shaders(lvd_render "lvd_render_shaders"
    PREFIX "/shaders"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    GLSL "300 es,330"
    HLSL 50
    MSL 12
    FILES shaders/mesh.vert shaders/mesh.frag shaders/line.vert shaders/line.frag shaders/fill.vert shaders/fill.frag)
endif()