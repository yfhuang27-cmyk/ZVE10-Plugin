cmake_minimum_required(VERSION 3.16)
project(zve10plugin LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 14)

option(ZVP_BUILD_HOST_TESTS "构建主机端单元测试" OFF)
option(ZVP_BUILD_MODE_DIAL_DEMO "Build the LVGL host mode dial demonstration" OFF)
option(ZVP_LANG_EN "构建英文版 UI 插件" OFF)
option(ZVP_LANG_VI "Build the Vietnamese UI" OFF)
option(ZVP_LANG_JA "Build the Japanese UI" OFF)
option(ZVP_LANG_TH "Build the Thai UI" OFF)
option(ZVP_LANG_ID "Build the Indonesian UI" OFF)
option(ZVP_LANG_TW "Build the Traditional Chinese UI" OFF)
option(ZVP_ENABLE_CAPTURE_PROBE "启用静态拍照逆向测绘探针 LD_PRELOAD 钩子" OFF)
option(ZVP_ENABLE_RAW14_PATCH "启用 RAW 位深运行期补丁（机械/静音 × 单拍/连拍/包围，仅修改 av-cam RAM）" ON)
option(ZVP_ENABLE_AWB_PATCH "启用白平衡优化运行期补丁（AWB 氛围/白色优先参数，仅修改 av-cam RAM）" ON)

# 构建预设：
#   FULL   - 完整版（默认，全部功能开启；单独传入 -DZVP_FEAT_XXX=OFF 仍生效）
#   LITE   - 精简版（仅保留必选底座 + 滤镜(V3+V1Fuji双包/左滑抽屉/Fn默认透传可在操控页开启长按呼出滤镜) + 屏幕校色 + 原厂菜单/Fn全触控）
#   CUSTOM - 自定义裁剪（按各项 ZVP_FEAT_* 布尔选项自由组合，自动校验模块依赖）
set(ZVP_PROFILE "FULL" CACHE STRING "构建预设: FULL / LITE / CUSTOM")
set_property(CACHE ZVP_PROFILE PROPERTY STRINGS FULL LITE CUSTOM)
string(TOUPPER "${ZVP_PROFILE}" ZVP_PROFILE_UPPER)
if(NOT ZVP_PROFILE_UPPER STREQUAL "FULL" AND
   NOT ZVP_PROFILE_UPPER STREQUAL "LITE" AND
   NOT ZVP_PROFILE_UPPER STREQUAL "CUSTOM")
    message(FATAL_ERROR "无效的 ZVP_PROFILE='${ZVP_PROFILE}'，可选值: FULL / LITE / CUSTOM")
endif()

option(ZVP_FEAT_LUT "启用色彩滤镜引擎与左滑滤镜抽屉 (含 V3 68 款内置滤镜)" ON)
option(ZVP_FEAT_LUT_LEGACY_V1 "内置 V1Fuji 11 款富士滤镜包 (依赖 ZVP_FEAT_LUT，约占 29 KB)" ON)
option(ZVP_FEAT_COLOR_CAL "启用屏幕校色工作台与监看还原" ON)
option(ZVP_FEAT_NATIVE_TOUCH "启用原厂菜单与 Fn 面板全触控" ON)
option(ZVP_FEAT_PALETTE "启用二维调色盘浮窗与 Fn 长按呼出 (依赖 ZVP_FEAT_LUT)" ON)
option(ZVP_FEAT_ASPECT "启用纵横比遮罩工作台" ON)
option(ZVP_FEAT_PB_FOCUS "启用回放对焦框叠加 (依赖 ZVP_FEAT_NATIVE_TOUCH)" ON)
option(ZVP_FEAT_HIRES "启用视频采样与码率增强 (4.9K 超采 / 全幅合并 1080p)" ON)
option(ZVP_FEAT_SAFETY_SHUTTER "启用自定义安全快门模块" ON)
option(ZVP_FEAT_FOCUS_BRACKET "启用对焦包围模块" ON)
option(ZVP_FEAT_FILM_BRACKET "启用胶片模拟包围模块 (依赖 ZVP_FEAT_LUT)" ON)
option(ZVP_FEAT_DOUBLE_EXP "启用双重曝光模块" ON)
option(ZVP_FEAT_POSE_GUIDE "启用人像姿势线稿引导模块" ON)
option(ZVP_FEAT_SOUND "启用自定义快门音与左上角迷你浮窗" ON)
option(ZVP_FEAT_ZOOM_LEVER "启用变焦拨杆 W/T 重映射与虚拟模式拨盘" ON)
option(ZVP_FEAT_WIFI5G "启用中国区 5GHz Wi-Fi 解锁模块" ON)
option(ZVP_FEAT_FILE_SHARE "启用无线文件共享模块 (HTTP 扫码相册 / FTP 推图)" ON)
option(ZVP_FEAT_VIDEO_META "启用录像元数据 Sidecar JSON 输出 (依赖 ZVP_FEAT_ZOOM_LEVER)" ON)
option(ZVP_FEAT_LIVE_PHOTO "启用实况照片封装与静态封面预览" ON)
option(ZVP_FEAT_RACK_FOCUS "启用 A-B 自动拉焦浮窗与工具页入口 (依赖 ZVP_FEAT_ZOOM_LEVER)" ON)
option(ZVP_FEAT_FILTER_LOG "启用拍照滤镜记录模块 (记录 DSC 文件名与滤镜映射)" ON)
option(ZVP_FEAT_REC_LOCK "启用录像自动锁定 AWB/AE 与手动 AWB 锁定模块" ON)
option(ZVP_FEAT_CRAW "启用 2K/HD 30P 硬件 cRAW 与 USB 外录模块" OFF)
option(ZVP_FEAT_WIFI_SHELL "启用 Wi-Fi Debug Shell 无线调试服务 (TCP 9023)" OFF)
option(ZVP_FEAT_BEAUTY_PROBE "启用人像美颜/柔肤只读探针与实验覆盖" ON)

