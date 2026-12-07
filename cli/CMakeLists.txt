# SPDX-License-Identifier: Apache-2.0
add_executable(lvdharness-cli main.cpp)
target_link_libraries(lvdharness-cli PRIVATE lvd_options lvd_core lvd_infra lvd_script lvd_lib lvd_checks lvd_table lvd_bom lvd_exchange lvd_route3d lvd_mcp)
