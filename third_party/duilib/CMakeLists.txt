# duilib 静态库（MIT，另见 duilib license.txt / directui license.txt）
#
# 源文件逐字节取自上游（GBK 编码、CRLF 换行，见 MANIFEST.json），因此：
#   - 用 /source-charset:.936 读源码（顶层 /utf-8 会把 GBK 注释读坏）
#   - /w /WX- 关掉本项目对第三方代码的 /W4 /WX 约束
# 许可证登记在 third_party/LICENSES.md。

file(GLOB DUILIB_SRC CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Core/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Control/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Layout/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Utils/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Utils/*.c")

add_library(duilib STATIC ${DUILIB_SRC})

target_include_directories(duilib PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/Core
  ${CMAKE_CURRENT_SOURCE_DIR}/Control
  ${CMAKE_CURRENT_SOURCE_DIR}/Layout
  ${CMAKE_CURRENT_SOURCE_DIR}/Utils)

# 使用方（host）也要拿到 UILIB_STATIC，否则 DUILIB_API 会按 dllimport 声明
target_compile_definitions(duilib PUBLIC UILIB_STATIC)

if(MSVC)
  # 整体替换 COMPILE_OPTIONS：顶层给全项目的 /W4 /WX /utf-8 /permissive- NOMINMAX
  # 对 2013 年的 GBK 源码都不适用：
  #   - /utf-8 与 /source-charset:.936 互斥（cl D8016）
  #   - C++17 起 std::byte 与 Windows 的 byte 在 using namespace std 下二义
  #   - 老代码里有 `CComboBodyUI::CComboBodyUI(...)` 这种类内限定构造函数、
  #     依赖 windows.h 的 min/max 宏
  # 所以用 C++14 + /permissive + /UNOMINMAX 编它，警示全关。
  set_target_properties(duilib PROPERTIES
    CXX_STANDARD 14
    CXX_STANDARD_REQUIRED ON
    COMPILE_OPTIONS "/w;/WX-;/permissive;/EHsc;/UNOMINMAX;/source-charset:.936;/execution-charset:utf-8")
endif()
