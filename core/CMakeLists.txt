# core —— 静态库，ospt 与 osptd 共用
add_library(osp_core STATIC
  src/version.cpp
  config/config.cpp
  config/ini.cpp
  log/log.cpp
  sysinfo/sysinfo.cpp
  sysinfo/tweakscheck.cpp
  sysinfo/envcheck.cpp
  runplan/runplan.cpp
  unattend/unattend.cpp
  # M5 新增：Windows 7 兼容层与部署运行时内核
  win7/win7compat.cpp
  deploy/deploy.cpp

  deploy/deploy_screen.cpp

  presentation/presentation.cpp

  presentation/module_grid.cpp


  presentation/module_color_bar.cpp

  presentation/module_image.cpp
  deploy/preflight.cpp
  # M10 新增：部署进度的结构化解析（osptd -> ospt 的进度行）
  deploy/progress_line.cpp
  # M6 新增：驱动注入（两种模式）与 sysprep 编排
  dism/dism.cpp
  srsinject/srsinject.cpp
  sysprep/sysprep.cpp
  # 工序 11 新增：把驱动包注入运行中的系统（在线注入，不走 RegLoadKey）
  drvpack/drvpack.cpp
  # 工序 2 的取证层：按 HWID 枚举设备并归到驱动包（SetupAPI，只读）
  drvinv/drvinv.cpp
  # M9 新增：注册表 RAII 与封装前设置应用
  regio/regio.cpp
  prepare/prepare.cpp
  # 封装全流程编排（体检 → 设置 → 应答文件 → sysprep → 取证）
  pipeline/pipeline.cpp
  # 闸门工序（1/3/6/9）的现场取证：判定 SC 那几个 XP 时代动作在现代系统上还成不成立
  sysprep/stepprobe.cpp
  # 工序 1/3/6/9 的等价实现：把这四步的目的翻成 NT6 能做的事（CDD 兜底 / 组件存储的账 / HAL 核对）
  gates/gates.cpp
  # 工序 5：封装文件就位（组件核对 + 应答文件随映像 + NT5 Sysprep.inf）
  sysprep/sysprep_files.cpp
  # 一键修复：体检 → 可修项 → 执行（界面与 --repair 共用）
  repair/repair.cpp
  # 工序 12：把部署组件（osptd + 运行计划）铺到目标机并验证能拉起
  runtime/deploy_install.cpp

  runtime/deploy_register.cpp
  # M10 新增：OEM 信息识别（读 BIOS 标识 + 导入 SC 的 nt6/nt5.ini）
  oem/oem.cpp
  # M10 新增：SC 自带的系统优化表（27 条原始数据）
  tweaks/tweaks.cpp
  # SC 配置导入：Scset.ini 设置段 + .sc 归档（ZipCrypto + raw DEFLATE）
  scimport/scimport.cpp
  # 补丁安装：扫描 .msu/.cab/.exe 并规划 DISM /add-package
  hotfix/hotfix.cpp
  # M10 新增：MD5（SC 的文件防篡改校验用的就是 MD5）
  crypto/md5.cpp
  # M10 新增：宽带（PPPoE）静默创建
  netcfg/pppoe.cpp
  # pugixml 以源码形式编入（MIT，见 third_party/LICENSES.md）
  ${CMAKE_SOURCE_DIR}/third_party/pugixml/pugixml.cpp
  # miniz 以源码形式编入（MIT）：只用到 raw inflate 与 crc32，.sc 归档解压
  ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz_tinfl.c
  ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c
)
add_library(osp::core ALIAS osp_core)

target_include_directories(osp_core PUBLIC include)
# 第三方单头文件（nlohmann/json、pugixml）只在实现里用，不对外暴露
target_include_directories(osp_core PRIVATE
  ${CMAKE_SOURCE_DIR}/third_party
  ${CMAKE_SOURCE_DIR}/third_party/pugixml
  ${CMAKE_SOURCE_DIR}/third_party/miniz
)
# miniz 只用到解压与 crc32，不编译压缩部分（省掉 miniz_tdef.c）
target_compile_definitions(osp_core PRIVATE MINIZ_NO_DEFLATE_APIS)
target_compile_features(osp_core PUBLIC cxx_std_20)

# 杀软状态走 WMI（root\SecurityCenter2），需要 COM 与 WMI 的运行库
# advapi32：《ProductName》要从注册表读（RegGetValueW，Vista+）
# netapi32：NetGetJoinInformation（体检的域加入检查）
# bcrypt：BCryptGenRandom（备份文件名与部署暂存目录的随机名）
target_link_libraries(
    osp_core
    PRIVATE wbemuuid ole32 oleaut32 advapi32 netapi32 iphlpapi ws2_32 rasapi32 setupapi
            msimg32 gdi32 user32 bcrypt
)
# msimg32: AlphaBlend —— 背景图上的渐变压暗只能用带 alpha 的位图混合，
# FillRect 没有 alpha，会把图整片盖成实色（Win2000 起系统自带）