set(ZVP_LANG_COUNT 0)
foreach(_l IN ITEMS ZVP_LANG_EN ZVP_LANG_VI ZVP_LANG_JA ZVP_LANG_TH ZVP_LANG_ID ZVP_LANG_TW)
    if(${_l})
        math(EXPR ZVP_LANG_COUNT "${ZVP_LANG_COUNT} + 1")
    endif()
endforeach()
if(ZVP_LANG_COUNT GREATER 1)
    message(FATAL_ERROR "Select only one UI language")
endif()
if(ZVP_BUILD_MODE_DIAL_DEMO AND NOT ZVP_BUILD_HOST_TESTS)
    message(FATAL_ERROR "The mode dial demonstration requires ZVP_BUILD_HOST_TESTS")
endif()

set(ZVP_ALL_FEATURES
    LUT
    LUT_LEGACY_V1
    COLOR_CAL
    NATIVE_TOUCH
    PALETTE
    ASPECT
    PB_FOCUS
    HIRES
    SAFETY_SHUTTER
    FOCUS_BRACKET
    FILM_BRACKET
    DOUBLE_EXP
    POSE_GUIDE
    SOUND
    ZOOM_LEVER
    WIFI5G
    FILE_SHARE
    VIDEO_META
    LIVE_PHOTO
    RACK_FOCUS
    FILTER_LOG
    REC_LOCK
    CRAW
    WIFI_SHELL
    BEAUTY_PROBE
)

if(ZVP_PROFILE_UPPER STREQUAL "LITE")
    # 精简版锁定规格：底座 + 滤镜(V2+V1双包、左滑抽屉、Fn 默认透传并支持操控页开启长按呼出滤镜) + 屏幕校色 + 原厂菜单/Fn触控
    foreach(_f IN LISTS ZVP_ALL_FEATURES)
        set(ZVP_EFF_FEAT_${_f} OFF)
    endforeach()
    set(ZVP_EFF_FEAT_LUT ON)
    set(ZVP_EFF_FEAT_LUT_LEGACY_V1 ON)
    set(ZVP_EFF_FEAT_COLOR_CAL ON)
    set(ZVP_EFF_FEAT_NATIVE_TOUCH ON)
    set(ZVP_EFF_RAW14_PATCH OFF)
    set(ZVP_EFF_AWB_PATCH OFF)
else()
    foreach(_f IN LISTS ZVP_ALL_FEATURES)
        if(ZVP_FEAT_${_f})
            set(ZVP_EFF_FEAT_${_f} ON)
        else()
            set(ZVP_EFF_FEAT_${_f} OFF)
        endif()
    endforeach()
    set(ZVP_EFF_RAW14_PATCH ${ZVP_ENABLE_RAW14_PATCH})
    set(ZVP_EFF_AWB_PATCH ${ZVP_ENABLE_AWB_PATCH})
endif()

# 自动模块依赖收敛（防止无效组合导致编译/链接失败）
if(NOT ZVP_EFF_FEAT_LUT)
    if(ZVP_EFF_FEAT_LUT_LEGACY_V1)
        message(STATUS "[ZVP] ZVP_FEAT_LUT=OFF -> 自动关闭 ZVP_FEAT_LUT_LEGACY_V1")
        set(ZVP_EFF_FEAT_LUT_LEGACY_V1 OFF)
    endif()
    if(ZVP_EFF_FEAT_PALETTE)
        message(STATUS "[ZVP] ZVP_FEAT_LUT=OFF -> 自动关闭 ZVP_FEAT_PALETTE")
        set(ZVP_EFF_FEAT_PALETTE OFF)
    endif()
    if(ZVP_EFF_FEAT_FILM_BRACKET)
        message(STATUS "[ZVP] ZVP_FEAT_LUT=OFF -> 自动关闭 ZVP_FEAT_FILM_BRACKET")
        set(ZVP_EFF_FEAT_FILM_BRACKET OFF)
    endif()
    if(ZVP_EFF_FEAT_FILTER_LOG)
        message(STATUS "[ZVP] ZVP_FEAT_LUT=OFF -> 自动关闭 ZVP_FEAT_FILTER_LOG")
        set(ZVP_EFF_FEAT_FILTER_LOG OFF)
    endif()
endif()
if(NOT ZVP_EFF_FEAT_NATIVE_TOUCH AND ZVP_EFF_FEAT_PB_FOCUS)
    message(STATUS "[ZVP] ZVP_FEAT_NATIVE_TOUCH=OFF -> 自动关闭 ZVP_FEAT_PB_FOCUS")
    set(ZVP_EFF_FEAT_PB_FOCUS OFF)
endif()
if(NOT ZVP_EFF_FEAT_ZOOM_LEVER AND ZVP_EFF_FEAT_VIDEO_META)
    message(STATUS "[ZVP] ZVP_FEAT_ZOOM_LEVER=OFF -> 自动关闭 ZVP_FEAT_VIDEO_META (依赖 PP/WB/拍摄状态读取)")
    set(ZVP_EFF_FEAT_VIDEO_META OFF)
endif()
if(NOT ZVP_EFF_FEAT_ZOOM_LEVER AND ZVP_EFF_FEAT_RACK_FOCUS)
    message(STATUS "[ZVP] ZVP_FEAT_ZOOM_LEVER=OFF -> 自动关闭 ZVP_FEAT_RACK_FOCUS (依赖变焦拨杆 MF 调焦驱动)")
    set(ZVP_EFF_FEAT_RACK_FOCUS OFF)
endif()

