# SPDX-License-Identifier: Apache-2.0
# Qt6 Widgets application, layout B (D-12). The widgets live in a static library so that the GUI tests can
# drive them without main().
add_library(lvd_app_ui STATIC
  session.h session.cpp selection.h wire_colors.h color_picker.h color_picker.cpp gauge_delegate.h gauge_delegate.cpp icons.h icons.cpp pin_dialog.h pin_dialog.cpp table_models.h table_models.cpp table_view.h table_view.cpp
  netlist_scene.h netlist_scene.cpp library_dock.h library_dock.cpp part_editor.h part_editor.cpp harness_dialog.h harness_dialog.cpp command_palette.h command_palette.cpp help.h help.cpp label_layout.h label_layout.cpp undo_texts.h undo_texts.cpp units.h units.cpp panels.h panels.cpp main_window.h main_window.cpp
  output_pages.h output_pages.cpp drawing.h drawing.cpp drawing_export.h drawing_export.cpp layout_page.h layout_page.cpp formboard_page.h formboard_page.cpp
  dxf_device.h dxf_device.cpp label_page.h label_page.cpp system_view.h system_view.cpp
  viewport3d.h viewport3d.cpp route3d_page.h route3d_page.cpp assistant.h assistant.cpp)
# Qt Svg for the SVG drawing export (DRW-11). Qt Network only for QLocalServer: the local socket of the AI assistant (AI-06), never TCP (NFR-04).
target_link_libraries(lvd_app_ui PUBLIC lvd_core lvd_infra lvd_lib lvd_checks lvd_table lvd_bom lvd_exchange lvd_layout lvd_formboard lvd_draw lvd_label
  lvd_route3d lvd_render lvd_mcp Qt6::Core Qt6::Gui Qt6::Widgets Qt6::PrintSupport Qt6::Svg Qt6::Network)
target_link_libraries(lvd_app_ui PRIVATE lvd_options)

qt_add_executable(lvdharness main.cpp)
target_link_libraries(lvdharness PRIVATE lvd_app_ui lvd_options)
set_target_properties(lvdharness PROPERTIES WIN32_EXECUTABLE ON)

# UI-04: Italian catalogue, embedded as :/i18n/lvdharness_it.qm. Refresh with tools/update_translations.ps1.
qt_add_translations(lvdharness TS_FILES ${CMAKE_SOURCE_DIR}/i18n/lvdharness_it.ts RESOURCE_PREFIX /i18n)

if(LVD_BUILD_TESTS)
  qt_add_executable(lvdharness_ui_tests ${CMAKE_SOURCE_DIR}/tests/unit/test_app_ui.cpp)
  target_link_libraries(lvdharness_ui_tests PRIVATE lvd_app_ui lvd_options GTest::gtest)
  target_compile_definitions(lvdharness_ui_tests PRIVATE LVD_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
    LVD_CLI_PATH="$<TARGET_FILE:lvdharness-cli>" LVD_CMAKE_COMMAND="${CMAKE_COMMAND}")
  add_dependencies(lvdharness_ui_tests lvdharness-cli)  # AI-06: the relay is started by the tests
  qt_add_translations(lvdharness_ui_tests TS_FILES ${CMAKE_SOURCE_DIR}/i18n/lvdharness_it.ts RESOURCE_PREFIX /i18n
                      LUPDATE_TARGET lvdharness_ui_tests_lupdate LRELEASE_TARGET lvdharness_ui_tests_lrelease)
  add_test(NAME app_ui COMMAND lvdharness_ui_tests)
  set_tests_properties(app_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 300)
  if(WIN32)
    # Qt DLLs are not next to the test executable: put Qt's bin folder on PATH (no modal "DLL not found").
    set_property(TEST app_ui APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
  endif()
endif()
