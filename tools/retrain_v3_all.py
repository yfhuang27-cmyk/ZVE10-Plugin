#!/usr/bin/env python3
"""
ZV-E10 V3 全量 67 款色彩滤镜（10 组数据源）统一重训、6 项硬门禁质检与打包脚本。

整合原 retrain_v2_fixed.py（56 款）与 train_vlog_alchemy.py（11 款）为单一权威入口，
全面根治 #155（富士假黑白）、#162（高光过曝）、#167（V2 理光正片压不动高光且偏暗）、
Pentax 5 款撞车、Leica M8 缺 ForwardMatrix、Log +1.23 EV 输入扭曲及 sub0 派生错位。

用法：
  uv run --with torch --with numpy --with pillow python tools/retrain_v3_all.py --sample12
  uv run --with torch --with numpy --with pillow python tools/retrain_v3_all.py --only ricoh-gr-pos fuji-nc
  uv run --with torch --with numpy --with pillow python tools/retrain_v3_all.py --workers 6 --force --apply
"""
from __future__ import annotations

import argparse
import colorsys
import concurrent.futures
import json
import math
import struct
import sys
import time
import zlib
from pathlib import Path
from typing import Any

import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "tools"
OUT_DIR = REPO_ROOT / "build-looks" / "v3"
JSON_DIR = OUT_DIR / "json"
CALIB_JSON = REPO_ROOT / "docs" / "zve10_calibrated_response.json"
WB_JSON = REPO_ROOT / "docs" / "zve10_wb_telemetry.json"
ASSETS_DEFAULT = REPO_ROOT / "assets" / "lut" / "zvp_default.zplook"
ASSETS_V1FUJI = REPO_ROOT / "assets" / "lut" / "zvp_v1fuji.zplook"
ASSETS_LEGACY_V1 = ASSETS_V1FUJI  # 兼容别名：现承载 V1Fuji 11 款富士滤镜
BUILTINS_H = REPO_ROOT / "include" / "zvp_zplook_builtins.h"

# 10 组数据源绝对路径
ZVE10M2_DIR = Path(
    r"C:\Users\stars\Downloads\Sony-ZV-E10-II-Creative-Looks\Sony-ZV-E10-II-Creative-Looks\DxO PhotoLab"
)
FUJI_XMP_DIR = Path(
    r"C:\Users\stars\Downloads\Camera-Profile-for-Fujifilm-Film-Simulation-main\Camera-Profile-for-Fujifilm-Film-Simulation-main\Fujifilm Simulation LUT"
)
CAM_PROFILES_DIR = Path(r"D:\ADB\Adobe Lightroom Classic\Resources\CameraProfiles\Camera")
BASE_DCP = CAM_PROFILES_DIR / "Sony ZV-E10" / "Sony ZV-E10 Camera Standard.dcp"
ARRI_DIR = Path(r"C:\Users\stars\Downloads")
HASSEL_NATURAL = Path(r"C:\Users\stars\Downloads\lut-archive-64-luts\cubes\hasselblad-natural.cube")
HNCS_DIR = Path(
    r"C:\Users\stars\.gemini\antigravity\brain\f087563a-87b6-4d24-91ef-454752bf8f04\scratch\hncs_x2d"
)
VLOG_DIR = Path(r"C:\WorkDev\ZVE10-Plugin\build-looks\vlog_alchemy")

SONY_BASE = ZVE10M2_DIR / "SonyZVE10M2 Look ST.cube"
FUJI_ANCHOR = FUJI_XMP_DIR / "Provia.xmp"

SAMPLE_IDS = [
    "ricoh-gr-pos",
    "pentax-portrait",
    "pentax-vibrant",
    "pentax-landscape",
    "leica-m8",
    "fuji-nc",
    "arri-neutral",
    "zve10m2-fl",
    "zve10m2-se",
    "g9m2-leica-mono",
    "fuji-acros",
    "hasselblad-x2d",
    "cineon-2383",
    "hasselblad-natural",
]

HIGH_CONTRAST_IDS = {
    "ricoh-gr-pos",
    "ricoh-gr-hmono",
    "ricoh-gr-mono",
    "ricoh-gr-smono",
    "g9m2-leica-mono",
    "g9m2-mono-d",
    "g9m2-mono-s",
    "fuji-nc",
    "fuji-ebb",
    "zve10m2-fl",
    "zve10m2-fl3",
    "zve10m2-bw",
}

VLOG_11_IDS = {
    "leica-classic",
    "leica-natural",
    "red-ipp2-soft",
    "red-filmbias",
    "red-bleach",
    "red-offset",
    "red-achromic",
    "cineon-2383",
    "cineon-3513",
    "fuji-acros",
    "nikon-nlog709",
}