# 公共图像编解码层（JPEG 元数据/EXIF/tjpgd 软解/软编/RGB565 抖动渲染/目录列图）：
# 只要启用双重曝光、人像美颜或实况照片之一即自动引入，三者彼此完全独立。
set(ZVP_NEED_IMG_CODEC OFF)
if(ZVP_EFF_FEAT_DOUBLE_EXP OR ZVP_EFF_FEAT_BEAUTY_PROBE OR ZVP_EFF_FEAT_LIVE_PHOTO)
    set(ZVP_NEED_IMG_CODEC ON)
endif()

set(ZVP_FEAT_DEFS "")
set(ZVP_ENABLED_FEAT_LIST "")
set(ZVP_DISABLED_FEAT_LIST "")
foreach(_f IN LISTS ZVP_ALL_FEATURES)
    if(ZVP_EFF_FEAT_${_f})
        list(APPEND ZVP_FEAT_DEFS "ZVP_FEAT_${_f}=1")
        list(APPEND ZVP_ENABLED_FEAT_LIST "${_f}")
    else()
        list(APPEND ZVP_FEAT_DEFS "ZVP_FEAT_${_f}=0")
        list(APPEND ZVP_DISABLED_FEAT_LIST "${_f}")
    endif()
endforeach()
if(ZVP_NEED_IMG_CODEC)
    list(APPEND ZVP_FEAT_DEFS "ZVP_NEED_IMG_CODEC=1")
else()
    list(APPEND ZVP_FEAT_DEFS "ZVP_NEED_IMG_CODEC=0")
endif()
message(STATUS "[ZVP] Profile=${ZVP_PROFILE_UPPER} Enabled=[${ZVP_ENABLED_FEAT_LIST}] Disabled=[${ZVP_DISABLED_FEAT_LIST}]")

