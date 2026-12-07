# SPDX-License-Identifier: Apache-2.0
# Lua 5.4 scripting (SCR-01, LIB-05). Lua is the overlay port in vcpkg-overlay/ (5.4.8 with sandbox patches, built
# as C++ so that Lua errors are C++ exceptions and destructors run).
find_package(unofficial-lua CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_library(lvd_script STATIC engine.cpp api_core.cpp api_docs.cpp api_json.cpp)
target_link_libraries(lvd_script PUBLIC lvd_core lvd_infra unofficial::lua::lua-cpp Threads::Threads)
target_link_libraries(lvd_script PRIVATE lvd_options)
