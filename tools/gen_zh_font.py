#!/usr/bin/env python3
"""
从 Windows 系统字体自动生成 ZV-E10 UI 专用精简 LVGL v9.2 4bpp 多语言字体 C 文件。
支持：
  - 简体中文 (zh): msyhbd.ttc / msyh.ttc -> src/zvp_font_zh{18,20,24}.c
  - 英文轻量 (en): ASCII + 符号 -> src/zvp_font_en{18,20,24}.c
  - 越南语   (vi): --vi-font BarlowSemiCondensed-Regular.ttf -> src/zvp_font_vi{18,20,24}.c
  - 日语     (ja): YuGothB.ttc / meiryob.ttc -> src/zvp_font_ja{18,20,24}.c
  - 泰语     (th): LeelaUIb.ttf / LeelawUI.ttf -> src/zvp_font_th{18,20,24}.c (含零宽组合音标排版回调)
"""
from __future__ import annotations

import argparse
import glob
import math
import os
import unicodedata
from PIL import Image, ImageChops, ImageDraw, ImageFont

FONT_CANDIDATES_ZH = [
    r"C:\Windows\Fonts\msyhbd.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\msyh.ttf",
    r"C:\Windows\Fonts\simhei.ttf",
    r"C:\Windows\Fonts\simsun.ttc",
]

FONT_CANDIDATES_TW = [
    r"C:\Windows\Fonts\msjhbd.ttc",
    r"C:\Windows\Fonts\msjh.ttc",
    r"C:\Windows\Fonts\mingliub.ttc",
]

FONT_CANDIDATES_JA = [
    r"C:\Windows\Fonts\YuGothB.ttc",
    r"C:\Windows\Fonts\meiryob.ttc",
    r"C:\Windows\Fonts\YuGothM.ttc",
    r"C:\Windows\Fonts\msgothic.ttc",
    r"C:\Windows\Fonts\YuGothR.ttc",
]

FONT_CANDIDATES_TH = [
    r"C:\Windows\Fonts\LeelaUIb.ttf",
    r"C:\Windows\Fonts\LeelawUI.ttf",
    r"C:\Windows\Fonts\tahomabd.ttf",
    r"C:\Windows\Fonts\tahoma.ttf",
]

COMMON_EXTRA_SYMBOLS = (0x00B0, 0x00B7, 0x00D7, 0x2014, 0x2192, 0x2194, 0x2265, 0x25BC)

THAI_COMBINING_MARKS = (
    {0x0E31}
    | set(range(0x0E34, 0x0E3B))
    | set(range(0x0E47, 0x0E4F))
)

EXTRA_FALLBACK_TEXT = (
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
    "°·—（）【】：，。！？/+-_% "
    "待机原厂已开启关闭解锁中等待网络服务加载自动信道频段设置与安全"
    "按键唤醒长按短按独占推荐屏幕翻转跟随保持正向菜单就绪确认复位"
    "再次点击恢复默认未检测到扩展状态运行模式仅保留屏蔽卡禁用文件提示"
    "请重启或验证版本错误成功失败卡控熔断激活插卡退出方向触控"
    "自定义快门音拍摄界面小悬浮窗音频选择立即试听播放内置苏哈传奇连拍王"
    "播转换检查目录按下自动启用未发现阿莱哈苏"
)


def pick_font_path(candidates: list[str], label: str) -> str:
    for p in candidates:
        if os.path.exists(p):
            return p
    raise FileNotFoundError(f"未找到 Windows {label} 字体文件: {candidates}")


def extract_zvp_tr_args(text: str) -> list[list[str]]:
    """解析源码中所有 ZVP_TR(...) 调用的参数片段列表（跳过注释与字符串内部）。"""
    res: list[list[str]] = []
    n = len(text)
    i = 0
    while i < n:
        if text[i:i + 2] == "//":
            nl = text.find("\n", i)
            i = n if nl == -1 else nl + 1
            continue
        if text[i:i + 2] == "/*":
            end = text.find("*/", i + 2)
            i = n if end == -1 else end + 2
            continue
        if text[i] == '"':
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                elif text[i] == '"':
                    i += 1
                    break
                else:
                    i += 1
            continue
        if text[i:i + 6] == "ZVP_TR" and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            j = i + 6
            while j < n and text[j] in " \t\r\n":
                j += 1
            if j < n and text[j] == "(":
                k = j + 1
                depth = 1
                args: list[str] = []
                arg_start = k
                while k < n and depth > 0:
                    c = text[k]
                    if text[k:k + 2] == "//":
                        nl = text.find("\n", k)
                        k = n if nl == -1 else nl + 1
                        continue
                    if text[k:k + 2] == "/*":
                        end = text.find("*/", k + 2)
                        k = n if end == -1 else end + 2
                        continue
                    if c == '"':
                        k += 1
                        while k < n:
                            if text[k] == "\\":
                                k += 2
                            elif text[k] == '"':
                                k += 1
                                break
                            else:
                                k += 1
                        continue
                    if c == "(":
                        depth += 1
                    elif c == ")":
                        depth -= 1
                        if depth == 0:
                            args.append(text[arg_start:k].strip())
                            break
                    elif c == "," and depth == 1:
                        args.append(text[arg_start:k].strip())
                        arg_start = k + 1
                    k += 1
                res.append(args)
                i = k + 1
                continue
        i += 1
    return res