# 67 款全量配置（严格保持与既有 look_id 兼容）
SPECS_67: list[dict[str, Any]] = [
    # 1..12: Sony ZV-E10 II (paired against Look ST.cube + 10 Warm.cube 真多色温)
    {"id": "zve10m2-st",  "name": "ST",  "short": "ST",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look ST.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look ST Warm.cube")},
    {"id": "zve10m2-vv",  "name": "VV",  "short": "VV",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look VV.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look VV Warm.cube")},
    {"id": "zve10m2-vv2", "name": "VV2", "short": "VV2", "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look VV2.cube"), "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look VV2 Warm.cube")},
    {"id": "zve10m2-nt",  "name": "NT",  "short": "NT",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look NT.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look NT Warm.cube")},
    {"id": "zve10m2-pt",  "name": "PT",  "short": "PT",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look PT.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look PT Warm.cube")},
    {"id": "zve10m2-fl",  "name": "FL",  "short": "FL",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look FL.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look FL Warm.cube")},
    {"id": "zve10m2-fl2", "name": "FL2", "short": "FL2", "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look FL2.cube"), "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look FL2 Warm.cube")},
    {"id": "zve10m2-fl3", "name": "FL3", "short": "FL3", "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look FL3.cube"), "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look FL3 Warm.cube")},
    {"id": "zve10m2-in",  "name": "IN",  "short": "IN",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look IN.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look IN Warm.cube"), "fade_ec_relax": True},
    {"id": "zve10m2-sh",  "name": "SH",  "short": "SH",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look SH.cube"),  "warm": str(ZVE10M2_DIR / "SonyZVE10M2 Look SH Warm.cube"), "fade_ec_relax": True},
    {"id": "zve10m2-bw",  "name": "BW",  "short": "BW",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look BW.cube"),  "mono_mode": "true_mono"},
    {"id": "zve10m2-se",  "name": "SE",  "short": "SE",  "group": "sony", "mode": "sony_paired", "path": str(ZVE10M2_DIR / "SonyZVE10M2 Look SE.cube"),  "mono_mode": "tinted_mono", "tinted_mono_iy4_max_c": 16.0},

    # 13..23: Fuji 11（其中 9 款由 F-Log2 BAL 重训覆盖，PNH/NN 保留 V3-XMP；原始路径保留备注重训能力）
    {"id": "fuji-provia", "name": "Provia",        "short": "PRV", "group": "fuji", "mode": "scene_flog2", "path": str(FUJI_XMP_DIR / "Provia.xmp"),        "mat_off_w": 10.0},
    {"id": "fuji-velvia", "name": "Velvia",        "short": "VLV", "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Velvia.xmp"),        "mat_off_w": 10.0},
    {"id": "fuji-astia",  "name": "Astia",         "short": "AST", "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Astia.xmp"),         "mat_off_w": 10.0},
    {"id": "fuji-cc",     "name": "ClassicChrome", "short": "CC",  "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Classic Chrome.xmp"), "mat_off_w": 10.0},
    {"id": "fuji-pnstd",  "name": "ProNegStd",     "short": "PNS", "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Pro Neg Std.xmp"),   "mat_off_w": 10.0},
    {"id": "fuji-pnhi",   "name": "ProNegHi",      "short": "PNH", "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Pro Neg Hi.xmp"),    "mat_off_w": 10.0},
    {"id": "fuji-eterna", "name": "Eterna",        "short": "ET",  "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Eterna.xmp"),        "mat_off_w": 10.0, "fade_ec_relax": True},
    {"id": "fuji-reala",  "name": "RealaAce",      "short": "RA",  "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Reala Ace.xmp"),     "mat_off_w": 10.0},
    {"id": "fuji-nc",     "name": "ClassicNeg",    "short": "NC",  "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Classic Neg.xmp"),   "mat_off_w": 10.0, "fade_ec_relax": True},
    {"id": "fuji-nn",     "name": "NostalgicNeg",  "short": "NN",  "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Nostalgic Neg.xmp"), "mat_off_w": 10.0},
    {"id": "fuji-ebb",    "name": "BleachBypass",  "short": "EBB", "group": "fuji", "mode": "fuji_scene", "path": str(FUJI_XMP_DIR / "Bleach Bypass.xmp"), "mat_off_w": 10.0, "fade_ec_relax": True},

    # 24..30: Ricoh GR III 7 (DCP scene_linear + ForwardMatrix)
    {"id": "ricoh-gr-std",   "name": "GR_Standard", "short": "GRS",  "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Standard.dcp")},
    {"id": "ricoh-gr-vivid", "name": "GR_Vivid",    "short": "GRV",  "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Vivid.dcp")},
    {"id": "ricoh-gr-pos",   "name": "GR_Positive", "short": "GR+",  "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Positive Film.dcp")},
    {"id": "ricoh-gr-neg",   "name": "GR_Negative", "short": "GR-",  "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Negative Film.dcp")},
    {"id": "ricoh-gr-mono",  "name": "GR_Monotone", "short": "GRM",  "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Monotone.dcp"), "mono_mode": "true_mono"},
    {"id": "ricoh-gr-smono", "name": "GR_SoftMono", "short": "GRMS", "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Soft Monotone.dcp"), "mono_mode": "true_mono"},
    {"id": "ricoh-gr-hmono", "name": "GR_HardMono", "short": "GRMH", "group": "ricoh", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Ricoh GR III" / "RICOH GR III Camera Hard Monotone.dcp"), "mono_mode": "true_mono"},

    # 31..37: Panasonic DC-G9M2 7 (DCP scene_linear; Leica Mono 改为 tinted_mono 极轻微冷/暖银盐微调)
    {"id": "g9m2-classic-neo", "name": "G9_ClassicNeo", "short": "G9N",  "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera L Classic Neo.dcp"), "mat_off_w": 10.0},
    {"id": "g9m2-leica-mono",  "name": "G9_LeicaMono",  "short": "G9LM", "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera LEICA Monochrome.dcp"), "mono_mode": "tinted_mono", "leica_silver_tint": True, "tinted_mono_max_c": 4.0},
    {"id": "g9m2-mono-d",      "name": "G9_MonoD",      "short": "G9MD", "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera L Monochrome D.dcp"), "mono_mode": "true_mono"},
    {"id": "g9m2-mono-s",      "name": "G9_MonoS",      "short": "G9MS", "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera L Monochrome S.dcp"), "mono_mode": "true_mono"},
    {"id": "g9m2-cine-d2",     "name": "G9_CineD2",     "short": "CD2",  "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera Cinelike D2.dcp")},
    {"id": "g9m2-cine-v2",     "name": "G9_CineV2",     "short": "CV2",  "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera Cinelike V2.dcp")},
    {"id": "g9m2-flat",        "name": "G9_Flat",       "short": "FLT",  "group": "g9m2", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Panasonic DC-G9M2" / "Panasonic DC-G9M2 Camera Flat.dcp")},

    # 38..42: Pentax K-3 Mark III 5 (完整激活 ForwardMatrix2 + ColorMatrix2)
    {"id": "pentax-bright",    "name": "PX_Bright",    "short": "PXB", "group": "pentax", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Pentax K-3 Mark III" / "PENTAX K-3 Mark III Camera Bright.dcp")},
    {"id": "pentax-landscape", "name": "PX_Landscape", "short": "PXL", "group": "pentax", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Pentax K-3 Mark III" / "PENTAX K-3 Mark III Camera Landscape.dcp")},
    {"id": "pentax-natural",   "name": "PX_Natural",   "short": "PXN", "group": "pentax", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Pentax K-3 Mark III" / "PENTAX K-3 Mark III Camera Natural.dcp")},
    {"id": "pentax-portrait",  "name": "PX_Portrait",  "short": "PXP", "group": "pentax", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Pentax K-3 Mark III" / "PENTAX K-3 Mark III Camera Portrait.dcp")},
    {"id": "pentax-vibrant",   "name": "PX_Vibrant",   "short": "PXV", "group": "pentax", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Pentax K-3 Mark III" / "PENTAX K-3 Mark III Camera Vibrant.dcp")},

    # 43: Leica M8 (ForwardMatrix2 + Linear LookTableEncoding=0)
    {"id": "leica-m8", "name": "Leica_M8", "short": "M8", "group": "leica_m8", "mode": "dcp", "path": str(CAM_PROFILES_DIR / "Leica M8" / "Leica M8 Camera Standard.dcp")},

    # 44..53: ARRI A7s3 10 (Scene-Linear S-Log3 + 统一 +0.35 EV 对齐中灰)
    {"id": "arri-neutral",    "name": "Neutral",    "short": "Neutral", "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Neutral A7s3_33x.cube"),    "ev_shift": 0.35},
    {"id": "arri-bleach",     "name": "Bleach",     "short": "Bleach",  "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Bleach A7s3_33x.cube"),     "ev_shift": 0.35},
    {"id": "arri-eastman",    "name": "Eastman",    "short": "Eastman", "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Eastman A7s3_33x.cube"),    "ev_shift": 0.35},
    {"id": "arri-eastmanrm",  "name": "EastmanRM",  "short": "EastRM",  "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "EastmanRM A7s3_33x.cube"),  "ev_shift": 0.35},
    {"id": "arri-eterna",     "name": "Eterna",     "short": "Eterna",  "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Eterna A7s3_33x.cube"),     "ev_shift": 0.35},
    {"id": "arri-iceblue",    "name": "IceBlue",    "short": "IceBlue", "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "IceBlue A7s3_33x.cube"),    "ev_shift": 0.35},
    {"id": "arri-jamaica",    "name": "Jamaica",    "short": "Jamaica", "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Jamaica A7s3_33x.cube"),    "ev_shift": 0.35},
    {"id": "arri-tungsten",   "name": "Tungsten",   "short": "Tungstn", "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Tungsten A7s3_33x.cube"),   "ev_shift": 0.35},
    {"id": "arri-vision",     "name": "Vision",     "short": "Vision",  "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "Vision A7s3_33x.cube"),     "ev_shift": 0.35},
    {"id": "arri-visionteal", "name": "VisionTeal", "short": "VisTeal", "group": "arri", "mode": "scene_slog3", "path": str(ARRI_DIR / "VisionTeal A7s3_33x.cube"), "ev_shift": 0.35},

    # 54..56: Hasselblad 3
    {"id": "hasselblad-natural", "name": "Hasselblad", "short": "Hassel", "group": "hasselblad", "mode": "srgb_cube",   "path": str(HASSEL_NATURAL), "white_stretch_to": 0.95},
    {"id": "hasselblad-x2d",     "name": "HNCS_X2D",   "short": "HNCS+",  "group": "hasselblad", "mode": "phocus_hncs", "intent": "standard",     "curve_file": "filmcurve_type6_companding2.hcurve", "ev_offset": 0.00, "mat_off_w": 10.0},
    {"id": "hasselblad-hncsf",   "name": "HNCS",       "short": "HNCS",   "group": "hasselblad", "mode": "phocus_hncs", "intent": "reproduction", "curve_file": "filmcurve_type7_companding2.hcurve", "ev_offset": 0.00, "mat_off_w": 10.0},

    # 57..67: V-Log Alchemy 11 (Scene-Linear V-Log + 分 4 子类差异化)
    {"id": "leica-classic", "name": "Leica_Classic", "short": "L-Cls",  "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Leica/L-Log_to_Classic_VLog.cube"),                                        "ev_shift": 0.35,  "split_tone_gray": True},
    {"id": "leica-natural", "name": "Leica_Natural", "short": "L-Nat",  "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Leica/L-Log_to_Natural_VLog.cube"),                                        "ev_shift": 0.35},
    {"id": "red-ipp2-soft", "name": "RED_IPP2Soft",  "short": "RED-S",  "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/RED/REC709_MEDIUM_CONTRAST_Soft_VLog.cube"),                               "ev_shift": 0.15},
    {"id": "red-filmbias",  "name": "RED_FilmBias",  "short": "RED-F",  "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Nikon/RED_FilmBias_Rec2020_N-Log_to_Rec709_BT1886_VLog.cube"),             "ev_shift": 0.00},
    {"id": "red-bleach",    "name": "RED_Bleach",    "short": "RED-B",  "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Nikon/RED_FilmBiasBleachBypass_Rec2020_N-Log_to_Rec709_BT1886_VLog.cube"), "ev_shift": -0.12},
    {"id": "red-offset",    "name": "RED_Offset",    "short": "RED-O",  "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Nikon/RED_FilmBiasOffset_Rec2020_N-Log_to_Rec709_BT1886_VLog.cube"),       "ev_shift": 0.00,  "split_tone_gray": True},
    {"id": "red-achromic",  "name": "RED_Achromic",  "short": "RED-BW", "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Nikon/RED_Achromic_Rec2020_N-Log_to_Rec709_VLog.cube"),                    "ev_shift": 0.05,  "mono_mode": "true_mono"},
    {"id": "cineon-2383",   "name": "Kodak_2383",    "short": "2383",   "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Cineon/Cineon_to_Kodak_2383_D65_VLog.cube"),                                "ev_shift": 0.05,  "split_tone_gray": True, "fade_ec_relax": True},
    {"id": "cineon-3513",   "name": "Fuji_3513DI",   "short": "3513",   "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Cineon/Cineon_to_Fuji_3513DI_D65_VLog.cube"),                                "ev_shift": 0.05,  "split_tone_gray": True, "fade_ec_relax": True},
    {"id": "fuji-acros",    "name": "Acros",         "short": "ACROS",  "group": "fuji", "mode": "scene_flog2", "path": str(VLOG_DIR / "Luts/Fujifilm/FLog2C_to_ACROS_VLog.cube"),                                      "ev_shift": 0.05,  "mono_mode": "true_mono"},
    {"id": "nikon-nlog709", "name": "Nikon_NLog",    "short": "NLog",   "group": "vlog", "mode": "scene_vlog", "path": str(VLOG_DIR / "Luts/Nikon/N-Log_BT2020_to_REC709_BT1886_VLog.cube"),                            "ev_shift": 0.15},
]

