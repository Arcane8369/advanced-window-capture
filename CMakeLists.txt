cmake_minimum_required(VERSION 3.28)

project(advanced-window-capture
    VERSION 0.1.0
    DESCRIPTION "Advanced Window Capture - OBS 独立窗口采集源，支持 WS_EX_TOOLWINDOW 顶层窗口"
    LANGUAGES C CXX
)

if(NOT WIN32)
    message(FATAL_ERROR "本项目仅支持 Windows（依赖 Win32 / D3D11 / WGC）。")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "OBS 33.0.1 x64 插件必须 64 位构建。")
endif()

# ---------------------------------------------------------------------------
# 运行时库：静态链接 CRT（/MT）
#
# OBS 自带 vcruntime140.dll，而本插件用 VS 2026（v14.5x）工具集编译，
# 动态 CRT 可能因运行库版本不匹配导致 DLL 加载失败。静态链接可彻底解耦。
# ---------------------------------------------------------------------------
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
find_package(OBS REQUIRED)

# ---------------------------------------------------------------------------
# 目标
# ---------------------------------------------------------------------------
add_library(awc-window-capture MODULE
    src/plugin-main.c
    src/awc-source.c
    src/awc-enum.c
    src/awc-enum.h
    src/awc-match.c
    src/awc-match.h
    src/awc-backend-wgc.c
    src/awc-backend-wgc.h
    src/awc-backend-dc.c
    src/awc-backend-dc.h
    src/awc-audio.cpp
    src/awc-audio.h
)

target_include_directories(awc-window-capture PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"    # 必须在前：提供 obsconfig.h
)

target_compile_definitions(awc-window-capture PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    # OBS 头文件在 Windows 下按 w32-pthreads 编译
    PTW32_STATIC_LIB
)

target_compile_options(awc-window-capture PRIVATE
    /utf-8                 # 源码含中文注释，必须显式指定，否则按 GBK 误解析
    /W3
    /permissive-
    /Zc:__cplusplus
)

target_link_libraries(awc-window-capture PRIVATE
    OBS::libobs
    user32
    gdi32
    dwmapi
    d3d11
    dxgi
    ole32
    # WASAPI 进程回环：ActivateAudioInterfaceAsync 在 mmdevapi.lib
    mmdevapi
    propsys
)

set_target_properties(awc-window-capture PROPERTIES
    OUTPUT_NAME "awc-window-capture"
    PREFIX ""                       # 不生成 libawc-... 前缀
    FOLDER "plugins"
)

# ---------------------------------------------------------------------------
# 安装布局：插件包目录，dll 放在 bin/64bit/ 下
#
#   <prefix>/obs-studio/plugins/<Plugin>/bin/64bit/<Plugin>.dll
#   <prefix>/obs-studio/plugins/<Plugin>/data/locale/*.ini
#
# 这是 OBS 官方插件包的经典布局（loader 先找 bin/64bit 再找根目录），
# 从 OBS 27 到 33 都能识别，旧版 OBS 同样可用。
#
# 于是 `cmake --install ... --prefix "C:/ProgramData"` 会直接落到
#   C:\ProgramData\obs-studio\plugins\awc-window-capture\
# 免安装版则把 prefix 指向 <OBS 根目录>，落到 <OBS>/plugins/awc-window-capture/
# ---------------------------------------------------------------------------
set(AWC_BUNDLE_DIR "obs-studio/plugins/awc-window-capture")

install(TARGETS awc-window-capture
    RUNTIME DESTINATION "${AWC_BUNDLE_DIR}/bin/64bit"
    LIBRARY DESTINATION "${AWC_BUNDLE_DIR}/bin/64bit"
)

install(DIRECTORY data/
    DESTINATION "${AWC_BUNDLE_DIR}/data"
    FILES_MATCHING PATTERN "*.ini"
)

# ---------------------------------------------------------------------------
# 便捷目标：构建后直接装到系统插件目录（需显式开启）
#
# 目标目录固定为 %ProgramData%\obs-studio\plugins\awc-window-capture，
# 与 OBS 33 的插件包约定一致，不写入 OBS 安装目录。
# ---------------------------------------------------------------------------
option(AWC_INSTALL_TO_SYSTEM "构建后复制到 %ProgramData%\\obs-studio\\plugins" OFF)
if(AWC_INSTALL_TO_SYSTEM)
    set(AWC_PROGRAM_DATA "$ENV{ProgramData}" CACHE PATH "%ProgramData% 路径")
    add_custom_command(TARGET awc-window-capture POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "${AWC_PROGRAM_DATA}/obs-studio/plugins/awc-window-capture/bin/64bit"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "${AWC_PROGRAM_DATA}/obs-studio/plugins/awc-window-capture/data/locale"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:awc-window-capture>"
                "${AWC_PROGRAM_DATA}/obs-studio/plugins/awc-window-capture/bin/64bit/awc-window-capture.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/data/locale"
                "${AWC_PROGRAM_DATA}/obs-studio/plugins/awc-window-capture/data/locale"
        COMMENT "已复制插件到 ${AWC_PROGRAM_DATA}/obs-studio/plugins/awc-window-capture"
    )
endif()

# ---------------------------------------------------------------------------
# 阶段 1 验证程序（独立可执行，不依赖 OBS）
# ---------------------------------------------------------------------------
add_executable(wgc-test EXCLUDE_FROM_ALL tests/wgc-test.cpp)
target_compile_definitions(wgc-test PRIVATE UNICODE _UNICODE)
target_compile_options(wgc-test PRIVATE /utf-8 /W3
    /D_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS)
target_link_libraries(wgc-test PRIVATE
    user32 gdi32 d3d11 dxgi dwmapi windowscodecs ole32 WindowsApp)

# ---------------------------------------------------------------------------
# 枚举 / 匹配模块的独立验证程序（纯 Win32，不依赖 OBS）
# ---------------------------------------------------------------------------
add_executable(enum-test EXCLUDE_FROM_ALL
    tests/enum-test.c
    src/awc-enum.c
    src/awc-match.c
)
target_compile_definitions(enum-test PRIVATE UNICODE _UNICODE)
target_compile_options(enum-test PRIVATE /utf-8 /W3)
target_link_libraries(enum-test PRIVATE user32 gdi32 dwmapi psapi)

message(STATUS "----------------------------------------------------------")
message(STATUS "Advanced Window Capture ${PROJECT_VERSION}")
message(STATUS "  生成器      : ${CMAKE_GENERATOR}")
message(STATUS "  OBS 安装    : ${OBS_INSTALL_DIR}")
message(STATUS "  OBS 源码    : ${OBS_SOURCE_DIR}")
message(STATUS "  构建类型    : ${CMAKE_BUILD_TYPE}")
message(STATUS "----------------------------------------------------------")