def _iter_source_files(root: str) -> list[str]:
    paths: list[str] = []
    for pat in (
        os.path.join(root, "src", "**", "*.c"),
        os.path.join(root, "src", "**", "*.h"),
        os.path.join(root, "include", "**", "*.h"),
    ):
        for p in glob.glob(pat, recursive=True):
            base = os.path.basename(p)
            # zvp_share_web.h holds the browser-rendered share page: its strings are
            # drawn by the phone, never by LVGL, so they must not pull extra glyphs
            # (Thai, kana, CJK of other locales) into the on-camera font subsets.
            if base.startswith("zvp_font_") or base in ("zvp_i18n.h", "zvp_share_web.h"):
                continue
            paths.append(p)
    return sorted(set(paths))


def _is_thai(cp: int) -> bool:
    return 0x0E00 <= cp <= 0x0E7F


def _is_kana(cp: int) -> bool:
    return (0x3040 <= cp <= 0x309F) or (0x30A0 <= cp <= 0x30FF) or (0xFF65 <= cp <= 0xFF9F)


def collect_codepoints(root: str, lang: str = "zh") -> list[int]:
    cps = set(range(0x20, 0x7F))
    for cp in COMMON_EXTRA_SYMBOLS:
        cps.add(cp)

    if lang == "en":
        return sorted(cps)

    if lang == "th":
        # 完整收录泰语 Unicode 基本块（U+0E01..U+0E3A, U+0E3F..U+0E5B），仅 87 字形，确保 UI 与 SD 文件名零缺字
        for cp in range(0x0E01, 0x0E3B):
            cps.add(cp)
        for cp in range(0x0E3F, 0x0E5C):
            cps.add(cp)
        return sorted(cps)

    if lang == "ja":
        # 收录常用全角标点、全部平假名与片假名，再加上源码中实际使用的全部日语汉字与符号
        for cp in (0x3001, 0x3002, 0x300C, 0x300D, 0x30FB, 0x30FC, 0xFF01, 0xFF1A):
            cps.add(cp)
        for cp in range(0x3041, 0x3097):
            cps.add(cp)
        for cp in range(0x30A1, 0x30FD):
            cps.add(cp)
        for path in _iter_source_files(root):
            with open(path, "r", encoding="utf-8", errors="ignore") as f:
                text = f.read()
            for args in extract_zvp_tr_args(text):
                if len(args) >= 4:
                    for ch in args[3]:
                        cp = ord(ch)
                        if cp > 0x7E and not (0xE000 <= cp <= 0xF8FF) and not _is_thai(cp) and ch not in ("\r", "\n", "\t"):
                            cps.add(cp)
            base = os.path.basename(path)
            if base in ("zvp_input_hook.c", "zvp_safety_shutter.c"):
                for ch in text:
                    cp = ord(ch)
                    if (0x4E00 <= cp <= 0x9FFF) or _is_kana(cp):
                        cps.add(cp)
        return sorted(cps)

    if lang == "tw":
        # 繁体中文：收录通用符号、常用繁中回退字符、ZVP_TR 第 7 参数以及键位/安全快门表
        for ch in EXTRA_FALLBACK_TEXT:
            if ord(ch) >= 0x20:
                cps.add(ord(ch))
        for ch in (
            "原廠預設變焦對鎖切換峰紋馬曝光虛擬移除停用撥桿安全快門濾鏡抽屜"
            "補償測驅動創意風格相片設定檔區域人臉偵測笑柔和構圖物件追蹤轉盤"
            "引導錄製影片解析度記憶體檔案儲存支援網路硬體軟體重新整理音訊螢幕"
            "觸控資訊預覽參數自訂除錯開啟關閉待機警告錯誤成功失敗請確認返回"
            "穩拍防震抓拍"
        ):
            if ord(ch) >= 0x20:
                cps.add(ord(ch))
        for path in _iter_source_files(root):
            with open(path, "r", encoding="utf-8", errors="ignore") as f:
                text = f.read()
            for args in extract_zvp_tr_args(text):
                if len(args) >= 7:
                    for ch in args[6]:
                        cp = ord(ch)
                        if cp > 0x7E and not (0xE000 <= cp <= 0xF8FF) and not _is_thai(cp) and not _is_kana(cp) and ch not in ("\r", "\n", "\t"):
                            cps.add(cp)
            base = os.path.basename(path)
            if base in ("zvp_input_hook.c", "zvp_safety_shutter.c"):
                for ch in text:
                    cp = ord(ch)
                    if 0x4E00 <= cp <= 0x9FFF:
                        cps.add(cp)
        return sorted(cps)

    # 默认 zh：仅收录中文字符与常规符号，剔除泰语/假名/越语专用拉丁变音符防止字库膨胀
    for ch in EXTRA_FALLBACK_TEXT:
        if ord(ch) >= 0x20:
            cps.add(ord(ch))

    for path in _iter_source_files(root):
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            text = f.read()
        for args in extract_zvp_tr_args(text):
            if len(args) >= 1:
                for ch in args[0]:
                    cp = ord(ch)
                    if cp > 0x7E and not (0xE000 <= cp <= 0xF8FF) and not _is_thai(cp) and not _is_kana(cp) and ch not in ("\r", "\n", "\t"):
                        cps.add(cp)
        base = os.path.basename(path)
        if base in ("zvp_input_hook.c", "zvp_safety_shutter.c"):
            for ch in text:
                cp = ord(ch)
                if 0x4E00 <= cp <= 0x9FFF:
                    cps.add(cp)
        elif base in ("page_beauty.c", "page_sound.c", "zvp_portrait_beauty.c", "zvp_live_photo.c"):
            # 扫描非注释字符串字面量里的简体中文（排除 ZVP_TR 第 2..7 语种参数：先剔除 ZVP_TR 调用内繁/日/泰文本，只保留裸中文）
            n_t = len(text)
            idx = 0
            while idx < n_t:
                if text[idx:idx + 2] == "//":
                    nl = text.find("\n", idx)
                    idx = n_t if nl == -1 else nl + 1
                    continue
                if text[idx:idx + 2] == "/*":
                    end = text.find("*/", idx + 2)
                    idx = n_t if end == -1 else end + 2
                    continue
                if text[idx:idx + 6] == "ZVP_TR" and (idx == 0 or not (text[idx - 1].isalnum() or text[idx - 1] == "_")):
                    # 跳过整个 ZVP_TR(...)，其第 1 参数已在上面收录
                    j = idx + 6
                    while j < n_t and text[j] in " \t\r\n":
                        j += 1
                    if j < n_t and text[j] == "(":
                        k = j + 1
                        depth = 1
                        while k < n_t and depth > 0:
                            if text[k] == '"':
                                k += 1
                                while k < n_t:
                                    if text[k] == "\\":
                                        k += 2
                                    elif text[k] == '"':
                                        k += 1
                                        break
                                    else:
                                        k += 1
                                continue
                            if text[k] == "(":
                                depth += 1
                            elif text[k] == ")":
                                depth -= 1
                            k += 1
                        idx = k
                        continue
                if text[idx] == '"':
                    idx += 1
                    while idx < n_t:
                        if text[idx] == "\\":
                            idx += 2
                            continue
                        if text[idx] == '"':
                            idx += 1
                            break
                        ch = text[idx]
                        cp = ord(ch)
                        if (0x4E00 <= cp <= 0x9FFF) or cp in (0x300C, 0x300D, 0xFF08, 0xFF09, 0x00B7, 0x2014):
                            cps.add(cp)
                        idx += 1
                    continue
                idx += 1

    return sorted(cps)


