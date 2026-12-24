# host —— 主程序 ospt.exe
#
# 子系统是 WINDOWS（不是 CONSOLE）：正常启动只出现配置界面，不再附带命令行窗口。
# /ENTRY:mainCRTStartup 让入口仍是标准的 main()，CLI 与 --ui-smoke-test 的输出
# 靠 main.cpp 里 attachParentConsoleIfNeeded() 回落到父控制台（仅当 stdout 不可用时）。
#
# manifest 保持 asInvoker：界面和真正需要权限的操作由 main() 自检后用 runas 提权。
# 若写 requireAdministrator，未提权的 CreateProcess 会直接以 740 拒绝，代码没机会执行。
# 提权副本的退出码和 CLI 输出会回传给调用方；只读开关不自动提权。

add_executable(ospt
  main.cpp
  # M9：封装前设置的命令行（--prepare / --rollback / --prepare-selftest）
  cli_prepare.cpp
  # M10：OEM 识别与 SC OEM 档案导入（--oem-detect / --import-oem）
  cli_oem.cpp
  # M10：一键修复（--repair，等同 SC 的 Btn_OsRepair）
  cli_repair.cpp
  # 全流程封装（--pack：体检 → 设置 → 应答文件 → sysprep → 关机）
  cli_pack.cpp
  # 工序 11 的独立入口（--adjust-drivers：把驱动包注入运行中的系统）
  cli_drv.cpp
  # 工序 1/3/5/6/9 等价实现的独立入口（--stage-check：不改系统就能取证）
  cli_stages.cpp
  # SC 配置导入（--import-sc：Scset.ini 设置段 / .sc 归档）
  cli_scimport.cpp
  # 补丁安装（--hotfix：扫描 .msu/.cab/.exe → DISM /add-package）
  cli_hotfix.cpp
  # M7a：主窗与交互层（外壳与页面都由 ui/dui_page.cpp 的 duilib 宿主渲染）
  ui/ui_frame.cpp
  cli_oem_logo.cpp
  ui/ui_pages.cpp
  # 自绘皮肤层：分组框/按钮/勾选/单选/导航全部自绘（几何仍按 DFM）
  ui/skin.cpp
  # M10：在界面里拉起 osptd 并读回结构化进度（运行页 / 完成页）
  ui/deploy_runner.cpp
  # 全流程封装的工作线程（「开始封装」）
  ui/pack_runner.cpp
  # M10：SC 的小确认弹窗 TSBOX（重启方式 / 宽带创建方式）
  ui/popups.cpp
  # M10：SC 的任务对话框 TTLMF（添加任务）
  ui/task_dialog.cpp
  # M10：SC 的高级设置总窗体 TMFFUN（18 个页签，本轮排前三页）
  ui/tmffun.cpp
  # duilib 通用页面宿主：Page 模型 → duilib 控件树（全部页面共用一条渲染路径）
  ui/dui_page.cpp
)

target_link_options(ospt PRIVATE
  "/SUBSYSTEM:WINDOWS,6.01"
  "/ENTRY:mainCRTStartup"
  # GUI 子系统保证双击/无参数只有 UI，没有命令行黑框。
  # 要命令行窗口时用 ospt --console；CLI 输出由 main.cpp 按需挂回父控制台。
  # 清单保持 asInvoker：requireAdministrator 会让 CreateProcess 在未提权时直接拒绝
  # （740），代码里的自动提权逻辑就没机会跑。改成 asInvoker + 启动时自检 + runas 重启。
  "/MANIFESTUAC:level='asInvoker' uiAccess='false'"
  # 没有这条依赖，InitCommonControlsEx 只会加载 comctl32 v5 —— 按钮、复选框、
  # 页签全是 Win95 的立体灰样式，整个界面看着就"粗糙"。加 v6 才有视觉样式。
  #
  # 这里必须用清单**文件**，不能用 /MANIFESTDEPENDENCY 那串转义字符串：
  # 在 Ninja 生成器下内层引号会被原样交给 link.exe，生成出
  #   <assemblyIdentity "type='win32' name='Microsoft.Windows.Common-Controls' .../>
  # 这种非法 XML（type 属性名被吃掉、前面多一个引号）。进程加载时直接报
  # 「应用程序的并行配置不正确」，连 main 都进不去 —— guest 实测踩过，
  # 事件日志里是 SideBySide 事件 59「清单第 11 行出现错误，无效的 Xml 语法」。
  "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/ospt.manifest"
)

target_link_libraries(ospt PRIVATE osp::core duilib comctl32 comdlg32 shell32 uxtheme)

# WTL 10 头文件库（MS-PL，见 third_party/WTL/MANIFEST.json 与 third_party/LICENSES.md）。
# 依赖 ATL：VS 装了 Microsoft.VisualStudio.Component.VC.ATL 之后，ATL 的头与库
# 会随 VC 工具集一起进入包含/库搜索路径，不必在这里额外指。
target_include_directories(ospt PRIVATE ${CMAKE_SOURCE_DIR}/third_party/WTL/Include)

# --ui-smoke-test 的 JSON 报告用 nlohmann/json（MIT）
target_include_directories(ospt PRIVATE ${CMAKE_SOURCE_DIR}/third_party)
