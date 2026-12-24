# 单元测试：doctest 单头文件（BSL-1.0）
add_executable(osp_unit_tests
  doctest_main.cpp
  test_version.cpp
  test_config.cpp
  test_scimport.cpp
  test_hotfix.cpp
  test_sysinfo.cpp
  test_unattend.cpp
  test_runplan.cpp
  test_win7.cpp
  test_deploy.cpp
  test_dism.cpp
  test_srsinject.cpp
  test_drvpack.cpp
  test_drvinv.cpp
  test_sysprep.cpp
  test_pipeline.cpp
  test_gates.cpp
  test_tweaks.cpp
  test_repair.cpp
  test_deploy_install.cpp
  test_ui.cpp
  test_regio.cpp
  test_prepare.cpp
  test_oem.cpp
  test_envcheck.cpp
  test_netcfg.cpp
  test_md5.cpp
  test_deploy_preflight.cpp
  test_deploy_resume.cpp
  test_deploy_stage.cpp
  test_presentation.cpp
  test_deploy_background.cpp
  test_taskbar.cpp
  test_pppoe.cpp
  test_oem_wallpaper.cpp
  test_ui_layout.cpp
  test_deploy_progress.cpp
  test_popups.cpp
  test_task_dialog.cpp
  test_tmffun.cpp
)

# 界面数据层（页面与字段）被单测直接覆盖：它不依赖窗口，也不依赖 ATL/WTL，
# 所以能编进测试目标而不必把 ATL 拖进来。窗口那一层由 --ui-smoke-test 负责。
target_sources(osp_unit_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/host/ui/ui_pages.cpp
  # TSBOX 弹窗：单测要能直接调 smokeChoiceDialog 验尺寸与返回值
  ${CMAKE_SOURCE_DIR}/host/ui/popups.cpp
  ${CMAKE_SOURCE_DIR}/host/ui/task_dialog.cpp
  ${CMAKE_SOURCE_DIR}/host/ui/skin.cpp
  ${CMAKE_SOURCE_DIR}/host/ui/tmffun.cpp
  # 对话框内容区与页面宿主（duilib 控件树 + dui* 门面）：弹窗冒烟走的就是它
  ${CMAKE_SOURCE_DIR}/host/ui/dui_page.cpp
)
target_include_directories(osp_unit_tests PRIVATE ${CMAKE_SOURCE_DIR}/host/ui)

target_link_libraries(osp_unit_tests PRIVATE osp::core duilib user32 gdi32 comctl32)
target_include_directories(osp_unit_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/third_party
  ${CMAKE_SOURCE_DIR}/third_party/pugixml
)

# 测试跑在控制台，且**不提权**：测试目标要能在任何会话（含 CI 的非提权步骤）里直接跑，
# 所以显式钉 asInvoker，避免误继承产品那边的 requireAdministrator。
target_link_options(osp_unit_tests PRIVATE
  "/SUBSYSTEM:CONSOLE,6.01"
  "/MANIFESTUAC:level='asInvoker' uiAccess='false'"
)

# 假 sysprep.exe：单测用它验证 run() 的「退出码 + 成功标记」判定，
# 免得为了证明这条判定就真的把跑测试的机器封一次（不可逆）。
add_executable(osp_fake_sysprep fake_sysprep.cpp)
target_link_options(osp_fake_sysprep PRIVATE "/SUBSYSTEM:CONSOLE,6.01")
add_dependencies(osp_unit_tests osp_fake_sysprep)
target_compile_definitions(osp_unit_tests PRIVATE OSP_FAKE_SYSPREP="$<TARGET_FILE:osp_fake_sysprep>")
target_compile_definitions(
  osp_unit_tests PRIVATE OSP_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/integration/fixtures"
)

add_test(NAME unit COMMAND osp_unit_tests)