def _thai_shaping_helper_c(px_size: int) -> str:
    tone_lift = 4 if px_size <= 18 else (5 if px_size <= 20 else 6)
    tall_shift = 2 if px_size <= 20 else 3
    return f"""
/* 泰语零宽组合音标轻量级排版回调（零堆分配）：
 *  - 紧跟上元音 (ั ิ ี ึ ื ็) 或位于 ำ (U+0E33) 前的声调符自动上移 +{tone_lift}px，避免双层重叠；
 *  - 紧跟高竖笔辅音 (ป ฝ ฟ ฬ) 的上标符号自动左移 -{tall_shift}px，避让右侧长竖笔。 */
static bool zvp_thai_get_glyph_dsc_{px_size}(const lv_font_t *font,
                                             lv_font_glyph_dsc_t *dsc_out,
                                             uint32_t unicode_letter,
                                             uint32_t unicode_letter_next)
{{
    static bool s_tall_base = false;
    static bool s_has_upper = false;
    static bool s_next_is_am = false;

    if (!lv_font_get_glyph_dsc_fmt_txt(font, dsc_out, unicode_letter, unicode_letter_next)) {{
        return false;
    }}

    const bool is_upper_vowel =
        (unicode_letter == 0x0E31u) ||
        (unicode_letter >= 0x0E34u && unicode_letter <= 0x0E37u) ||
        (unicode_letter == 0x0E47u);
    const bool is_lower_vowel =
        (unicode_letter >= 0x0E38u && unicode_letter <= 0x0E3Au);
    const bool is_tone_mark =
        (unicode_letter >= 0x0E48u && unicode_letter <= 0x0E4Du);

    if (is_upper_vowel) {{
        s_has_upper = true;
        s_next_is_am = false;
        if (s_tall_base) {{
            dsc_out->ofs_x = (int8_t)(dsc_out->ofs_x - {tall_shift});
        }}
    }} else if (is_tone_mark) {{
        if (unicode_letter_next == 0x0E33u) {{
            s_next_is_am = true;
        }}
        if (s_has_upper || s_next_is_am) {{
            dsc_out->ofs_y = (int8_t)(dsc_out->ofs_y + {tone_lift});
        }}
        if (s_tall_base) {{
            dsc_out->ofs_x = (int8_t)(dsc_out->ofs_x - {tall_shift});
        }}
        if (unicode_letter_next == 0u) {{
            s_next_is_am = false;
        }}
    }} else if (!is_lower_vowel) {{
        s_tall_base = (unicode_letter == 0x0E1Bu || unicode_letter == 0x0E1Du ||
                       unicode_letter == 0x0E1Fu || unicode_letter == 0x0E2Cu);
        s_has_upper = false;
        s_next_is_am = false;
    }}
    return true;
}}
"""


