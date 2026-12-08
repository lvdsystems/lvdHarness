# SPDX-License-Identifier: Apache-2.0
add_executable(lvdharness-cli main.cpp)
target_link_libraries(lvdharness-cli PRIVATE lvd_options lvd_core lvd_infra lvd_script lvd_lib lvd_checks lvd_table lvd_bom lvd_exchange lvd_route3d lvd_mcp)
if(LVD_BUILD_APP)
  # DRW-11: `drawing` paints the sheets with the application's drawing code, so the command line needs Qt.
  target_sources(lvdharness-cli PRIVATE drawing_cmd.h drawing_cmd.cpp)
  target_link_libraries(lvdharness-cli PRIVATE lvd_app_ui)
  target_compile_definitions(lvdharness-cli PRIVATE LVD_CLI_DRAWING=1)
endif()