# 复用 third_party/lvgl/src/libs/tjpgd（ChaN TJpgDec）：
# 源码不修改子模块，在构建目录生成一份启用 1/1..1/8 原生缩放的配置副本。
set(ZVP_TJPGD_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl/src/libs/tjpgd")
set(ZVP_TJPGD_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/zvp_tjpgd")
set(ZVP_TJPGD_SOURCES "")
if(ZVP_NEED_IMG_CODEC OR ZVP_EFF_FEAT_POSE_GUIDE)
    file(MAKE_DIRECTORY "${ZVP_TJPGD_GEN_DIR}")
    configure_file("${ZVP_TJPGD_SRC_DIR}/tjpgd.c" "${ZVP_TJPGD_GEN_DIR}/tjpgd.c" COPYONLY)
    file(READ "${ZVP_TJPGD_SRC_DIR}/tjpgd.h" ZVP_TJPGD_H_RAW)
    string(REPLACE "#include \"../../lv_conf_internal.h\"" "#ifndef LV_USE_TJPGD\n#define LV_USE_TJPGD 1\n#endif" ZVP_TJPGD_H_OUT "${ZVP_TJPGD_H_RAW}")
    file(WRITE "${ZVP_TJPGD_GEN_DIR}/tjpgd.h" "${ZVP_TJPGD_H_OUT}")
    file(READ "${ZVP_TJPGD_SRC_DIR}/tjpgdcnf.h" ZVP_TJPGD_CNF_RAW)
    string(REPLACE "#define JD_USE_SCALE    0" "#define JD_USE_SCALE    1" ZVP_TJPGD_CNF_OUT "${ZVP_TJPGD_CNF_RAW}")
    string(REPLACE "#define JD_SZBUF        512" "#define JD_SZBUF        4096" ZVP_TJPGD_CNF_OUT "${ZVP_TJPGD_CNF_OUT}")
    string(REPLACE "#define JD_FASTDECODE   1" "#define JD_FASTDECODE   2" ZVP_TJPGD_CNF_OUT "${ZVP_TJPGD_CNF_OUT}")
    file(WRITE "${ZVP_TJPGD_GEN_DIR}/tjpgdcnf.h" "${ZVP_TJPGD_CNF_OUT}")
    set(ZVP_TJPGD_SOURCES "${ZVP_TJPGD_GEN_DIR}/tjpgd.c")
endif()

# 复用 third_party/lvgl/src/libs/lodepng（LodePNG, zlib 许可）：
# 源码不修改子模块，在构建目录生成仅含解码器、无 LVGL 依赖的配置副本供姿势引导直读 SD 散放 PNG。
set(ZVP_LODEPNG_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl/src/libs/lodepng")
set(ZVP_LODEPNG_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/zvp_lodepng")
set(ZVP_LODEPNG_SOURCES "")
if(ZVP_EFF_FEAT_POSE_GUIDE)
    file(MAKE_DIRECTORY "${ZVP_LODEPNG_GEN_DIR}")
    file(WRITE "${ZVP_LODEPNG_GEN_DIR}/zvp_lodepng_shim.h"
"#ifndef ZVP_LODEPNG_SHIM_H
#define ZVP_LODEPNG_SHIM_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef LV_USE_LODEPNG
#define LV_USE_LODEPNG 1
#endif
#define LV_ATTRIBUTE_EXTERN_DATA
#define LV_STDDEF_INCLUDE <stddef.h>
#define LODEPNG_NO_COMPILE_DISK
#define LODEPNG_NO_COMPILE_ENCODER
#define LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS
#define LODEPNG_NO_COMPILE_ERROR_TEXT
#define LODEPNG_NO_COMPILE_CPP
#define LODEPNG_MAX_ALLOC (16u * 1024u * 1024u)
#define lv_malloc(sz)       malloc(sz)
#define lv_realloc(p, sz)   realloc((p), (sz))
#define lv_free(p)          free(p)
#define lv_memcpy(d, s, n)  memcpy((d), (s), (n))
#define lv_memset(d, v, n)  memset((d), (v), (n))
typedef struct zvp_lp_buf {
    unsigned char *data;
    size_t data_size;
} zvp_lp_buf_t;
#define lv_draw_buf_t zvp_lp_buf_t
#define LV_COLOR_FORMAT_ARGB8888 0
static inline zvp_lp_buf_t *zvp_lp_buf_create(void *h, unsigned w, unsigned hp, int cf, unsigned stride)
{
    (void)h; (void)cf;
    if (w == 0u || hp == 0u || w > 4096u || hp > 4096u) return NULL;
    if ((uint64_t)w * (uint64_t)hp > 4000000ULL) return NULL;
    size_t bytes = (size_t)stride * (size_t)hp;
    if (bytes == 0u || bytes > LODEPNG_MAX_ALLOC) return NULL;
    zvp_lp_buf_t *b = (zvp_lp_buf_t *)malloc(sizeof(*b));
    if (!b) return NULL;
    b->data = (unsigned char *)malloc(bytes);
    if (!b->data) { free(b); return NULL; }
    b->data_size = bytes;
    return b;
}
static inline void zvp_lp_buf_destroy(zvp_lp_buf_t *b)
{
    if (!b) return;
    free(b->data);
    free(b);
}
#define lv_draw_buf_create_ex(h, w, hp, cf, st)   zvp_lp_buf_create((h), (w), (hp), (cf), (st))
#define lv_draw_buf_create_user(h, w, hp, cf, st) zvp_lp_buf_create((h), (w), (hp), (cf), (st))
#define lv_draw_buf_destroy(b)                    zvp_lp_buf_destroy(b)
#endif
")
    file(READ "${ZVP_LODEPNG_SRC_DIR}/lodepng.h" ZVP_LODEPNG_H_RAW)
    string(REPLACE "#include \"../../../lvgl.h\"" "#include \"zvp_lodepng_shim.h\"" ZVP_LODEPNG_H_OUT "${ZVP_LODEPNG_H_RAW}")
    file(WRITE "${ZVP_LODEPNG_GEN_DIR}/lodepng.h" "${ZVP_LODEPNG_H_OUT}")
    file(READ "${ZVP_LODEPNG_SRC_DIR}/lodepng.c" ZVP_LODEPNG_C_RAW)
    string(REPLACE "#include \"../../core/lv_global.h\"" "/* standalone build */" ZVP_LODEPNG_C_OUT "${ZVP_LODEPNG_C_RAW}")
    string(REPLACE "#define image_cache_draw_buf_handlers &(LV_GLOBAL_DEFAULT()->image_cache_draw_buf_handlers)" "#define image_cache_draw_buf_handlers NULL" ZVP_LODEPNG_C_OUT "${ZVP_LODEPNG_C_OUT}")
    file(WRITE "${ZVP_LODEPNG_GEN_DIR}/lodepng.c" "${ZVP_LODEPNG_C_OUT}")
    set(ZVP_LODEPNG_SOURCES "${ZVP_LODEPNG_GEN_DIR}/lodepng.c")
    set_source_files_properties("${ZVP_LODEPNG_GEN_DIR}/lodepng.c" PROPERTIES
        COMPILE_OPTIONS "-Wno-unused-function;-Wno-sign-compare;-Wno-type-limits;-Wno-unused-parameter;-Wno-implicit-fallthrough")
endif()

# 与宿主单元测试共享的纯 C 逻辑源文件（无相机平台强耦合）
set(ZVP_LOGIC_SOURCES
    src/zvp_gate.c
    src/zvp_recovery.c
    src/zvp_input_hook.c
    src/zvp_key_remap.c
)
if(ZVP_EFF_FEAT_WIFI5G)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_wifi5g.c)
endif()
if(ZVP_EFF_FEAT_FILE_SHARE)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_share.c)
endif()
if(ZVP_EFF_FEAT_SOUND)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_sound.c)
endif()
if(ZVP_EFF_FEAT_ASPECT)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_aspect.c)
endif()
if(ZVP_EFF_FEAT_HIRES)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_hires.c src/zvp_opengate.c)
endif()
if(ZVP_EFF_FEAT_LUT)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_lut.c)
endif()
if(ZVP_EFF_FEAT_COLOR_CAL)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_color_cal.c)
endif()
if(ZVP_EFF_FEAT_PALETTE)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_palette.c)
endif()
if(ZVP_EFF_FEAT_NATIVE_TOUCH)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_menu_touch.c)
endif()
if(ZVP_EFF_FEAT_PB_FOCUS)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_pb_focus.c)
endif()
if(ZVP_EFF_FEAT_SAFETY_SHUTTER)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_safety_shutter.c)
endif()
if(ZVP_EFF_FEAT_FOCUS_BRACKET)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_focus_bracket.c)
endif()
if(ZVP_EFF_FEAT_FILM_BRACKET)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_film_bracket.c)
endif()
if(ZVP_NEED_IMG_CODEC)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_double_exp.c)
endif()
if(ZVP_EFF_FEAT_POSE_GUIDE)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_pose.c)
endif()
if(ZVP_EFF_FEAT_FILTER_LOG)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_filter_log.c)
endif()
if(ZVP_EFF_FEAT_REC_LOCK)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_rec_lock.c)
endif()
if(ZVP_EFF_FEAT_CRAW)
    list(APPEND ZVP_LOGIC_SOURCES
        src/zvp_craw.c
        src/zvp_usb_rec.c
        src/zvp_usb_host_probe.c
    )
endif()
if(ZVP_EFF_FEAT_WIFI_SHELL)
    list(APPEND ZVP_LOGIC_SOURCES src/zvp_wifi_shell.c)