def render_font_c(
    font_path: str,
    px_size: int,
    sym_name: str,
    out_path: str,
    cps: list[int],
    notice: str | None = None,
    thai_shaping: bool = False,
) -> None:
    font = ImageFont.truetype(font_path, px_size)
    ascent, descent = font.getmetrics()
    line_height = ascent + descent
    base_line = descent

    ascii_cps = [cp for cp in cps if 0x20 <= cp <= 0x7E]
    extra_cps = [cp for cp in cps if cp > 0x7E]
    ordered_cps = ascii_cps + extra_cps

    bitmap_bytes: list[int] = []
    glyph_entries: list[tuple[int, int, int, int, int, int, int]] = []

    for cp in ordered_cps:
        ch = chr(cp)
        adv = font.getlength(ch)
        is_zero_adv = thai_shaping and (cp in THAI_COMBINING_MARKS)
        adv_w = 0 if is_zero_adv else max(1, int(round(adv * 16)))

        if cp == 0x20:
            glyph_entries.append((cp, len(bitmap_bytes), adv_w, 0, 0, 0, 0))
            continue

        bbox = font.getbbox(ch, anchor="ls")
        if not bbox:
            glyph_entries.append((cp, len(bitmap_bytes), adv_w, 0, 0, 0, 0))
            continue

        x0, y0, x1, y1 = bbox
        w = max(0, x1 - x0)
        h = max(0, y1 - y0)
        if w == 0 or h == 0:
            glyph_entries.append((cp, len(bitmap_bytes), adv_w, 0, 0, 0, 0))
            continue

        img = Image.new("L", (w, h), 0)
        draw = ImageDraw.Draw(img)
        draw.text((-x0, -y0), ch, fill=255, font=font, anchor="ls")

        # 泰语组合音标紧致裁剪空白行/列，确保 ofs_y 与 box_h 精确反映墨迹位置
        if is_zero_adv:
            nz = img.getbbox()
            if not nz:
                glyph_entries.append((cp, len(bitmap_bytes), 0, 0, 0, 0, 0))
                continue
            cx0, cy0, cx1, cy1 = nz
            img = img.crop(nz)
            x0 += cx0
            y1 = y0 + cy1
            y0 += cy0
            w = cx1 - cx0
            h = cy1 - cy0

        px = img.tobytes()

        nibbles = [min(15, (b + 8) // 17) for b in px]
        if len(nibbles) & 1:
            nibbles.append(0)
        packed = [(nibbles[i] << 4) | nibbles[i + 1] for i in range(0, len(nibbles), 2)]

        ofs_x = x0
        ofs_y = -y1
        b_idx = len(bitmap_bytes)
        bitmap_bytes.extend(packed)
        glyph_entries.append((cp, b_idx, adv_w, w, h, ofs_x, ofs_y))

    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        if notice:
            f.write(notice + "\n")
        else:
            f.write("/* 自动生成的 ZV-E10 UI 精简 4bpp 字体 (由 tools/gen_zh_font.py 生成) */\n")
        f.write('#include "lvgl.h"\n\n')

        f.write("static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {\n")
        for i in range(0, len(bitmap_bytes), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in bitmap_bytes[i:i + 16])
            f.write(f"    {chunk},\n")
        f.write("};\n\n")

        f.write("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {\n")
        f.write("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},\n")
        for cp, b_idx, adv_w, w, h, ox, oy in glyph_entries:
            f.write(
                f"    {{.bitmap_index = {b_idx}, .adv_w = {adv_w}, .box_w = {w}, .box_h = {h}, .ofs_x = {ox}, .ofs_y = {oy}}}, /* U+{cp:04X} */\n"
            )
        f.write("};\n\n")

        ascii_start = ascii_cps[0]
        ascii_span = ascii_cps[-1] - ascii_start + 1
        sparse_ascii = ascii_span != len(ascii_cps)
        if sparse_ascii:
            ascii_offsets = ", ".join(f"0x{cp - ascii_start:04x}" for cp in ascii_cps)
            f.write(f"static const uint16_t unicode_list_ascii[] = {{{ascii_offsets}}};\n\n")

        base_extra = extra_cps[0] if extra_cps else 0x80
        if extra_cps:
            f.write("static const uint16_t unicode_list_extra[] = {\n")
            for i in range(0, len(extra_cps), 12):
                chunk = ", ".join(f"0x{cp - base_extra:04x}" for cp in extra_cps[i:i + 12])
                f.write(f"    {chunk},\n")
            f.write("};\n\n")

        range_len_extra = (extra_cps[-1] - base_extra + 1) if extra_cps else 1
        glyph_id_extra_start = 1 + len(ascii_cps)

        f.write("static const lv_font_fmt_txt_cmap_t cmaps[] = {\n")
        f.write("    {\n")
        f.write(f"        .range_start = {ascii_start}, .range_length = {ascii_span}, .glyph_id_start = 1,\n")
        if sparse_ascii:
            f.write("        .unicode_list = unicode_list_ascii, .glyph_id_ofs_list = NULL,\n")
            f.write(f"        .list_length = {len(ascii_cps)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY\n")
        else:
            f.write("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,\n")
            f.write("        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n")
        f.write("    },\n")
        if extra_cps:
            f.write("    {\n")
            f.write(f"        .range_start = {base_extra}, .range_length = {range_len_extra}, .glyph_id_start = {glyph_id_extra_start},\n")
            f.write("        .unicode_list = unicode_list_extra, .glyph_id_ofs_list = NULL,\n")
            f.write(f"        .list_length = {len(extra_cps)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY\n")
            f.write("    },\n")
        f.write("};\n\n")

        f.write("static const lv_font_fmt_txt_dsc_t font_dsc = {\n")
        f.write("    .glyph_bitmap = glyph_bitmap,\n")
        f.write("    .glyph_dsc = glyph_dsc,\n")
        f.write("    .cmaps = cmaps,\n")
        f.write("    .kern_dsc = NULL,\n")
        f.write("    .kern_scale = 0,\n")
        f.write(f"    .cmap_num = {2 if extra_cps else 1},\n")
        f.write("    .bpp = 4,\n")
        f.write("    .kern_classes = 0,\n")
        f.write("    .bitmap_format = 0,\n")
        f.write("};\n\n")

        dsc_fn = f"zvp_thai_get_glyph_dsc_{px_size}" if thai_shaping else "lv_font_get_glyph_dsc_fmt_txt"
        if thai_shaping:
            f.write(_thai_shaping_helper_c(px_size) + "\n")

        f.write(f"const lv_font_t {sym_name} = {{\n")
        f.write(f"    .get_glyph_dsc = {dsc_fn},\n")
        f.write("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n")
        f.write(f"    .line_height = {line_height},\n")
        f.write(f"    .base_line = {base_line},\n")
        f.write("    .subpx = LV_FONT_SUBPX_NONE,\n")
        f.write("    .underline_position = -1,\n")
        f.write("    .underline_thickness = 1,\n")
        f.write("    .dsc = &font_dsc,\n")
        f.write("    .fallback = &lv_font_montserrat_14,\n")
        f.write("};\n")

    print(f"生成 {out_path}: {len(ordered_cps)} 字形 (含 {len(extra_cps)} 非ASCII), 位图 {len(bitmap_bytes)} 字节")


def _star_polygon(cx: float, cy: float, r_outer: float, r_inner: float) -> list[tuple[float, float]]:
    pts: list[tuple[float, float]] = []
    for k in range(10):
        ang = -math.pi / 2.0 + k * math.pi / 5.0
        r = r_outer if (k % 2 == 0) else r_inner
        pts.append((cx + r * math.cos(ang), cy + r * math.sin(ang)))
    return pts


def draw_lut_icon_20(idx: int) -> Image.Image:
    """绘制 20x20 4bpp 灰度语义摄影图标 (80x80 4x 超采样后 LANCZOS 下采样)."""
    img = Image.new("L", (80, 80), 0)
    d = ImageDraw.Draw(img)
    if idx == 0:
        layer_r = Image.new("L", (80, 80), 0)
        ImageDraw.Draw(layer_r).ellipse((30, 20, 70, 60), fill=136)
        layer_l = Image.new("L", (80, 80), 0)
        ImageDraw.Draw(layer_l).ellipse((10, 20, 50, 60), fill=255)
        img = ImageChops.lighter(layer_r, layer_l)
    elif idx == 1:
        d.pieslice((12, 12, 68, 68), start=90, end=270, fill=255)
        d.ellipse((12, 12, 68, 68), outline=255, width=6)
    elif idx == 2:
        d.ellipse((19, 24, 61, 66), outline=136, width=6)
        d.pieslice((19, 24, 61, 66), start=180, end=360, fill=255)
        d.line([(40, 7), (40, 16)], fill=255, width=6)
        d.line([(20, 14), (25, 21)], fill=187, width=5)
        d.line([(60, 14), (55, 21)], fill=187, width=5)
    elif idx == 3:
        d.ellipse((19, 16, 61, 58), outline=204, width=6)
        d.pieslice((19, 16, 61, 58), start=0, end=180, fill=119)
        d.arc((12, 16, 68, 68), start=15, end=165, fill=255, width=7)
    elif idx == 4:
        d.rectangle((12, 16, 27, 64), fill=255)
        d.rectangle((32, 16, 47, 64), fill=136)
        d.rectangle((52, 16, 67, 64), fill=68)
    elif idx == 5:
        d.polygon([(40, 10), (19, 41), (61, 41)], fill=255)
        d.ellipse((17, 27, 63, 73), fill=255)
        d.arc((24, 30, 48, 62), start=125, end=230, fill=0, width=6)
    elif idx == 6:
        d.polygon([(40, 12), (40, 66), (12, 66)], fill=255)
        d.line([(40, 12), (68, 66), (12, 66), (40, 12)], fill=255, width=6)
    elif idx == 7:
        d.arc((12, 12, 68, 68), start=210, end=135, fill=255, width=7)
        d.polygon([(9, 36), (15, 14), (33, 28)], fill=255)
    elif idx == 8:
        for cx, cy, r, val in (
            (21.0, 22.0, 8.0, 255),
            (54.0, 17.5, 5.0, 153),
            (41.0, 39.0, 9.5, 221),
            (64.0, 45.0, 6.2, 136),
            (19.0, 57.5, 5.5, 153),
            (45.0, 64.0, 7.5, 255),
        ):
            d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=val)
    elif idx == 9:
        l_outer = Image.new("L", (80, 80), 0)
        ImageDraw.Draw(l_outer).ellipse((9, 9, 71, 71), fill=51)
        l_mid = Image.new("L", (80, 80), 0)
        ImageDraw.Draw(l_mid).ellipse((18, 18, 62, 62), fill=102)
        l_core = Image.new("L", (80, 80), 0)
        ImageDraw.Draw(l_core).ellipse((28, 28, 52, 52), fill=255)
        img = ImageChops.lighter(l_outer, ImageChops.lighter(l_mid, l_core))
    elif idx == 10:
        d.polygon(_star_polygon(40.0, 42.0, 31.0, 13.0), fill=255)
    elif idx == 11:
        d.rounded_rectangle((30, 10, 50, 52), radius=10, outline=255, width=6)
        d.ellipse((22, 42, 58, 72), outline=255, width=6)
        d.ellipse((30, 50, 50, 65), fill=255)
        d.line([(40, 25), (40, 52)], fill=255, width=6)
        d.line([(55, 20), (67, 20)], fill=255, width=5)
        d.line([(55, 32), (65, 32)], fill=255, width=5)
    elif idx == 12:
        d.ellipse((15, 15, 65, 65), outline=255, width=6)
        d.line([(40, 10), (40, 70)], fill=255, width=5)
        d.line([(10, 40), (70, 40)], fill=255, width=5)
        d.ellipse((30, 30, 50, 50), fill=255)
    elif idx == 13:
        d.rounded_rectangle((12, 12, 68, 68), radius=7, outline=255, width=6)
        d.polygon([(15, 17), (15, 65), (63, 65)], fill=255)
    elif idx == 14:
        d.rounded_rectangle((12, 12, 68, 68), radius=7, outline=255, width=6)
        d.polygon([(17, 15), (65, 15), (65, 63)], fill=255)
    return img.resize((20, 20), Image.Resampling.LANCZOS)


def draw_lut_top_icon_20(idx: int) -> Image.Image:
    img = Image.new("L", (80, 80), 0)
    d = ImageDraw.Draw(img)
    if idx == 0:
        d.ellipse((12, 12, 68, 68), outline=255, width=8)
        d.line([(21, 59), (59, 21)], fill=255, width=8)
    elif idx == 1:
        d.line([(16, 10), (49, 10), (64, 25), (64, 70), (16, 70), (16, 10)],
               fill=255, width=7, joint="curve")
        for kx in (27, 36, 45):
            d.line([(kx, 17), (kx, 26)], fill=255, width=4)
        d.rectangle((36, 33, 44, 49), fill=255)
        d.polygon([(26, 46), (54, 46), (40, 62)], fill=255)
    elif idx == 2:
        d.polygon(_star_polygon(40.0, 42.0, 29.0, 12.2), fill=255)
    return img.resize((20, 20), Image.Resampling.LANCZOS)


def append_lut_icons_c(out_path: str) -> None:
    bitmap_bytes: list[int] = []
    glyph_entries: list[tuple[int, int]] = []
    for idx in range(15):
        img = draw_lut_icon_20(idx)
        px = img.tobytes()
        nibbles = [min(15, (b + 8) // 17) for b in px]
        if len(nibbles) & 1:
            nibbles.append(0)
        packed = [(nibbles[i] << 4) | nibbles[i + 1] for i in range(0, len(nibbles), 2)]
        glyph_entries.append((0xE000 + idx, len(bitmap_bytes)))
        bitmap_bytes.extend(packed)

    top_bitmap: list[int] = []
    top_entries: list[tuple[int, int]] = []
    for idx in range(3):
        img = draw_lut_top_icon_20(idx)
        px = img.tobytes()
        nibbles = [min(15, (b + 8) // 17) for b in px]
        if len(nibbles) & 1:
            nibbles.append(0)
        packed = [(nibbles[i] << 4) | nibbles[i + 1] for i in range(0, len(nibbles), 2)]
        top_entries.append((0xE008 + idx, len(top_bitmap)))
        top_bitmap.extend(packed)

    with open(out_path, "a", encoding="utf-8", newline="\n") as f:
        f.write("\n/* 内嵌 15 个 20x20 4bpp 灰度抗锯齿 LUT 摄影微调图标 (U+E000..U+E00E) */\n")
        f.write("static LV_ATTRIBUTE_LARGE_CONST const uint8_t lut_icon_bitmap[] = {\n")
        for i in range(0, len(bitmap_bytes), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in bitmap_bytes[i:i + 16])
            f.write(f"    {chunk},\n")
        f.write("};\n\n")
        f.write("static const lv_font_fmt_txt_glyph_dsc_t lut_icon_glyph_dsc[] = {\n")
        f.write("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},\n")
        for cp, b_idx in glyph_entries:
            f.write(
                f"    {{.bitmap_index = {b_idx}, .adv_w = 320, .box_w = 20, .box_h = 20, .ofs_x = 0, .ofs_y = 0}}, /* U+{cp:04X} */\n"
            )
        f.write("};\n\n")
        f.write("static const lv_font_fmt_txt_cmap_t lut_icon_cmaps[] = {\n")
        f.write("    {\n")
        f.write("        .range_start = 0xE000, .range_length = 15, .glyph_id_start = 1,\n")
        f.write("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,\n")
        f.write("        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n")
        f.write("    },\n")
        f.write("};\n\n")
        f.write("static const lv_font_fmt_txt_dsc_t lut_icon_font_dsc = {\n")
        f.write("    .glyph_bitmap = lut_icon_bitmap,\n")
        f.write("    .glyph_dsc = lut_icon_glyph_dsc,\n")
        f.write("    .cmaps = lut_icon_cmaps,\n")
        f.write("    .kern_dsc = NULL,\n")
        f.write("    .kern_scale = 0,\n")
        f.write("    .cmap_num = 1,\n")
        f.write("    .bpp = 4,\n")
        f.write("    .kern_classes = 0,\n")
        f.write("    .bitmap_format = 0,\n")
        f.write("};\n\n")
        f.write("const lv_font_t zvp_font_lut_icons = {\n")
        f.write("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n")
        f.write("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n")
        f.write("    .line_height = 20,\n")
        f.write("    .base_line = 0,\n")
        f.write("    .subpx = LV_FONT_SUBPX_NONE,\n")
        f.write("    .underline_position = -1,\n")
        f.write("    .underline_thickness = 1,\n")
        f.write("    .dsc = &lut_icon_font_dsc,\n")
        f.write("    .fallback = NULL,\n")
        f.write("};\n")

        f.write("\n/* 内嵌 3 个 20x20 4bpp 抗锯齿 LUT 顶栏图标 (U+E008=关闭, U+E009=SD卡导入, U+E00A=收藏夹) */\n")
        f.write("static LV_ATTRIBUTE_LARGE_CONST const uint8_t lut_top_icon_bitmap[] = {\n")
        for i in range(0, len(top_bitmap), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in top_bitmap[i:i + 16])
            f.write(f"    {chunk},\n")
        f.write("};\n\n")
        f.write("static const lv_font_fmt_txt_glyph_dsc_t lut_top_icon_glyph_dsc[] = {\n")
        f.write("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},\n")
        for cp, b_idx in top_entries:
            f.write(
                f"    {{.bitmap_index = {b_idx}, .adv_w = 320, .box_w = 20, .box_h = 20, .ofs_x = 0, .ofs_y = 0}}, /* U+{cp:04X} */\n"
            )
        f.write("};\n\n")
        f.write("static const lv_font_fmt_txt_cmap_t lut_top_icon_cmaps[] = {\n")
        f.write("    {\n")
        f.write("        .range_start = 0xE008, .range_length = 3, .glyph_id_start = 1,\n")
        f.write("        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,\n")
        f.write("        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n")
        f.write("    },\n")
        f.write("};\n\n")
        f.write("static const lv_font_fmt_txt_dsc_t lut_top_icon_font_dsc = {\n")
        f.write("    .glyph_bitmap = lut_top_icon_bitmap,\n")
        f.write("    .glyph_dsc = lut_top_icon_glyph_dsc,\n")
        f.write("    .cmaps = lut_top_icon_cmaps,\n")
        f.write("    .kern_dsc = NULL,\n")
        f.write("    .kern_scale = 0,\n")
        f.write("    .cmap_num = 1,\n")
        f.write("    .bpp = 4,\n")
        f.write("    .kern_classes = 0,\n")
        f.write("    .bitmap_format = 0,\n")
        f.write("};\n\n")
        f.write("const lv_font_t zvp_font_lut_top_icons = {\n")
        f.write("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n")
        f.write("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n")
        f.write("    .line_height = 20,\n")
        f.write("    .base_line = 0,\n")
        f.write("    .subpx = LV_FONT_SUBPX_NONE,\n")
        f.write("    .underline_position = -1,\n")
        f.write("    .underline_thickness = 1,\n")
        f.write("    .dsc = &lut_top_icon_font_dsc,\n")
        f.write("    .fallback = NULL,\n")
        f.write("};\n")


def generate_vietnamese(root: str, font_path: str) -> None:
    chars = set("đĐ°·×—→↔≥▼")
    for vowel in "aăâeêioôơuưyAĂÂEÊIOÔƠUƯY":
        for tone in ("", "\u0300", "\u0301", "\u0309", "\u0303", "\u0323"):
            chars.add(unicodedata.normalize("NFC", vowel + tone))
    cps = sorted(set(range(0x20, 0x7f)) | {ord(ch) for ch in chars})
    notice = ("/* Generated by tools/gen_zh_font.py from Barlow Semi Condensed.\n"
              " * Copyright 2017 The Barlow Project Authors.\n"
              " * SIL Open Font License 1.1: assets/fonts/BarlowSemiCondensed-OFL.txt */")
    for size in (18, 20, 24):
        path = os.path.join(root, "src", f"zvp_font_vi{size}.c")
        render_font_c(font_path, size, f"zvp_font_zh{size}", path, cps, notice)
        if size == 18:
            append_lut_icons_c(path)


def generate_japanese(root: str, font_path: str | None = None) -> None:
    fp = font_path or pick_font_path(FONT_CANDIDATES_JA, "日语 (YuGothic/Meiryo)")
    cps = collect_codepoints(root, lang="ja")
    notice = "/* 自动生成的 ZV-E10 UI 精简 4bpp 日语字体 (由 tools/gen_zh_font.py 生成) */"
    for size in (24, 20, 18):
        path = os.path.join(root, "src", f"zvp_font_ja{size}.c")
        render_font_c(fp, size, f"zvp_font_zh{size}", path, cps, notice)
        if size == 18:
            append_lut_icons_c(path)


def generate_thai(root: str, font_path: str | None = None) -> None:
    fp = font_path or pick_font_path(FONT_CANDIDATES_TH, "泰语 (Leelawadee UI/Tahoma)")
    cps = collect_codepoints(root, lang="th")
    notice = "/* 自动生成的 ZV-E10 UI 精简 4bpp 泰语字体，含组合音标排版回调 (由 tools/gen_zh_font.py 生成) */"
    for size in (24, 20, 18):
        path = os.path.join(root, "src", f"zvp_font_th{size}.c")
        render_font_c(fp, size, f"zvp_font_zh{size}", path, cps, notice, thai_shaping=True)
        if size == 18:
            append_lut_icons_c(path)


def generate_trad_chinese(root: str, font_path: str | None = None) -> None:
    fp = font_path or pick_font_path(FONT_CANDIDATES_TW, "繁体中文 (msjhbd/msjh)")
    cps = collect_codepoints(root, lang="tw")
    notice = "/* 自动生成的 ZV-E10 UI 精简 4bpp 繁体中文字体 (由 tools/gen_zh_font.py 生成) */"
    for size in (24, 20, 18):
        path = os.path.join(root, "src", f"zvp_font_tw{size}.c")
        render_font_c(fp, size, f"zvp_font_zh{size}", path, cps, notice)
        if size == 18:
            append_lut_icons_c(path)


def refresh_icons_in_file(out_path: str) -> None:
    with open(out_path, "r", encoding="utf-8") as f:
        content = f.read()
    marker = "\n/* 内嵌"
    pos = content.find(marker)
    if pos < 0:
        raise RuntimeError(f"未在 {out_path} 中找到内嵌图标段标记")
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(content[:pos] + "\n")
    append_lut_icons_c(out_path)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--vi-font", metavar="TTF",
        help="Generate only the Vietnamese fonts from Barlow Semi Condensed Regular",
    )
    parser.add_argument(
        "--ja-font", metavar="TTF",
        help="Generate only the Japanese fonts from the specified font file",
    )
    parser.add_argument(
        "--th-font", metavar="TTF",
        help="Generate only the Thai fonts from the specified font file",
    )
    parser.add_argument(
        "--tw-font", metavar="TTF",
        help="Generate only the Traditional Chinese fonts from the specified font file",
    )
    parser.add_argument(
        "--refresh-icons-in", metavar="C_FILE",
        help="Only refresh embedded LUT icons at the bottom of an existing font C file",
    )
    args = parser.parse_args()
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if args.refresh_icons_in:
        refresh_icons_in_file(args.refresh_icons_in)
        return
    if args.vi_font:
        generate_vietnamese(root, args.vi_font)
        return
    if args.ja_font:
        generate_japanese(root, args.ja_font)
        return
    if args.th_font:
        generate_thai(root, args.th_font)
        return
    if args.tw_font:
        generate_trad_chinese(root, args.tw_font)
        return

    fp_zh = pick_font_path(FONT_CANDIDATES_ZH, "中文 (msyh/simhei)")
    zh_cps = collect_codepoints(root, lang="zh")
    for size in (24, 20, 18):
        p = os.path.join(root, "src", f"zvp_font_zh{size}.c")
        render_font_c(fp_zh, size, f"zvp_font_zh{size}", p, zh_cps)
        if size == 18:
            append_lut_icons_c(p)

    en_cps = collect_codepoints(root, lang="en")
    for size in (24, 20, 18):
        p = os.path.join(root, "src", f"zvp_font_en{size}.c")
        render_font_c(fp_zh, size, f"zvp_font_zh{size}", p, en_cps)
        if size == 18:
            append_lut_icons_c(p)

    generate_japanese(root)
    generate_thai(root)


if __name__ == "__main__":
    main()