# 注：原 FUJI_PLUS_SPECS（NC+/VLV+/AST+）已移除，V3 默认包恢复 67 款（富士 12 款 = F-Log2 BAL 10 款 + V3 保留 PNH/NN）。
FLOG2_BAL_JSON_DIR = REPO_ROOT / "build-looks" / "v3_fuji_flog2" / "json_bal"
FLOG2_BAL_MAP: dict[str, str] = {
    "flog2-provia": "fuji-provia",
    "flog2-velvia": "fuji-velvia",
    "flog2-astia":  "fuji-astia",
    "flog2-cc":     "fuji-cc",
    "flog2-pnstd":  "fuji-pnstd",
    "flog2-eterna": "fuji-eterna",
    "flog2-reala":  "fuji-reala",
    "flog2-nc":     "fuji-nc",
    "flog2-ebb":    "fuji-ebb",
    "flog2-acros":  "fuji-acros",
}


THNC_JSON = REPO_ROOT / "build-looks" / "v3_hncs_thomas" / "json" / "hasselblad-thomas.json"
V1_REF_ZPLOOK = REPO_ROOT / "build-looks" / "v3" / "v1_ref.zplook"

# V3 包物理槽位顺序（68 款，所有品牌严格连续、无跨段）：
# 1..12 Sony | 13..24 Fuji(含 ACROS) | 25..31 Ricoh | 32..38 G9M2 | 39..43 Pentax |
# 44..53 ARRI | 54..57 Hasselblad | 58..60 Leica(含 M8) | 61..65 RED | 66..67 Cineon | 68 Nikon
BUNDLE_ORDER_IDS: list[str] = [
    # Sony 1..12
    "zve10m2-st", "zve10m2-vv", "zve10m2-vv2", "zve10m2-nt", "zve10m2-pt", "zve10m2-fl",
    "zve10m2-fl2", "zve10m2-fl3", "zve10m2-in", "zve10m2-sh", "zve10m2-bw", "zve10m2-se",
    # Fuji 13..24
    "fuji-provia", "fuji-velvia", "fuji-astia", "fuji-cc", "fuji-pnstd", "fuji-pnhi",
    "fuji-eterna", "fuji-reala", "fuji-nc", "fuji-nn", "fuji-ebb", "fuji-acros",
    # Ricoh 25..31
    "ricoh-gr-std", "ricoh-gr-vivid", "ricoh-gr-pos", "ricoh-gr-neg",
    "ricoh-gr-mono", "ricoh-gr-smono", "ricoh-gr-hmono",
    # G9M2 32..38
    "g9m2-classic-neo", "g9m2-leica-mono", "g9m2-mono-d", "g9m2-mono-s",
    "g9m2-cine-d2", "g9m2-cine-v2", "g9m2-flat",
    # Pentax 39..43
    "pentax-bright", "pentax-landscape", "pentax-natural", "pentax-portrait", "pentax-vibrant",
    # ARRI 44..53
    "arri-neutral", "arri-bleach", "arri-eastman", "arri-eastmanrm", "arri-eterna",
    "arri-iceblue", "arri-jamaica", "arri-tungsten", "arri-vision", "arri-visionteal",
    # Hasselblad 54..57
    "hasselblad-natural", "hasselblad-x2d", "hasselblad-hncsf", "hasselblad-thncs",
    # Leica 58..60
    "leica-m8", "leica-classic", "leica-natural",
    # RED 61..65
    "red-ipp2-soft", "red-filmbias", "red-bleach", "red-offset", "red-achromic",
    # Cineon 66..67
    "cineon-2383", "cineon-3513",
    # Nikon 68
    "nikon-nlog709",
]


def _bundle_spec_for_item(it: dict[str, Any]) -> dict[str, Any]:
    if it["id"] == "hasselblad-x2d":
        # 哈苏 HNCS+ 改用 V1 原版零损迁入（保留 ID hasselblad-x2d 与名称 HNCS_X2D / HNCS+）
        if not V1_REF_ZPLOOK.exists():
            import subprocess
            try:
                raw_v1 = subprocess.check_output(
                    ["git", "show", "7125ea83:assets/lut/zvp_v1.zplook"], cwd=str(REPO_ROOT)
                )
            except Exception as exc:
                raise FileNotFoundError(f"缺少 V1 参考包且无法从 git 历史提取: {V1_REF_ZPLOOK}") from exc
            V1_REF_ZPLOOK.parent.mkdir(parents=True, exist_ok=True)
            V1_REF_ZPLOOK.write_bytes(raw_v1)
        return {"migrate_from_bundle": str(V1_REF_ZPLOOK), "id": "hasselblad-x2d"}
    for bid, fid in FLOG2_BAL_MAP.items():
        if it["id"] == fid:
            return {"json": str(FLOG2_BAL_JSON_DIR / f"{bid}.json"), "id": it["id"], "name": it["name"], "short": it["short"]}
    return {"json": str(JSON_DIR / f"{it['id']}.json"), "id": it["id"], "name": it["name"], "short": it["short"]}


def _build_manifest_v3() -> list[dict[str, Any]]:
    by_id: dict[str, dict[str, Any]] = {it["id"]: _bundle_spec_for_item(it) for it in SPECS_67}
    by_id["hasselblad-thncs"] = {
        "json": str(THNC_JSON), "id": "hasselblad-thncs", "name": "THNCS", "short": "THNCS",
    }
    assert len(BUNDLE_ORDER_IDS) == 68 and len(set(BUNDLE_ORDER_IDS)) == 68
    assert set(BUNDLE_ORDER_IDS) == set(by_id.keys()), "BUNDLE_ORDER_IDS 与滤镜集合不一致"

    # 品牌不跨段硬校验：每个品牌前缀只能出现一次连续段
    prefixes = ("zve10m2-", "fuji-", "ricoh-", "g9m2-", "pentax-", "arri-", "hasselblad-", "leica-", "red-", "cineon-", "nikon-")
    seen_brands: set[str] = set()
    prev_brand = ""
    for lid in BUNDLE_ORDER_IDS:
        b = next(p for p in prefixes if lid.startswith(p))
        if b != prev_brand:
            assert b not in seen_brands, f"品牌 {b} 发生跨段分裂"
            seen_brands.add(b)
            prev_brand = b

    return [by_id[lid] for lid in BUNDLE_ORDER_IDS]

_TEMP_TABLE = [
    (0.0,   0.18006, 0.26352, -0.24341), (10.0,  0.18066, 0.26589, -0.25479),
    (20.0,  0.18133, 0.26846, -0.26876), (30.0,  0.18208, 0.27119, -0.28539),
    (40.0,  0.18293, 0.27407, -0.30470), (50.0,  0.18388, 0.27709, -0.32675),
    (60.0,  0.18494, 0.28021, -0.35156), (70.0,  0.18611, 0.28342, -0.37915),
    (80.0,  0.18740, 0.28668, -0.40955), (90.0,  0.18880, 0.28997, -0.44278),
    (100.0, 0.19032, 0.29326, -0.47888), (125.0, 0.19462, 0.30141, -0.58204),
    (150.0, 0.19962, 0.30921, -0.70471), (175.0, 0.20525, 0.31647, -0.84901),
    (200.0, 0.21142, 0.32312, -1.0182),  (225.0, 0.21807, 0.32909, -1.2168),
    (250.0, 0.22511, 0.33439, -1.4512),  (275.0, 0.23247, 0.33904, -1.7298),
    (300.0, 0.24010, 0.34308, -2.0637),  (325.0, 0.24702, 0.34655, -2.4681),
    (350.0, 0.25591, 0.34951, -2.9641),  (375.0, 0.26400, 0.35200, -3.5814),
    (400.0, 0.27218, 0.35407, -4.3633),  (425.0, 0.28039, 0.35577, -5.3762),
    (450.0, 0.28863, 0.35714, -6.7262),  (475.0, 0.29685, 0.35823, -8.5955),
    (500.0, 0.30505, 0.35907, -11.324),  (525.0, 0.31320, 0.35968, -15.628),
    (550.0, 0.32129, 0.36011, -23.325),  (575.0, 0.32931, 0.36038, -40.770),
    (600.0, 0.33724, 0.36051, -116.45),
]


def _check_source_paths() -> None:
    missing: list[str] = []
    for p in (SONY_BASE, FUJI_ANCHOR, BASE_DCP, CALIB_JSON, WB_JSON, ASSETS_V1FUJI):
        if not p.exists():
            missing.append(str(p))
    for item in SPECS_67:
        if item["mode"] == "phocus_hncs":
            for fn in ("LUTTable100MP3.hncs", "x2d_ii_100c_calibration.json", item["curve_file"]):
                fp = HNCS_DIR / fn
                if not fp.exists():
                    missing.append(str(fp))
        else:
            if not Path(item["path"]).exists():
                missing.append(item["path"])
            if "warm" in item and not Path(item["warm"]).exists():
                missing.append(item["warm"])
    if missing:
        raise FileNotFoundError("缺少以下源路径：\n  " + "\n  ".join(missing))