endif()
if(ZVP_EFF_FEAT_BEAUTY_PROBE)
    list(APPEND ZVP_LOGIC_SOURCES
        src/zvp_beauty_probe.c
        src/zvp_portrait_beauty.c
    )
endif()
if(ZVP_TJPGD_SOURCES)
    list(APPEND ZVP_LOGIC_SOURCES ${ZVP_TJPGD_SOURCES})
endif()
if(ZVP_LODEPNG_SOURCES)
    list(APPEND ZVP_LOGIC_SOURCES ${ZVP_LODEPNG_SOURCES})
endif()

set(ZVP_RAW14_PATCH_SOURCES "")
if(ZVP_EFF_RAW14_PATCH)
    set(ZVP_RAW14_PATCH_SOURCES src/zvp_raw14_patch.c)
endif()

set(ZVP_AWB_PATCH_SOURCES "")
if(ZVP_EFF_AWB_PATCH)
    set(ZVP_AWB_PATCH_SOURCES src/zvp_awb_patch.c)
endif()

# Virtual mode dial: pure state machine, layout and stock-model driver (host-testable)
set(ZVP_MODE_DIAL_SOURCES
    src/zvp_mode_dial.c
    src/zvp_mode_dial_layout.c
    src/zvp_mode_dial_driver.c
)
# LVGL view and glyph subsets (camera plugin and host demo).
# zvp_dial_fonts.c: tools/gen_dial_font.py, Roboto Condensed (SIL OFL 1.1).
set(ZVP_MODE_DIAL_VIEW_SOURCES
    src/zvp_mode_dial_view.c
    src/zvp_dial_fonts.c
)

if(NOT ZVP_BUILD_HOST_TESTS OR ZVP_BUILD_MODE_DIAL_DEMO)
    set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)
    set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "" FORCE)
    set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
    set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl/CMakeLists.txt")
        message(FATAL_ERROR "未找到 third_party/lvgl 源码，请先在仓库根目录运行: git submodule update --init --recursive")
    endif()
    add_subdirectory(third_party/lvgl)
endif()

