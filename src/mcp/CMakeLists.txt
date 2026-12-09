# SPDX-License-Identifier: Apache-2.0
# Model Context Protocol server and the lvdHarness tools (AI-02..05, AI-07). Qt-free.
add_library(lvd_mcp STATIC server.cpp agent_session.cpp harness_tools.cpp design_tools.cpp drawing_tools.cpp reference.cpp lua_tools.cpp pipe_relay.cpp)
target_link_libraries(lvd_mcp PUBLIC lvd_core lvd_lib lvd_checks lvd_bom lvd_exchange lvd_table lvd_layout lvd_label lvd_script)
target_link_libraries(lvd_mcp PRIVATE lvd_options)