def _apply_leica_silver_tint(tgt_srgb: np.ndarray, trainer: Any) -> np.ndarray:
    """为 G9M2 Leica Monochrome 注入极轻微银盐冷/暖微调色：暗部微冷银、中亮部微暖银、纯白严格中性。"""
    lab = trainer.srgb_to_lab_np(tgt_srgb)
    L = lab[:, 0]
    # 确保底层先去色为纯亮度灰，再叠加极克制平滑银盐色偏
    a = np.zeros_like(L)
    b = np.zeros_like(L)
    # 暗部 (L* in 0..42): 峰值 (-0.3, -1.2)
    cool_w = np.clip(np.sin(np.clip(L / 42.0, 0.0, 1.0) * math.pi), 0.0, 1.0)
    # 中亮部 (L* in 38..90): 峰值 (+0.4, +1.0)
    warm_w = np.clip(np.sin(np.clip((L - 38.0) / 52.0, 0.0, 1.0) * math.pi), 0.0, 1.0)
    # 纯黑/纯白保护
    a = -0.3 * cool_w + 0.4 * warm_w
    b = -1.2 * cool_w + 1.0 * warm_w
    white_fade = np.clip((92.0 - L) / 10.0, 0.0, 1.0)
    lab[:, 1] = a * white_fade
    lab[:, 2] = b * white_fade
    return np.clip(trainer.lab_to_srgb_np(lab), 0.0, 1.0).astype(np.float32)


def _train_phocus_hncs(
    item: dict[str, Any],
    calib_data: dict[str, Any],
    wb_data: dict[str, Any],
    trainer: Any,
) -> dict[str, Any]:
    sys.path.insert(0, str(HNCS_DIR))
    import build_hncs_x2d_cube as bh

    bh.TEMP_TABLE = _TEMP_TABLE
    cal = json.loads((HNCS_DIR / "x2d_ii_100c_calibration.json").read_text(encoding="utf-8"))
    cm1 = np.array(cal["colorMatrix1"], dtype=np.float64).reshape((3, 3))
    hb = (HNCS_DIR / "LUTTable100MP3.hncs").read_bytes()
    hlen = struct.unpack_from("<I", hb, 8)[0]
    hdr = json.loads(hb[12 : 12 + hlen].decode("utf-8"))
    floats = np.frombuffer(zlib.decompress(hb[12 + hlen :]), dtype="<f4").astype(np.float64)
    cb = (HNCS_DIR / item["curve_file"]).read_bytes()
    curve = np.frombuffer(cb[68:], dtype="<u2").astype(np.float64) / 65535.0

    def _interp_cct(anchors: list[tuple[float, np.ndarray]], cct: float) -> np.ndarray:
        a = sorted(anchors, key=lambda x: x[0])
        if cct <= a[0][0]:
            return a[0][1]
        if cct >= a[-1][0]:
            return a[-1][1]
        for i in range(1, len(a)):
            if cct <= a[i][0]:
                f = (cct - a[i - 1][0]) / max(a[i][0] - a[i - 1][0], 1e-6)
                return a[i - 1][1] * (1.0 - f) + a[i][1] * f
        return a[-1][1]

    def eval_phocus(lin_srgb: np.ndarray, cct: float, ev_lut: float, apply_rolloff: bool = True) -> np.ndarray:
        mat_anchors = [
            (float(m["temperature"]), floats[m["values"]["offset"] : m["values"]["offset"] + m["values"]["count"]].reshape((3, 3)))
            for m in hdr["matrices"]
        ]
        grid = hdr["grid"]
        wg, hg = int(grid["width"]), int(grid["height"])
        tbl_anchors = [
            (float(t["temperature"]), floats[t["values"]["offset"] : t["values"]["offset"] + t["values"]["count"]].reshape((hg, wg, 2)))
            for t in hdr["tables"]
            if t["intent"] == item["intent"]
        ]
        m_phocus = _interp_cct(mat_anchors, cct)
        cmap = _interp_cct(tbl_anchors, cct)
        white_xy = bh.planckian_white_xy(float(cct))
        pro_to_cam = np.linalg.inv(bh.compute_wb_camera_to_working(cm1, white_xy, "PROPHOTO"))
        srgb_to_pro = bh.compute_xyz_d50_to_gamut("PROPHOTO") @ np.linalg.inv(bh.compute_xyz_d50_to_gamut("SRGB"))
        cam_to_hncs = np.linalg.inv(bh.HNCS_RGB_TO_XYZ_D50) @ m_phocus
        lin_srgb_to_hncs = cam_to_hncs @ pro_to_cam @ srgb_to_pro
        hncs_to_lin_srgb = bh.compute_xyz_d50_to_gamut("SRGB") @ np.linalg.inv(bh.compute_xyz_d50_to_gamut("HNCS"))

        lin_in = np.maximum(np.asarray(lin_srgb, dtype=np.float64), 0.0) * (2.0 ** ev_lut)
        hncs = lin_in @ lin_srgb_to_hncs.T
        ycc = hncs @ bh.HNCS_RGB_TO_YCC.T
        y = ycc[..., 0]
        pos_mask = y > 1e-6
        cb_s, cr_s, div_f = float(grid["cbStart"]), float(grid["crStart"]), float(grid["divFactor"])
        y_safe = np.where(pos_mask, y, 1.0)
        gx = np.clip(div_f * (ycc[..., 1] / y_safe) - cb_s, 0.0, wg - 1.0)
        gy = np.clip(div_f * (ycc[..., 2] / y_safe) - cr_s, 0.0, hg - 1.0)
        ix = np.clip(np.floor(gx).astype(np.int64), 0, wg - 2)
        iy = np.clip(np.floor(gy).astype(np.int64), 0, hg - 2)
        fx, fy = (gx - ix)[..., None], (gy - iy)[..., None]
        mapped = (cmap[iy, ix] * (1.0 - fx) + cmap[iy, ix + 1] * fx) * (1.0 - fy) + (
            cmap[iy + 1, ix] * (1.0 - fx) + cmap[iy + 1, ix + 1] * fx
        ) * fy

        avg = np.mean(hncs, axis=-1)
        rel_dist = np.max(np.abs(hncs - avg[..., None]), axis=-1) / np.maximum(np.abs(avg), 1e-6)
        gray_w = np.where(np.abs(avg) > 1e-6, np.clip((rel_dist - 0.002) / 0.006, 0.0, 1.0), 0.0)
        low_w = np.where(y * 65535.0 < 12.0, np.clip((y * 65535.0 - 2.0) / 10.0, 0.0, 1.0), 1.0)
        w = np.minimum(gray_w, low_w)[..., None]
        ycc_mapped = np.concatenate([y[..., None], ycc[..., 1:] * (1.0 - w) + (mapped * (y_safe[..., None] / div_f)) * w], axis=-1)
        hncs_mapped = np.where(pos_mask[..., None], ycc_mapped @ bh.HNCS_YCC_TO_RGB.T, hncs)

        # V3 修复：对 hncs_mapped > 0.65 接入 C1 软膝高光压缩，避免 filmcurve 硬裁切导致 x=2800 提前死白
        if apply_rolloff:
            max_h = max(float(np.max(hncs_mapped)), 1.25)
            hncs_fc = trainer.soft_knee_compress_to_unit(hncs_mapped, knee=0.65, max_in=max_h, top_out=0.996)
        else:
            hncs_fc = np.clip(hncs_mapped, 0.0, 1.0 - 1e-7)
        idx_c = np.clip(np.floor(np.clip(hncs_fc, 0.0, 1.0 - 1e-7) * 65536.0).astype(np.int64), 0, 65535)
        hncs_lin = np.power(np.maximum(curve[idx_c], 0.0), 2.2)
        return bh.linear_to_srgb(hncs_lin @ hncs_to_lin_srgb.T)

    ev_hw = trainer.solve_hw_midgray_ev(calib_data, target_luma=0.476)
    g18 = np.array([[0.18, 0.18, 0.18]], dtype=np.float64)
    lo, hi = -4.0, 2.0
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        out = eval_phocus(g18, 5550.0, mid, apply_rolloff=False)[0]
        if 0.299 * out[0] + 0.587 * out[1] + 0.114 * out[2] < 0.476:
            lo = mid
        else:
            hi = mid
    ev_lut = 0.5 * (lo + hi) + float(item.get("ev_offset", 0.0))

    pal_srgb, pal_gray = trainer._generate_sample_palette()
    lin_color = np.maximum(trainer.srgb_to_linear_np(pal_srgb[~pal_gray]), 0.002)
    extra_rows = []
    for pk in (1.08, 1.38, 1.75, 2.20):
        for h in np.linspace(0.0, 1.0, 12, endpoint=False):
            r, g, b = colorsys.hsv_to_rgb(float(h), 0.28, 1.0)
            m = max(r, g, b, 1e-6)
            extra_rows.append([max(0.002, r / m * pk), max(0.002, g / m * pk), max(0.002, b / m * pk)])
    for r_s, g_s, b_s in ((0.78, 0.56, 0.46), (0.88, 0.70, 0.60), (0.64, 0.45, 0.37)):
        base_lin = trainer.srgb_to_linear_np(np.array([r_s, g_s, b_s], dtype=np.float64))
        for mult in (0.65, 1.45, 2.10):
            v = np.maximum(base_lin * mult, 0.002)
            extra_rows.append([float(v[0]), float(v[1]), float(v[2])])
    lin_extra = np.array(extra_rows, dtype=np.float64)
    u_g = np.linspace(0.002 ** (1.0 / 2.2), 2.23 ** (1.0 / 2.2), 64, dtype=np.float64)
    u_g_dark = np.linspace(0.015, 0.085, 16, dtype=np.float64)
    lin_gray = np.vstack([np.repeat((u_g ** 2.2)[:, None], 3, axis=1), np.repeat(u_g_dark[:, None], 3, axis=1)])
    lin_all = np.vstack([lin_color, lin_extra, lin_gray])
    is_gray = np.zeros(len(lin_all), dtype=bool)
    is_gray[len(lin_color) + len(lin_extra) :] = True

    x_in_np = np.clip((lin_all @ trainer.K_SRGB_TO_PRE_EC_MAT.T) * (4096.0 * (2.0 ** ev_hw)), 0.0, 8192.0).astype(np.float32)
    src_np = trainer.forward_hw_stock_srgb(x_in_np, calib_data)
    tgt_np = eval_phocus(lin_all, 5550.0, ev_lut, apply_rolloff=True).astype(np.float32)
    wb_cct = {"3200K": 3200.0, "4300K": 4300.0, "5500K": 5550.0, "6500K": 5550.0, "8000K": 8000.0, "FL_WarmWhite": 3050.0, "FL_CoolWhite": 4200.0}
    wb_targets = {k: eval_phocus(lin_all, cct, ev_lut, apply_rolloff=True).astype(np.float32) for k, cct in wb_cct.items()}

    recipe, _ = trainer.train_look(
        src_np=src_np,
        tgt_np=tgt_np,
        is_gray_np=is_gray,
        calib_data=calib_data,
        name=item["name"],
        source_meta={
            "type": "phocus_hncs",
            "file": "LUTTable100MP3.hncs",
            "curve_file": item["curve_file"],
            "intent": item["intent"],
            "input_space": "scene_linear_pre_ec_rolloff",
            "ev_hw": round(ev_hw, 5),
            "ev_lut": round(ev_lut, 5),
        },
        steps_stage1=380,
        steps_stage2_coef=250,
        steps_stage2_joint=650,
        max_cross=120,
        mat_off_w=float(item.get("mat_off_w", 10.0)),
        strip_stock_lut=False,
        hdr_headroom_ev=0.0,
        use_measured_coef_denom=True,
        wb_telemetry=wb_data,
        wb_reg=0.03,
        steps_stage3_wb=160,
        x_in_override=x_in_np,
        wb_targets_by_point=wb_targets,
        mono_mode="color",
        tail_mode="flat_4096",
        lut_iy3_max_dy=4.0,
        lut_neutral_dy_max=2.0,
        gray_loss_boost=3.5,
    )
    return recipe