# 相机端完整运行时注入库 libzve10plugin.so
if(NOT ZVP_BUILD_HOST_TESTS)
    target_compile_options(lvgl PRIVATE
        -fPIC
        -Os
        -fno-stack-protector
        -U_FORTIFY_SOURCE
        -D_FORTIFY_SOURCE=0
        -ffunction-sections
        -fdata-sections
    )
    # 编译期构造 GLIBC_2.4 libdl.so.2 符号归属桩，防止新工具链将 dlsym 绑定至 libc.so.6 (GLIBC_2.34)
    add_library(zvp_dl_stub SHARED cmake/dl_stub.c)
    set_target_properties(zvp_dl_stub PROPERTIES
        OUTPUT_NAME "dl"
        SOVERSION "2"
        VERSION "2"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/stub"
        NO_SONAME OFF
    )
    target_link_options(zvp_dl_stub PRIVATE
        -nostdlib
        -Wl,--soname,libdl.so.2
        -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/dl_stub.ver
    )

    # 编译期构造 GLIBC_2.4 libm.so.6 符号归属桩，防止新工具链将 sqrtf 绑定至 GLIBC_2.43
    add_library(zvp_m_stub SHARED cmake/m_stub.c)
    set_target_properties(zvp_m_stub PROPERTIES
        OUTPUT_NAME "m"
        SOVERSION "6"
        VERSION "6"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/stub"
        NO_SONAME OFF
    )
    target_link_options(zvp_m_stub PRIVATE
        -nostdlib
        -Wl,--soname,libm.so.6
        -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/m_stub.ver
    )

    if(ZVP_LANG_VI)
        set(ZVP_FONT_LANG vi)
    elseif(ZVP_LANG_JA)
        set(ZVP_FONT_LANG ja)
    elseif(ZVP_LANG_TH)
        set(ZVP_FONT_LANG th)
    elseif(ZVP_LANG_TW)
        set(ZVP_FONT_LANG tw)
    elseif(ZVP_LANG_ID OR ZVP_LANG_EN)
        # Bahasa Indonesia uses pure ASCII Latin letters and reuses the compact EN subset font.
        set(ZVP_FONT_LANG en)
    else()
        set(ZVP_FONT_LANG zh)
    endif()
    set(ZVP_FONT_SOURCES
        src/zvp_font_${ZVP_FONT_LANG}24.c
        src/zvp_font_${ZVP_FONT_LANG}20.c
        src/zvp_font_${ZVP_FONT_LANG}18.c
    )

    set(ZVP_ASM_FEATURE_SOURCES "")
    if(ZVP_EFF_FEAT_NATIVE_TOUCH)
        list(APPEND ZVP_ASM_FEATURE_SOURCES src/zvp_mtf_trampoline.S)
    endif()
    if(ZVP_EFF_FEAT_HIRES)
        list(APPEND ZVP_ASM_FEATURE_SOURCES src/zvp_hires_trampoline.S)
    endif()
    if(ZVP_EFF_FEAT_PB_FOCUS)
        list(APPEND ZVP_ASM_FEATURE_SOURCES src/zvp_e49750_trampoline.S)
    endif()
    if(ZVP_EFF_FEAT_BEAUTY_PROBE)
        list(APPEND ZVP_ASM_FEATURE_SOURCES src/zvp_beauty_trampoline.S)
    endif()

    set(ZVP_DIAL_FEATURE_SOURCES "")
    if(ZVP_EFF_FEAT_ZOOM_LEVER)
        list(APPEND ZVP_DIAL_FEATURE_SOURCES ${ZVP_MODE_DIAL_SOURCES} ${ZVP_MODE_DIAL_VIEW_SOURCES})
    endif()

    set(ZVP_UI_FEATURE_SOURCES "")
    if(ZVP_EFF_FEAT_LUT)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/overlay_lut_drawer.c)
    endif()
    if(ZVP_EFF_FEAT_COLOR_CAL OR ZVP_EFF_FEAT_ASPECT OR ZVP_EFF_FEAT_POSE_GUIDE OR ZVP_EFF_FEAT_PALETTE OR ZVP_EFF_FEAT_PB_FOCUS)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_color_cal.c)
    endif()
    if(ZVP_EFF_FEAT_HIRES OR ZVP_EFF_FEAT_SAFETY_SHUTTER OR ZVP_EFF_FEAT_VIDEO_META OR ZVP_EFF_FEAT_FILTER_LOG OR ZVP_EFF_FEAT_REC_LOCK OR ZVP_EFF_RAW14_PATCH OR ZVP_EFF_AWB_PATCH OR ZVP_EFF_FEAT_BEAUTY_PROBE)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_hires.c)
    endif()
    if(ZVP_EFF_FEAT_BEAUTY_PROBE)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_beauty.c)
    endif()
    if(ZVP_EFF_FEAT_FOCUS_BRACKET OR ZVP_EFF_FEAT_FILM_BRACKET OR ZVP_EFF_FEAT_DOUBLE_EXP OR ZVP_EFF_FEAT_SOUND OR ZVP_EFF_FEAT_FILE_SHARE OR ZVP_EFF_FEAT_LIVE_PHOTO OR ZVP_EFF_FEAT_RACK_FOCUS)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_sound.c)
    endif()
    if(ZVP_EFF_FEAT_ASPECT)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_aspect.c)
    endif()
    if(ZVP_EFF_FEAT_PALETTE)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/overlay_palette.c)
    endif()
    if(ZVP_EFF_FEAT_SOUND)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/overlay_mini_shutter.c)
    endif()
    if(ZVP_EFF_FEAT_PB_FOCUS)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/overlay_pb_focus.c)
    endif()
    if(ZVP_EFF_FEAT_ZOOM_LEVER)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/overlay_rack_focus.c)
    endif()
    if(ZVP_EFF_FEAT_SAFETY_SHUTTER)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_safety.c)
    endif()
    if(ZVP_EFF_FEAT_FOCUS_BRACKET)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_focus_bracket.c)
    endif()
    if(ZVP_EFF_FEAT_FILM_BRACKET)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_film_bracket.c)
    endif()
    if(ZVP_EFF_FEAT_DOUBLE_EXP)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_double_exp.c)
    endif()
    if(ZVP_EFF_FEAT_POSE_GUIDE)
        list(APPEND ZVP_UI_FEATURE_SOURCES src/ui/page_pose.c)
    endif()
    if(ZVP_EFF_FEAT_FILE_SHARE)
        list(APPEND ZVP_UI_FEATURE_SOURCES
            src/zvp_share_http.c
            src/zvp_share_tls.c
            src/zvp_share_ftp.c
            src/zvp_share_plat.c
            src/ui/page_share.c
        )
    endif()

    set(ZVP_OPTIONAL_CORE_SOURCES "")
    if(ZVP_EFF_FEAT_VIDEO_META)
        list(APPEND ZVP_OPTIONAL_CORE_SOURCES src/zvp_video_meta.c)
    endif()
    if(ZVP_EFF_FEAT_LIVE_PHOTO)
        list(APPEND ZVP_OPTIONAL_CORE_SOURCES src/zvp_live_photo.c)
    endif()

    add_library(zve10plugin SHARED
        ${ZVP_LOGIC_SOURCES}
        ${ZVP_DIAL_FEATURE_SOURCES}
        ${ZVP_ASM_FEATURE_SOURCES}
        ${ZVP_FONT_SOURCES}
        src/hal/hal_log.c
        src/hal/hal_phys.c
        src/hal/hal_fsys.c
        src/hal/hal_sony_model.c
        src/hal/hal_canvas.c
        src/zvp_native_bridge.c
        src/zvp_lvgl_port.c
        src/ui/zvp_ui_widgets.c
        src/ui/zvp_ui_shell.c
        src/ui/page_zoom_lever.c
        src/ui/page_keymap.c
        src/ui/overlay_status.c
        ${ZVP_UI_FEATURE_SOURCES}
        src/ui/page_settings.c
        src/zvp_fopen_hook.c
        src/zvp_capture_probe.c
        ${ZVP_RAW14_PATCH_SOURCES}
        ${ZVP_AWB_PATCH_SOURCES}
        src/zvp_modules.c
        ${ZVP_OPTIONAL_CORE_SOURCES}
        src/zvp_temp.c
        src/zvp_entry.c
    )

    target_compile_definitions(zve10plugin PRIVATE ${ZVP_FEAT_DEFS})

    if(ZVP_LANG_VI)
        target_compile_definitions(zve10plugin PRIVATE ZVP_LANG_VI=1)
    elseif(ZVP_LANG_JA)
        target_compile_definitions(zve10plugin PRIVATE ZVP_LANG_JA=1)
    elseif(ZVP_LANG_TH)
        target_compile_definitions(zve10plugin PRIVATE ZVP_LANG_TH=1)
    elseif(ZVP_LANG_ID)
        target_compile_definitions(zve10plugin PRIVATE ZVP_LANG_ID=1)
    elseif(ZVP_LANG_TW)
        target_compile_definitions(zve10plugin PRIVATE ZVP_LANG_TW=1)
    elseif(ZVP_LANG_EN)
        target_compile_definitions(zve10plugin PRIVATE ZVP_LANG_EN=1)
    endif()
    if(ZVP_ENABLE_CAPTURE_PROBE)
        target_compile_definitions(zve10plugin PRIVATE ZVP_ENABLE_CAPTURE_PROBE=1)
    endif()
    if(ZVP_EFF_RAW14_PATCH)
        target_compile_definitions(zve10plugin PRIVATE ZVP_ENABLE_RAW14_PATCH=1)
    else()
        target_compile_definitions(zve10plugin PRIVATE ZVP_ENABLE_RAW14_PATCH=0)
    endif()
    if(ZVP_EFF_AWB_PATCH)
        target_compile_definitions(zve10plugin PRIVATE ZVP_ENABLE_AWB_PATCH=1)
    else()
        target_compile_definitions(zve10plugin PRIVATE ZVP_ENABLE_AWB_PATCH=0)
    endif()

    target_include_directories(zve10plugin PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${ZVP_TJPGD_GEN_DIR}
        ${ZVP_LODEPNG_GEN_DIR}
    )

    # libm: tiny_ttf reads the camera's own icon font (floor/ceil/sqrt, GLIBC_2.4).
    target_link_libraries(zve10plugin PRIVATE
        lvgl
        zvp_dl_stub
        zvp_m_stub
        pthread
    )

    target_compile_options(zve10plugin PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
        -fPIC
        -Os
        -fno-stack-protector
        -U_FORTIFY_SOURCE
        -D_FORTIFY_SOURCE=0
        -ffunction-sections
        -fdata-sections
    )
    # 图像编解码与人像美颜热路径单独使用 -O3（显著提速软解/磨皮/软编，不改变画质）
    if(ZVP_EFF_FEAT_BEAUTY_PROBE)
        set_source_files_properties(src/zvp_portrait_beauty.c PROPERTIES COMPILE_OPTIONS "-O3")
    endif()
    if(ZVP_NEED_IMG_CODEC)
        set_source_files_properties(src/zvp_double_exp.c PROPERTIES COMPILE_OPTIONS "-O3")
    endif()
    if(ZVP_TJPGD_SOURCES)
        set_source_files_properties(${ZVP_TJPGD_SOURCES} PROPERTIES COMPILE_OPTIONS "-O3")
    endif()

    target_link_options(zve10plugin PRIVATE
        -Wl,--no-as-needed
        -Wl,--gc-sections
        -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/zve10plugin.ver
    )

    set_target_properties(zve10plugin PROPERTIES
        OUTPUT_NAME "zve10plugin"
        PREFIX "lib"
        SUFFIX ".so"
        SKIP_BUILD_RPATH TRUE
    )
endif()

# 主机端逻辑单元测试可执行文件
if(ZVP_BUILD_HOST_TESTS)
    enable_testing()

    add_executable(test_zvp_key_remap
        tests/test_zvp_key_remap.c
        src/zvp_key_remap.c
    )
    target_include_directories(test_zvp_key_remap PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_definitions(test_zvp_key_remap PRIVATE ZVP_HOST_TEST=1 ${ZVP_FEAT_DEFS})
    target_compile_options(test_zvp_key_remap PRIVATE -Wall -Wextra -Werror)
    add_test(NAME zvp_key_remap_tests COMMAND test_zvp_key_remap)

    if(ZVP_EFF_FEAT_ZOOM_LEVER)
        add_executable(test_zvp_mode_dial_driver
            tests/test_zvp_mode_dial_driver.c
            ${ZVP_MODE_DIAL_SOURCES}
            src/zvp_input_hook.c
            src/zvp_key_remap.c
        )
        target_include_directories(test_zvp_mode_dial_driver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_compile_definitions(test_zvp_mode_dial_driver PRIVATE ZVP_HOST_TEST=1 ${ZVP_FEAT_DEFS})
        target_compile_options(test_zvp_mode_dial_driver PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(test_zvp_mode_dial_driver PRIVATE m)
        add_test(NAME zvp_mode_dial_driver_tests COMMAND test_zvp_mode_dial_driver)

        add_executable(test_zvp_mode_dial
            tests/test_zvp_mode_dial.c
            ${ZVP_MODE_DIAL_SOURCES}
            src/zvp_input_hook.c
            src/zvp_key_remap.c
        )
        target_include_directories(test_zvp_mode_dial PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_compile_definitions(test_zvp_mode_dial PRIVATE ZVP_HOST_TEST=1 ${ZVP_FEAT_DEFS})
        target_compile_options(test_zvp_mode_dial PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(test_zvp_mode_dial PRIVATE m)
        add_test(NAME zvp_mode_dial_tests COMMAND test_zvp_mode_dial)
    endif()

    if(ZVP_BUILD_MODE_DIAL_DEMO)
        add_executable(zvp_mode_dial_demo
            tools/zvp_mode_dial_demo.c
            ${ZVP_MODE_DIAL_SOURCES}
            ${ZVP_MODE_DIAL_VIEW_SOURCES}
            src/zvp_input_hook.c
            src/zvp_key_remap.c
        )
        target_include_directories(zvp_mode_dial_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_compile_definitions(zvp_mode_dial_demo PRIVATE ZVP_HOST_TEST=1)
        target_compile_options(zvp_mode_dial_demo PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(zvp_mode_dial_demo PRIVATE lvgl m)
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ctest-dial-frames")
        add_test(NAME zvp_mode_dial_demo_smoke
            COMMAND zvp_mode_dial_demo "${CMAKE_CURRENT_BINARY_DIR}/ctest-dial-frames")
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME zvp_mode_dial_http_smoke
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_zvp_mode_dial_http.py"
                        "$<TARGET_FILE:zvp_mode_dial_demo>")
            set_tests_properties(zvp_mode_dial_http_smoke PROPERTIES TIMEOUT 20)
        endif()
    endif()

    add_executable(test_zvp_logic
        tests/test_zvp_logic.c
        ${ZVP_LOGIC_SOURCES}
        ${ZVP_RAW14_PATCH_SOURCES}
        ${ZVP_AWB_PATCH_SOURCES}
    )
    target_include_directories(test_zvp_logic PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${ZVP_TJPGD_GEN_DIR}
        ${ZVP_LODEPNG_GEN_DIR}
    )
    if(ZVP_EFF_RAW14_PATCH)
        set(ZVP_HOST_RAW14_DEF "ZVP_ENABLE_RAW14_PATCH=1")
    else()
        set(ZVP_HOST_RAW14_DEF "ZVP_ENABLE_RAW14_PATCH=0")
    endif()
    if(ZVP_EFF_AWB_PATCH)
        set(ZVP_HOST_AWB_DEF "ZVP_ENABLE_AWB_PATCH=1")
    else()
        set(ZVP_HOST_AWB_DEF "ZVP_ENABLE_AWB_PATCH=0")
    endif()
    target_compile_definitions(test_zvp_logic PRIVATE ZVP_HOST_TEST=1 ${ZVP_FEAT_DEFS} ${ZVP_HOST_RAW14_DEF} ${ZVP_HOST_AWB_DEF})
    target_compile_options(test_zvp_logic PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(test_zvp_logic PRIVATE m pthread)
    add_test(NAME zvp_logic_tests COMMAND test_zvp_logic)

    if(ZVP_EFF_FEAT_LIVE_PHOTO)
        add_executable(test_zvp_live_photo
            tests/test_zvp_live_photo.c
            src/zvp_live_photo.c
        )
        target_include_directories(test_zvp_live_photo PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
        target_compile_definitions(test_zvp_live_photo PRIVATE
            ZVP_HOST_TEST=1 ZVP_FEAT_LIVE_PHOTO=1
        )
        target_compile_options(test_zvp_live_photo PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(test_zvp_live_photo PRIVATE pthread)
        add_test(NAME zvp_live_photo_tests COMMAND test_zvp_live_photo)
    endif()

    if(ZVP_EFF_FEAT_BEAUTY_PROBE)
        add_executable(test_zvp_beauty_probe
            tests/test_zvp_beauty_probe.c
            src/zvp_beauty_probe.c
        )
        target_include_directories(test_zvp_beauty_probe PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
        )
        target_compile_definitions(test_zvp_beauty_probe PRIVATE ZVP_HOST_TEST=1)
        target_compile_options(test_zvp_beauty_probe PRIVATE -Wall -Wextra -Werror)
        add_test(NAME zvp_beauty_probe_tests COMMAND test_zvp_beauty_probe)
        add_executable(test_zvp_portrait_beauty
            tests/test_zvp_portrait_beauty.c
            src/zvp_portrait_beauty.c
            src/zvp_double_exp.c
            ${ZVP_TJPGD_SOURCES}
        )
        target_include_directories(test_zvp_portrait_beauty PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${ZVP_TJPGD_GEN_DIR}
        )
        target_compile_definitions(test_zvp_portrait_beauty PRIVATE
            ZVP_HOST_TEST=1 ZVP_NEED_IMG_CODEC=1
        )
        target_compile_options(test_zvp_portrait_beauty PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(test_zvp_portrait_beauty PRIVATE m pthread)
        add_test(NAME zvp_portrait_beauty_tests COMMAND test_zvp_portrait_beauty)
    endif()
    # The WAV round-trip part of this test opens assets/sounds relative to the cwd.
    set_tests_properties(zvp_logic_tests PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    # --- wireless-share web page (web/ -> include/zvp_share_web.h) ---------------
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME zvp_share_web_header
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_share_web_header.py")
        set_tests_properties(zvp_share_web_header PROPERTIES
            TIMEOUT 300 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    find_program(ZVP_NODE NAMES node nodejs)
    set(ZVP_WEB_UI_TEST_READY OFF)
    if(ZVP_NODE AND Python3_Interpreter_FOUND)
        # Only register it where Playwright *and* its browser are already installed:
        # a bare CI runner has node but no browser, and a missing one must not fail ctest.
        execute_process(
            COMMAND "${ZVP_NODE}" -e
                "const{chromium}=require('playwright');if(!require('fs').existsSync(chromium.executablePath()))process.exit(1)"
            RESULT_VARIABLE ZVP_PW_RC OUTPUT_QUIET ERROR_QUIET)
        if(ZVP_PW_RC EQUAL 0)
            set(ZVP_WEB_UI_TEST_READY ON)
        else()
            message(STATUS "[ZVP] skipping zvp_share_web_ui: Playwright/Chromium not available")
        endif()
    endif()
    if(ZVP_WEB_UI_TEST_READY)
        # Drives the generated page in headless Chromium.
        add_test(NAME zvp_share_web_ui
            COMMAND "${ZVP_NODE}" --test --test-concurrency=1
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/web/ui.test.mjs")
        set_tests_properties(zvp_share_web_ui PROPERTIES
            TIMEOUT 1200 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()

    foreach(lang IN ITEMS en vi ja th id tw)
        string(TOUPPER "${lang}" lang_upper)
        add_executable(test_zvp_${lang}_smoke
            tests/test_zvp_locale_smoke.c
            ${ZVP_LOGIC_SOURCES}
        )
        target_include_directories(test_zvp_${lang}_smoke PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${ZVP_TJPGD_GEN_DIR}
            ${ZVP_LODEPNG_GEN_DIR}
        )
        target_compile_definitions(test_zvp_${lang}_smoke PRIVATE ZVP_HOST_TEST=1 ZVP_LANG_${lang_upper}=1 ${ZVP_FEAT_DEFS})
        target_compile_options(test_zvp_${lang}_smoke PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(test_zvp_${lang}_smoke PRIVATE m pthread)
        add_test(NAME zvp_${lang}_smoke_tests COMMAND test_zvp_${lang}_smoke)
    endforeach()
endif()