def train_one_worker(task: tuple[int, dict[str, Any], bool]) -> tuple[str, float, dict[str, Any]]:
    _idx, item, force = task
    import torch

    torch.set_num_threads(4)
    sys.path.insert(0, str(TOOLS_DIR))
    import train_zve10_look as trainer

    out_json = JSON_DIR / f"{item['id']}.json"
    if out_json.exists() and not force:
        rec = json.loads(out_json.read_text(encoding="utf-8"))
        return item["id"], 0.0, rec

    calib_data = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    wb_data = json.loads(WB_JSON.read_text(encoding="utf-8"))
    mono_mode = str(item.get("mono_mode", "color"))
    mc_val = 0 if mono_mode in ("true_mono", "tinted_mono") else 120
    mat_off_w = float(item.get("mat_off_w", 6.0))
    fade_ec_relax = bool(item.get("fade_ec_relax", False))
    split_tone_gray = bool(item.get("split_tone_gray", False))
    tinted_max_c = float(item.get("tinted_mono_max_c", 63.0))
    tinted_iy4_max_c = float(item.get("tinted_mono_iy4_max_c", 0.0))

    common_kw: dict[str, Any] = dict(
        steps_stage1=380,
        steps_stage2_coef=250,
        steps_stage2_joint=650,
        max_cross=mc_val,
        mat_off_w=mat_off_w,
        use_measured_coef_denom=True,
        wb_telemetry=wb_data if mono_mode == "color" else None,
        wb_reg=0.03,
        steps_stage3_wb=160,
        mono_mode=mono_mode,
        lut_iy3_max_dy=4.0,
        lut_neutral_dy_max=2.0,
        split_tone_gray=split_tone_gray,
        fade_ec_relax=fade_ec_relax,
        gray_loss_boost=3.5,
        tinted_mono_max_c=tinted_max_c,
        tinted_mono_iy4_max_c=tinted_iy4_max_c,
    )

    t0 = time.perf_counter()
    mode = item["mode"]
    if mode == "phocus_hncs":
        recipe = _train_phocus_hncs(item, calib_data, wb_data, trainer)
    elif mode == "sony_paired":
        p = Path(item["path"])
        warm_p = Path(item["warm"]) if "warm" in item else None
        src_np, tgt_np, warm_np, gray_np, title = trainer.build_warm_day_samples(
            p,
            warm_lut_path=warm_p,
            base_lut_path=SONY_BASE,
            input_space="prophoto18",
            max_samples=1200,
        )
        recipe, _ = trainer.train_look(
            src_np=src_np,
            tgt_np=tgt_np,
            is_gray_np=gray_np,
            calib_data=calib_data,
            name=item["name"],
            source_meta={
                "type": "cube",
                "file": p.name,
                "base_file": SONY_BASE.name,
                "warm_file": warm_p.name if warm_p else None,
                "title": title,
                "input_space": "paired_prophoto18",
            },
            strip_stock_lut=True,
            hdr_headroom_ev=0.0,
            tgt_warm_np=warm_np,
            tail_mode="flat_4096",
            **common_kw,
        )
    elif mode == "fuji_scene":
        p = Path(item["path"])
        x_in_ovr, src_np, tgt_np, _w, gray_np, title, ev_hw, ev_lut = trainer.build_scene_linear_samples(
            p,
            FUJI_ANCHOR,
            calib_data,
            warm_lut_path=None,
            highlight_rolloff=True,
            rolloff_knee=0.42,
            max_lin=2.23,
        )
        recipe, _ = trainer.train_look(
            src_np=src_np,
            tgt_np=tgt_np,
            is_gray_np=gray_np,
            calib_data=calib_data,
            name=item["name"],
            source_meta={
                "type": "xmp",
                "file": p.name,
                "scene_linear_anchor": FUJI_ANCHOR.name,
                "title": title,
                "input_space": "scene_linear_pre_ec_rolloff",
                "ev_hw": round(ev_hw, 5),
                "ev_lut": round(ev_lut, 5),
            },
            strip_stock_lut=False,
            hdr_headroom_ev=0.0,
            x_in_override=x_in_ovr,
            tail_mode="flat_4096",
            **common_kw,
        )
    elif mode == "dcp":
        p = Path(item["path"])
        src_np, tgt_np, gray_np, title = trainer.build_training_samples_from_dcp(
            p,
            base_dcp_path=BASE_DCP,
            match_exposure=True,
            hdr_headroom_ev=0.0,
            scene_linear_mode=True,
            use_forward_matrix=True,
        )
        if item.get("leica_silver_tint", False):
            tgt_np = _apply_leica_silver_tint(tgt_np, trainer)
        recipe, _ = trainer.train_look(
            src_np=src_np,
            tgt_np=tgt_np,
            is_gray_np=gray_np,
            calib_data=calib_data,
            name=item["name"],
            source_meta={
                "type": "dcp",
                "file": p.name,
                "base_file": BASE_DCP.name,
                "title": title,
                "scene_linear_mode": True,
                "use_forward_matrix": True,
                "leica_silver_tint": bool(item.get("leica_silver_tint", False)),
            },
            strip_stock_lut=True,
            hdr_headroom_ev=0.0,
            tail_mode="flat_4096",
            **common_kw,
        )
    elif mode in ("scene_slog3", "scene_vlog", "scene_flog2"):
        p = Path(item["path"])
        if mode == "scene_slog3":
            log_space = "slog3"
        elif mode == "scene_vlog":
            log_space = "vlog"
        else:
            # 优先使用已训好的官方 F-Log2 BAL 平衡档 JSON（train_fuji_flog2.py 产出）
            bal_src = next((FLOG2_BAL_JSON_DIR / f"{bid}.json" for bid, fid in FLOG2_BAL_MAP.items() if fid == item["id"]), None)
            if bal_src is None or not bal_src.exists():
                raise FileNotFoundError(f"缺少 F-Log2 BAL JSON: {bal_src}（请先运行 train_fuji_flog2.py）")
            rec = json.loads(bal_src.read_text(encoding="utf-8"))
            out_json.write_text(json.dumps(rec, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            return item["id"], time.perf_counter() - t0, rec
        ev_shift = float(item.get("ev_shift", 0.0))
        x_in_ovr, src_np, tgt_np, gray_np, title, ev_hw = trainer.build_scene_linear_log_samples(
            p, log_space=log_space, calib_data=calib_data, ev_shift=ev_shift, max_lin=4.5
        )
        recipe, _ = trainer.train_look(
            src_np=src_np,
            tgt_np=tgt_np,
            is_gray_np=gray_np,
            calib_data=calib_data,
            name=item["name"],
            source_meta={
                "type": "cube",
                "file": p.name,
                "title": title,
                "input_space": f"scene_linear_{log_space}",
                "ev_shift": ev_shift,
                "ev_hw": round(ev_hw, 5),
            },
            strip_stock_lut=False,
            hdr_headroom_ev=1.0,
            x_in_override=x_in_ovr,
            tail_mode="hdr_rolloff",
            **common_kw,
        )
    elif mode == "srgb_cube":
        p = Path(item["path"])
        src_np, tgt_np, gray_np, title = trainer.build_training_samples_from_cube(
            p, "srgb", ev_shift=0.0, hdr_headroom_ev=0.0
        )
        w_to = item.get("white_stretch_to")
        if w_to is not None:
            # 将原生白点 0.842 在 y > 0.50 段做 C1 平滑拉伸至 ~0.95，保留中灰 0.491 不变
            y_in = np.maximum(np.max(tgt_np, axis=1, keepdims=True), 0.0)
            y_max_gray = float(np.max(tgt_np[gray_np])) if np.any(gray_np) else 0.842
            if y_max_gray > 0.55 and y_max_gray < float(w_to):
                t = np.clip((y_in - 0.50) / max(y_max_gray - 0.50, 1e-4), 0.0, 1.0)
                boost = (float(w_to) / y_max_gray - 1.0) * (t * t)
                tgt_np = np.clip(tgt_np * (1.0 + boost), 0.0, 1.0).astype(np.float32)
        recipe, _ = trainer.train_look(
            src_np=src_np,
            tgt_np=tgt_np,
            is_gray_np=gray_np,
            calib_data=calib_data,
            name=item["name"],
            source_meta={
                "type": "cube",
                "file": p.name,
                "title": title,
                "input_space": "srgb",
                "white_stretch_to": w_to,
            },
            strip_stock_lut=False,
            hdr_headroom_ev=0.0,
            tail_mode="flat_4096",
            **common_kw,
        )
    else:
        raise ValueError(f"Unknown mode: {mode}")

    out_json.write_text(json.dumps(recipe, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return item["id"], time.perf_counter() - t0, recipe


def _build_ec_x(seg_start: list[int], seg_width: list[int], exps: list[int]) -> np.ndarray:
    xs = []
    for s in range(9):
        n = 1 << exps[s]
        step = seg_width[s] / n
        for j in range(1, n + 1):
            xs.append(seg_start[s] + j * step)
    return np.array(xs, dtype=np.float64)


def _apply_v3_tone_curve_py(
    y96_in: np.ndarray, exps: list[int], seg_start: list[int], seg_width: list[int], c: int, h: int, s: int, fade: int = 0
) -> tuple[np.ndarray, np.ndarray]:
    """与 P0 src/zvp_lut.c::apply_tone_curve_adj() 逐行等价的 Python 仿真。"""
    x_phys = _build_ec_x(seg_start, seg_width, exps)
    y_orig = np.clip(y96_in / 65500.0, 0.0, 1.0)
    y_work = y_orig.copy()
    h_neg_amt = min(max(-h / 9.0, 0.0), 1.0) if h < 0 else 0.0

    if h < 0:
        y_top = float(y96_in[95])
        y_thr = min(65250.0, max(y_top - 120.0, y_top * 0.996))
        k_sat = 95
        for i in range(95):
            if y96_in[i] >= 65450.0 or (y_top > 32768.0 and (y96_in[i] == y_top or y96_in[i] >= y_thr)):
                k_sat = i
                break
        if x_phys[k_sat] > 4096.0:
            for i in range(95):
                if x_phys[i] >= 4096.0:
                    if y_orig[i] >= 0.90:
                        k_sat = i
                    break
        x_sat = float(x_phys[k_sat])
        if x_sat < 8191.0:
            x_knee = x_sat * 0.25
            x_end = x_sat + (8192.0 - x_sat) * h_neg_amt
            span_in = x_sat - x_knee
            span_out = x_end - x_knee
            if span_in > 1.0 and span_out > span_in:
                tail_gap = max(float(y_orig[95] - y_orig[k_sat]), 0.0)
                alpha = span_out / span_in
                for i in range(96):
                    xi = float(x_phys[i])
                    if xi > x_knee:
                        sn = (xi - x_knee) / span_out
                        if sn >= 1.0:
                            y_work[i] = y_orig[i]
                        else:
                            g = (alpha * sn) / (1.0 + (alpha - 1.0) * sn)
                            x_src = x_knee + span_in * g
                            if x_src <= 0.0:
                                y_src = 0.0
                            elif x_src <= x_phys[0]:
                                y_src = float(y_orig[0] * (x_src / x_phys[0]))
                            elif x_src >= x_phys[-1]:
                                y_src = float(y_orig[-1])
                            else:
                                y_src = float(np.interp(x_src, x_phys, y_orig))
                            if tail_gap > 0.0:
                                y_src = min(y_src + tail_gap * (sn * sn * sn), float(y_orig[95]))
                            y_work[i] = min(y_src, float(y_orig[i]))

    c_w = c * 0.055
    h_w = h * 0.055
    d_w = s * 0.065
    fade_lift = fade * 0.015
    out = np.zeros(96, dtype=np.int64)
    prev = 0
    for i in range(96):
        u = float(y_work[i])
        v = u
        if c > 0:
            sc = v * v * (3.0 - 2.0 * v)
            v = min(max(v + (sc - v) * c_w * 1.4, 0.0), 1.0)
        elif c < 0:
            sc = v * v * (3.0 - 2.0 * v)
            omv = 1.0 - v
            toe_env = 1.0 - omv * omv * omv
            sh_keep = (1.0 - h_neg_amt) * 0.84
            v2 = v * v
            asym_env = toe_env * (1.0 - sh_keep * v2 * v2)
            v = min(max(v + (sc - v) * asym_env * c_w * 1.4, 0.0), 1.0)
        if h != 0:
            u2 = u * u
            v = min(max(v + (1.6 * u2 * u2 * (1.0 - u)) * h_w, 0.0), 1.0)
        if s != 0:
            om = 1.0 - u
            om2 = om * om
            v = min(max(v + (1.5 * om2 * om2 * u) * d_w, 0.0), 1.0)
        if fade > 0:
            v = fade_lift + v * (1.0 - fade_lift)
        q = int(min(max(round(v * 65500.0), 0), 65500))
        if i > 0 and q < prev:
            q = prev
        out[i] = q
        prev = q
    return out, x_phys


def _load_v2_baseline(zplook_path: Path, perm: list[int]) -> dict[str, dict[str, Any]]:
    if not zplook_path.exists():
        return {}
    raw = zplook_path.read_bytes()
    if len(raw) < 28 or raw[:8] != b"ZPLOOK01":
        return {}
    _ver, count, esz, _ = struct.unpack_from("<IIII", raw, 8)
    out: dict[str, dict[str, Any]] = {}
    def _s7(v: int) -> int:
        v &= 0x7F
        return v - 128 if v >= 64 else v
    for i in range(count):
        e = raw[24 + i * esz : 24 + (i + 1) * esz]
        lid = e[:32].split(b"\x00", 1)[0].decode("utf-8")
        y1 = np.array(struct.unpack_from("<96I", e, 2196), dtype=np.float64)
        ex1 = list(struct.unpack_from("<9B", e, 2589))
        pcoef = list(struct.unpack_from("<8h", e, 156))
        words = struct.unpack_from("<405I", e, 192)
        lut = np.zeros((5, 9, 9, 3), dtype=np.int32)
        for idx in range(405):
            w = words[perm[idx]]
            iy, rem = idx // 81, idx % 81
            icb, icr = rem // 9, rem % 9
            lut[iy, icb, icr] = [_s7(w >> 16), _s7(w >> 8), _s7(w)]
        out[lid] = {"y1": y1, "ex1": ex1, "pcoef": pcoef, "lut": lut}
    return out


def run_qc_and_pack(
    recipes: dict[str, dict[str, Any]],
    selected_specs: list[dict[str, Any]],
    apply_assets: bool,
    full_pack: bool,
) -> bool:
    import torch

    sys.path.insert(0, str(TOOLS_DIR))
    import pack_zplook as pz
    import train_zve10_look as trainer

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    wb_data = json.loads(WB_JSON.read_text(encoding="utf-8"))
    pts_wb = {s["name"]: s for s in wb_data["samples"]}
    sr = calib["stock_reference"]
    seg_start, seg_width, perm = sr["ec_seg_start"], sr["ec_seg_width"], sr["lut3d_perm"]
    v2_base = _load_v2_baseline(ASSETS_DEFAULT, perm)

    # 96 色卡 + 全色相高饱和测试点（用于黑白零色度与同组区分度校验）
    pal_srgb, _pal_gray = trainer._generate_sample_palette()
    pick96 = np.linspace(0, len(pal_srgb) - 1, 96, dtype=np.int64)
    test96_srgb = pal_srgb[pick96]
    # 全色相高饱和 24 点
    vivid_rows = []
    for h in np.linspace(0.0, 1.0, 24, endpoint=False):
        import colorsys as _cs
        vivid_rows.append(_cs.hsv_to_rgb(float(h), 0.95, 0.72))
    vivid_srgb = np.array(vivid_rows, dtype=np.float64)

    model = trainer.BionzLookForwardModel(calib, max_cross=127.0, matrix_mul=True, use_measured_coef_denom=True)
    x_test96 = torch.from_numpy(model.srgb_to_pre_ec_linear(test96_srgb, strip_stock_lut=True))
    x_vivid = torch.from_numpy(model.srgb_to_pre_ec_linear(vivid_srgb, strip_stock_lut=True))

    # 不同色温矩阵偏移模拟（3200K / 6500K / 8000K）
    wb_mats = {
        "3200K": torch.tensor([[1.15, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 0.78]], dtype=torch.float32),
        "6500K": torch.eye(3, dtype=torch.float32),
        "8000K": torch.tensor([[0.90, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.18]], dtype=torch.float32),
    }

    def sim_recipe(rec: dict[str, Any], x_in_t: torch.Tensor, wb_mat: torch.Tensor | None = None) -> np.ndarray:
        model.set_ec_sub1_exps(rec["ec_gamma"]["sub1_exps"])
        with torch.no_grad():
            mat_t = torch.tensor(rec["photo"]["mat3x3"], dtype=torch.float32).view(3, 3)
            if wb_mat is not None:
                mat_t = torch.matmul(mat_t, wb_mat)
            ec_t = torch.tensor(rec["ec_gamma"]["sub1_y96"], dtype=torch.float32)
            coef_t = torch.tensor(rec["photo"]["coef8"], dtype=torch.float32)
            lut_t = torch.tensor(rec["lut3d"]["grid_deltas"], dtype=torch.float32).view(5, 9, 9, 3)
            ycc_pre = model.forward_to_pre_coef8(x_in_t, mat_t, ec_t)
            rgb, _ = model.forward_from_coef8_ycc(ycc_pre, coef_t, lut_t, True, True)
            return rgb.cpu().numpy()

    sim96_by_id: dict[str, np.ndarray] = {}
    failures: list[str] = []
    md = [
        "# V3 Retrain Quality Gate Report (6 Hard Gates)",
        "",
        "| # | ID | 组 | 模式 | dE00 (m/p95) | Live | x@50 / x@90 (V2→V3) | (-9,-9,-9) Δ90/Δ50 EV | ndy[0..4] | iy3+max / iy4max | mono_C | maxΔP1 | 状态 |",
        "| :-: | :--- | :--- | :--- | :--- | :-: | :--- | :--- | :--- | :--- | :-: | :-: | :-: |",
    ]

    for idx, item in enumerate(selected_specs, start=1):
        lid = item["id"]
        if lid == "hasselblad-x2d":
            md.append(f"| {idx:02d} | `{lid}` | `{item['group']}` | `v1_migrate` | V1零损迁入 | - | - | - | - | - | - | PASS |")
            continue
        rec = recipes[lid]
        rec = recipes[lid]
        m = rec["metrics"]
        mono_mode = str(item.get("mono_mode", "color"))
        d65 = float(m["quantized_mean_delta_e00"])
        p95 = float(m["quantized_p95_delta_e00"])
        lv = float(m["live_vs_photo_mean_delta_e00"])
        pcoef = rec["photo"]["coef8"]
        lut = np.array(rec["lut3d"]["grid_deltas"], dtype=np.int32).reshape(5, 9, 9, 3)
        y1 = np.array(rec["ec_gamma"]["sub1_y96"], dtype=np.float64)
        ex1 = list(rec["ec_gamma"]["sub1_exps"])
        x_phys = _build_ec_x(seg_start, seg_width, ex1)

        ok = True
        notes: list[str] = []

        # Gate 1: 基础合规 + LiveView 一致性
        if not m.get("monotone_ok") or not m.get("hardware_bounds_ok"):
            ok = False; notes.append("bounds/mono")
        lv_lim = 1e-6 if mono_mode in ("true_mono", "tinted_mono") else 0.8
        if lv >= lv_lim + (0.0 if lv_lim > 1e-5 else 1e-6):
            ok = False; notes.append(f"live={lv:.3f}")

        # Gate 2: 默认高光健康度
        x50 = float(np.interp(32750.0, y1, x_phys))
        x90 = float(np.interp(58950.0, y1, x_phys))
        # 对压白复古风格（如 SH y_peak<0.90），按其 0.90*y_peak 计算有效高光肩部
        y_top = float(y1[95])
        if y_top < 59500.0:
            x90_eff = float(np.interp(y_top * 0.90, y1, x_phys))
        else:
            x90_eff = x90
        headroom_90 = math.log2(max(x90_eff, 1.0) / max(x50, 1.0))
        hr_min = 1.50 if lid in HIGH_CONTRAST_IDS else 1.80
        if headroom_90 < hr_min:
            ok = False; notes.append(f"hr90={headroom_90:.2f}<{hr_min:.2f}")
        if x90_eff < 1050.0:
            ok = False; notes.append(f"x90={x90_eff:.0f}<1050")

        # Gate 3: (-9,-9,-9) 高光恢复与中灰压暗护栏
        y1_nnn, _ = _apply_v3_tone_curve_py(y1, ex1, seg_start, seg_width, -9, -9, -9)
        y90_ref = (y_top * 0.90) if y_top < 59500.0 else 58950.0
        y98_ref = y_top * 0.985
        x90_nnn = float(np.interp(y90_ref, y1_nnn, x_phys))
        x98 = float(np.interp(y98_ref, y1, x_phys))
        x98_nnn = float(np.interp(y98_ref, y1_nnn, x_phys))
        x50_nnn = float(np.interp(32750.0, y1_nnn, x_phys))
        dev90 = math.log2(max(x90_nnn, 1.0) / max(x90_eff, 1.0))
        dev985 = math.log2(max(x98_nnn, 1.0) / max(x98, 1.0))
        dev50 = -math.log2(max(x50_nnn, 1.0) / max(x50, 1.0))
        d50_min = -0.58 if item["mode"] in ("scene_slog3", "scene_vlog") else -0.50
        hi_ok = (
            dev90 >= 0.80
            or (dev90 >= 0.62 and dev985 >= 0.90)
            or (x90_eff < 1200.0 and dev90 >= 0.50 and dev985 >= 0.95)
        )
        if not hi_ok:
            ok = False; notes.append(f"d90={dev90:+.2f}/d98={dev985:+.2f}EV")
        y_at_x50_nnn = float(np.interp(x50, x_phys, y1_nnn)) / 65500.0
        if dev50 < d50_min and y_at_x50_nnn < 0.435:
            ok = False; notes.append(f"d50={dev50:+.2f}EV(y50={y_at_x50_nnn:.3f})")

        # Gate 4: 3D LUT 高光与中性轴洁净度
        ndy = [int(lut[iy, 4, 4, 0]) for iy in range(5)]
        iy3_max = int(np.max(lut[3, :, :, 0]))
        iy4_max = int(np.max(lut[4, :, :, 0]))
        iy4_c3_min = int(np.min(lut[4, 3:6, 3:6, 0]))
        if any(abs(v) > 3 for v in ndy):
            ok = False; notes.append(f"ndy={ndy}")
        if iy3_max > 6:
            ok = False; notes.append(f"iy3_max={iy3_max}")
        if iy4_max > 0:
            ok = False; notes.append(f"iy4_max={iy4_max}")
        if iy4_c3_min < -8:
            ok = False; notes.append(f"iy4_c3={iy4_c3_min}")

        # Gate 5: 纯黑白物理零色度 / Tinted Mono 无彩边串色
        mono_c_str = "-"
        if mono_mode == "true_mono":
            if any(v != 0 for v in pcoef):
                ok = False; notes.append(f"mono_coef={pcoef}")
            if np.any(lut[..., 1:] != 0):
                ok = False; notes.append("mono_lut_c!=0")
            max_c = 0.0
            for _wn, wm in wb_mats.items():
                rgb_v = sim_recipe(rec, x_vivid, wb_mat=wm) * 255.0
                cb = np.abs(-0.168736 * rgb_v[:, 0] - 0.331264 * rgb_v[:, 1] + 0.5 * rgb_v[:, 2])
                cr = np.abs(0.5 * rgb_v[:, 0] - 0.418688 * rgb_v[:, 1] - 0.081312 * rgb_v[:, 2])
                max_c = max(max_c, float(np.max(cb)), float(np.max(cr)))
            mono_c_str = f"{max_c:.3f}"
            if max_c > 1e-3:
                ok = False; notes.append(f"leak_C={max_c:.2f}")
        elif mono_mode == "tinted_mono":
            if any(v != 0 for v in pcoef):
                ok = False; notes.append(f"tmono_coef={pcoef}")
            iy4_c_lim = float(item.get("tinted_mono_iy4_max_c", 0.0))
            if iy4_c_lim <= 0.0:
                if np.any(lut[4, :, :, 1:] != 0):
                    ok = False; notes.append("tmono_iy4_c!=0")
            elif np.any(np.abs(lut[4, :, :, 1:]) > int(round(iy4_c_lim))):
                ok = False; notes.append(f"tmono_iy4_c>{int(round(iy4_c_lim))}")
            # 等亮度全色相高饱和测试：检查不同色相色度标准差（无彩边串色）
            y_lum = 0.55
            eq_rgb = np.array(
                [[min(1.0, r * 0.4 + y_lum * 0.6), min(1.0, g * 0.4 + y_lum * 0.6), min(1.0, b * 0.4 + y_lum * 0.6)] for r, g, b in vivid_srgb],
                dtype=np.float64,
            )
            eq_x = torch.from_numpy(model.srgb_to_pre_ec_linear(eq_rgb, strip_stock_lut=True))
            # 同一亮度 Y=140 处测量色度一致性
            out_eq = sim_recipe(rec, eq_x)
            cb_eq = -0.168736 * out_eq[:, 0] - 0.331264 * out_eq[:, 1] + 0.5 * out_eq[:, 2]
            cr_eq = 0.5 * out_eq[:, 0] - 0.418688 * out_eq[:, 1] - 0.081312 * out_eq[:, 2]
            # 对同 Y 输入再做线性回归残差检查（仅允许随 Y 变化，不允许随输入色相变化）
            y_out = 0.299 * out_eq[:, 0] + 0.587 * out_eq[:, 1] + 0.114 * out_eq[:, 2]
            cb_res = float(np.std(cb_eq - np.polyval(np.polyfit(y_out, cb_eq, 2), y_out)))
            cr_res = float(np.std(cr_eq - np.polyval(np.polyfit(y_out, cr_eq, 2), y_out)))
            c_std = max(cb_res, cr_res)
            mono_c_str = f"std={c_std:.4f}"
            if c_std >= 0.002:
                ok = False; notes.append(f"tmono_std={c_std:.4f}")

        # Gate 6a: 多色温全 8 通道安全校验（使用真实 sampled_chroma_corr 修复旧 Bug）
        mp1_str = "-"
        if mono_mode == "color":
            d1_p1, d2_p1, ref_p1, _ = trainer.compute_p1_dyn_chroma_params(pcoef)
            if "dyn_chroma" in rec:
                dc = rec["dyn_chroma"]
                d1, d2, ref = dc["d1"], dc["d2"], dc["ref_offset"]
            else:
                d1, d2, ref = d1_p1, d2_p1, ref_p1
            c65 = trainer.eval_dyn_coef8_int(pcoef, pts_wb["6500K"]["sampled_chroma_corr"], pts_wb["6500K"]["sampled_chroma_weights"], d1, d2, ref)
            c65_p1 = trainer.eval_dyn_coef8_int(pcoef, pts_wb["6500K"]["sampled_chroma_corr"], pts_wb["6500K"]["sampled_chroma_weights"], d1_p1, d2_p1, ref_p1)
            mp1 = 0
            for _pname, pinfo in pts_wb.items():
                ck = trainer.eval_dyn_coef8_int(pcoef, pinfo["sampled_chroma_corr"], pinfo["sampled_chroma_weights"], d1, d2, ref)
                ck_p1 = trainer.eval_dyn_coef8_int(pcoef, pinfo["sampled_chroma_corr"], pinfo["sampled_chroma_weights"], d1_p1, d2_p1, ref_p1)
                for ch in range(8):
                    mp1 = max(mp1, abs((ck[ch] - c65[ch]) - (ck_p1[ch] - c65_p1[ch])))
            mp1_str = str(mp1)
            if mp1 > 20:
                ok = False; notes.append(f"mp1={mp1}")

        sim96_by_id[lid] = sim_recipe(rec, x_test96)

        # V2 对比摘要
        v2_x90_s = "-"
        if lid in v2_base:
            v2_it = v2_base[lid]
            v2_xp = _build_ec_x(seg_start, seg_width, v2_it["ex1"])
            v2_ytop = float(v2_it["y1"][95])
            v2_yref = (v2_ytop * 0.90) if v2_ytop < 59500.0 else 58950.0
            v2_x90 = float(np.interp(v2_yref, v2_it["y1"], v2_xp))
            v2_x90_s = f"{v2_x90:.0f}→"

        status = "PASS" if ok else ("FAIL:" + ",".join(notes))
        if not ok:
            failures.append(f"{lid}: {status}")
        md.append(
            f"| {idx:02d} | `{lid}` | `{item['group']}` | `{item['mode']}` | {d65:.3f}/{p95:.3f} | {lv:.3f} | "
            f"{x50:.0f} / {v2_x90_s}{x90_eff:.0f} | {dev90:+.2f} / {dev50:+.2f} | {ndy} | "
            f"{iy3_max:+d} / {iy4_max:+d} | {mono_c_str} | {mp1_str} | {status} |"
        )

    # Gate 6b: 同品牌组内任意两款区分度校验（拦截 Pentax 撞车事故）
    groups: dict[str, list[str]] = {}
    for item in selected_specs:
        groups.setdefault(item["group"], []).append(item["id"])
    md.extend(["", "## 同品牌组内区分度（96 色卡 ΔE00 最小值）"])
    for gname, lids in sorted(groups.items()):
        if len(lids) < 2 or gname == "hasselblad":
            continue
        min_de = 1e9
        min_pair = ("", "")
        for i in range(len(lids)):
            for j in range(i + 1, len(lids)):
                a = torch.from_numpy(sim96_by_id[lids[i]].astype(np.float32))
                b = torch.from_numpy(sim96_by_id[lids[j]].astype(np.float32))
                de = trainer.compute_delta_e_metrics(a, b)["de00_mean"]
                if de < min_de:
                    min_de = de
                    min_pair = (lids[i], lids[j])
        g_ok = min_de > 0.8
        if not g_ok:
            failures.append(f"group_dup[{gname}]: {min_pair[0]} vs {min_pair[1]} dE00={min_de:.3f} <= 0.8")
        md.append(f"- `{gname}` ({len(lids)} 款): 最小互差 `{min_pair[0]}` vs `{min_pair[1]}` ΔE00 = **`{min_de:.3f}`** ({'PASS' if g_ok else 'FAIL'})")

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    rep_path = OUT_DIR / ("qc_sample.md" if not full_pack else "qc_report.md")
    rep_path.write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"\nQC Report saved: {rep_path} | failures={len(failures)}", flush=True)
    for f in failures:
        print("  FAIL:", f, flush=True)

    if full_pack and apply_assets:
        if failures:
            print("SKIPPED --apply due to QC failures!", flush=True)
            return False
        # 组成 V3 68 款清单：所有品牌严格连续（富士 12 含 ACROS，徕卡 3 含 M8，哈苏 4 款不变）
        manifest_v3 = _build_manifest_v3()

        blob_v3 = pz.pack_zplook_bundle(manifest_v3, version=pz.ZPLOOK_VERSION_V2)
        ASSETS_DEFAULT.write_bytes(blob_v3)
        (OUT_DIR / "zvp_default_v3.zplook").write_bytes(blob_v3)

        v1fuji_bytes = ASSETS_V1FUJI.read_bytes()
        pz.write_builtins_header(
            default_bytes=blob_v3,
            out_h=BUILTINS_H,
            legacy_v1_bytes=v1fuji_bytes,
        )
        print(
            f"APPLIED V3: zvp_default.zplook={len(blob_v3)}B (68 looks: Fuji BAL10+PNH/NN, Hassel 4 styles), "
            f"builtins.h regenerated with V3({len(blob_v3)}B) + V1Fuji({len(v1fuji_bytes)}B)",
            flush=True,
        )

    return len(failures) == 0


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description="ZV-E10 V3 全量 67 款统一重训与 6 项硬门禁脚本")
    ap.add_argument("--sample12", action="store_true", help="仅运行代表性样本试训与 V2 对比")
    ap.add_argument("--only", nargs="*", default=None, help="仅训练指定 look_id")
    ap.add_argument("--workers", type=int, default=6, help="并发进程数（默认 6）")
    ap.add_argument("--force", action="store_true", help="强制覆盖已有 JSON")
    ap.add_argument("--pack-only", action="store_true", help="跳过训练，仅运行 QC 与可选打包")
    ap.add_argument("--apply", action="store_true", help="全量 67 款且 QC 全绿时写入 assets/ 与 include/")
    args = ap.parse_args()

    _check_source_paths()
    JSON_DIR.mkdir(parents=True, exist_ok=True)

    if args.only:
        want = set(args.only)
        selected = [it for it in SPECS_67 if it["id"] in want]
        if not selected:
            raise ValueError(f"未匹配到任何 look_id: {args.only}")
    elif args.sample12:
        want = set(SAMPLE_IDS)
        selected = [it for it in SPECS_67 if it["id"] in want]
    else:
        selected = list(SPECS_67)

    is_full = (len(selected) == len(SPECS_67))
    recipes: dict[str, dict[str, Any]] = {}

    if args.pack_only:
        sys.path.insert(0, str(TOOLS_DIR))
        import pack_zplook as pz_pack
        check_specs = _build_manifest_v3() if is_full else [_bundle_spec_for_item(it) for it in selected]
        for spec_j in check_specs:
            if "migrate_from_bundle" in spec_j:
                pz_pack.extract_bundle_entry_bytes(Path(spec_j["migrate_from_bundle"]), spec_j["id"])
                continue
            jp = Path(spec_j["json"])
            if not jp.exists():
                raise FileNotFoundError(f"缺少 JSON: {jp}")
            lid = spec_j["id"]
            if lid != "hasselblad-x2d":
                recipes[lid] = json.loads(jp.read_text(encoding="utf-8"))
    else:
        t_all = time.perf_counter()
        tasks = [(i, it, args.force) for i, it in enumerate(selected, start=1)]
        done_cnt = 0
        with concurrent.futures.ProcessPoolExecutor(max_workers=max(1, args.workers)) as ex:
            fut_map = {ex.submit(train_one_worker, t): t[1] for t in tasks}
            for fut in concurrent.futures.as_completed(fut_map):
                lid, dt, rec = fut.result()
                recipes[lid] = rec
                done_cnt += 1
                m = rec["metrics"]
                wb_m = m.get("wb_de00_by_point", {})
                s3 = f"S3={'Y' if wb_m.get('accepted') else 'P1'}(mp1={wb_m.get('max_drift_vs_p1_lsb', '-')})" if wb_m else "MONO"
                print(
                    f"[{done_cnt:02d}/{len(selected):02d}] {lid:<18} {dt:5.1f}s | "
                    f"dE00={m['quantized_mean_delta_e00']:.3f} p95={m['quantized_p95_delta_e00']:.3f} "
                    f"Live={m['live_vs_photo_mean_delta_e00']:.3f} | {s3}",
                    flush=True,
                )
        print(f"\nTrained {len(selected)} looks in {time.perf_counter() - t_all:.1f}s", flush=True)

    ok = run_qc_and_pack(recipes, selected, apply_assets=args.apply, full_pack=is_full)
    print(f"ALL_DONE ok={ok}", flush=True)
    return 0 if ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
