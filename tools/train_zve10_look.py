#!/usr/bin/env python3
"""
ZV-E10 Phase 2 净室离线色彩滤镜训练器（5 项优化完全体）。

基于实测硬件标定模型 (docs/zve10_calibrated_response.json)，通过 PyTorch 可微物理管道与
QAT/STE 量化感知训练，将外部 `.cube` 3D LUT（支持 sRGB / S-Log3 / Linear 输入域）或
成对参考图目录拟合为 ZV-E10 原生四通道参数，并导出自主单滤镜 JSON 配方 (zvp-color-look-v1)。

核心优化：
  1. 实机标定可微前向引擎 (Linear -> Q10 Matrix -> 96-knot EC sub1 -> BT.601 -> 8-Coef -> 5x9x9 3D LUT)
  2. 两阶段求解 (Stage 1 全局 Matrix+Gamma 初始化 -> Stage 2 8-Coef+3D LUT 联合精细拟合)
  3. CIELAB ΔE 感知损失 + 灰轴中性正则 + 严格单调增惩罚 + 3D LUT 三维拉普拉斯平滑 + 能量前置惩罚
  4. QAT + Straight-Through Estimator (STE) 整型量化与硬件上下界钳位感知训练
  5. 分离 photo/live 输出、0x63ED54FE 硬件字预置换及离线前后对比图生成
"""

from __future__ import annotations

import argparse
import colorsys
import json
import math
import struct
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path
from typing import Any

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F
from PIL import Image, ImageDraw

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CALIB_JSON = REPO_ROOT / "docs" / "zve10_calibrated_response.json"


# ============================================================================
# 1. 辅助函数：颜色空间、S-Log3、CIELAB、Cube 读取与采样
# ============================================================================

def ste_round_clamp(x: torch.Tensor, vmin: float, vmax: float) -> torch.Tensor:
    """量化感知 STE：前向执行严格 clamp + round，反向梯度直通。"""
    xc = torch.clamp(x, vmin, vmax)
    xq = torch.round(xc)
    return xc + (xq - xc).detach()


def ste_asr8(x: torch.Tensor) -> torch.Tensor:
    """与固件 liro/zvp_color_hook.c::zvp_asr8 完全一致的算术右移 8 位 STE。"""
    xf = x / 256.0
    xq = torch.where(x >= 0.0, torch.floor(xf), -torch.floor(((-x) + 255.0) / 256.0))
    return xf + (xq - xf).detach()


# 与 src/zvp_lut.c 严格一致的 ZV-E10 Standard 24-Coef 静态基准参数
K_ST_COEF8_6500K: tuple[int, ...] = (-30, -45, -107, 11, 95, 90, 141, 89)
K_ST_CHROMA_D1: tuple[int, ...] = (-20, 21, -33, 26, 1, -22, -5, -3)
K_ST_CHROMA_D2: tuple[int, ...] = (-34, 22, -11, -18, 20, -33, 6, -11)
K_ST_CORR_6500K: tuple[int, ...] = (-32, -32, -32, -32, 128, 128, 128, 128)
_ACR_B85_ALPH = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-:+=^!/*?`'|()[]{}@%$#"
_ACR_B85_DEC = {c: i for i, c in enumerate(_ACR_B85_ALPH)}


def dyn_asr8_int(v: int) -> int:
    return (v >> 8) if v >= 0 else -(((-v) + 255) >> 8)


def round_i32_c(v: float) -> int:
    return int(v + 0.5) if v >= 0.0 else -int(-v + 0.5)


def compute_p1_dyn_chroma_params(
    photo_coef: list[int] | tuple[int, ...],
) -> tuple[list[int], list[int], list[int], list[float]]:
    """复刻 src/zvp_lut.c::decode_slot_packet() 的 P1 分象限比例自适应缩放。"""
    ratio_diag = [
        min(max(float(photo_coef[4 + i]) / float(K_ST_COEF8_6500K[4 + i]), 0.25), 1.85)
        for i in range(4)
    ]
    r_diag_mean = sum(ratio_diag) * 0.25
    # 交叉项温漂仅跟随对角饱和度均值并保底 0.75，避免低交叉项滤镜在非 6500K 光源下温漂补偿腰斩
    r_cross = min(max(r_diag_mean, 0.75), 1.25)

    scales = [r_cross if i < 4 else ratio_diag[i - 4] for i in range(8)]
    d1 = [max(-128, min(127, round_i32_c(float(K_ST_CHROMA_D1[i]) * scales[i]))) for i in range(8)]
    d2 = [max(-128, min(127, round_i32_c(float(K_ST_CHROMA_D2[i]) * scales[i]))) for i in range(8)]
    ref = [int(K_ST_CORR_6500K[i] + dyn_asr8_int(d1[i] * 337)) for i in range(8)]
    return d1, d2, ref, scales


def eval_dyn_interp_int(
    d1: list[int] | tuple[int, ...],
    d2: list[int] | tuple[int, ...],
    weights: list[int] | tuple[int, ...],
) -> list[int]:
    r1, _w0, w1, w2, blend = (int(x) for x in weights)
    out: list[int] = []
    for i in range(8):
        a_d = dyn_asr8_int(int(d1[i]) * r1)
        b_d = dyn_asr8_int(int(d1[i]) * w2 + int(d2[i]) * w1)
        out.append(dyn_asr8_int((256 - blend) * a_d + blend * b_d))
    return out


def eval_dyn_coef8_int(
    src_coef: list[int] | tuple[int, ...],
    corr: list[int] | tuple[int, ...],
    weights: list[int] | tuple[int, ...],
    d1: list[int] | tuple[int, ...],
    d2: list[int] | tuple[int, ...],
    ref_offset: list[int] | tuple[int, ...],
) -> list[int]:
    interp = eval_dyn_interp_int(d1, d2, weights)
    out: list[int] = []
    for i in range(8):
        delta = int(corr[i]) + interp[i] - int(ref_offset[i])
        val = int(src_coef[i]) + delta
        lo = -255 if i < 4 else 0
        out.append(max(lo, min(255, val)))
    return out


def srgb_to_linear_np(u: np.ndarray) -> np.ndarray:
    u = np.clip(u, 0.0, 1.0)
    return np.where(u <= 0.04045, u / 12.92, ((u + 0.055) / 1.055) ** 2.4)


def linear_to_srgb_np(lin: np.ndarray) -> np.ndarray:
    lin = np.clip(lin, 0.0, 1.0)
    return np.where(lin <= 0.0031308, lin * 12.92, 1.055 * (lin ** (1.0 / 2.4)) - 0.055)


def rec709_linear_to_slog3_sgamut3cine_np(lin_709: np.ndarray, ev_shift: float = 0.0) -> np.ndarray:
    """Sony 官方 Rec.709(Linear) -> S-Gamut3.Cine -> S-Log3 转换（用于直接吃 S-Log3 电影 LUT）。"""
    # Rec.709(D65) -> S-Gamut3.Cine(D65) 线性色域矩阵 (官方 S-Gamut3.Cine / Rec709 CIE 基色推导)
    mat_709_to_sg3c = np.array(
        [
            [0.640693, 0.273828, 0.085479],
            [0.068808, 0.875842, 0.055350],
            [0.015678, 0.097727, 0.886595],
        ],
        dtype=np.float64,
    )
    scaled = lin_709 * (2.0 ** ev_shift)
    sg3c = np.clip(scaled @ mat_709_to_sg3c.T, 0.0, None)
    # Sony S-Log3 官方 OETF: 0.18 -> ~0.4105
    cut = 0.01125000
    low = (sg3c * (171.2102946929 - 95.0) / 0.01125000 + 95.0) / 1023.0
    high = (420.0 + np.log10((np.maximum(sg3c, cut) + 0.01) / (0.18 + 0.01)) * 261.5) / 1023.0
    return np.clip(np.where(sg3c >= cut, high, low), 0.0, 1.0)


_MAT_LIN_SRGB_TO_XYZ = np.array(
    [
        [0.4124564, 0.3575761, 0.1804375],
        [0.2126729, 0.7151522, 0.0721750],
        [0.0193339, 0.1191920, 0.9503041],
    ],
    dtype=np.float64,
)
_MAT_XYZ_TO_LIN_SRGB = np.linalg.inv(_MAT_LIN_SRGB_TO_XYZ)
_XYZ_D65_WHITE = np.array([0.95047, 1.00000, 1.08883], dtype=np.float64)


def torch_srgb_to_lab(rgb: torch.Tensor) -> torch.Tensor:
    """可微 [0, 1] sRGB -> CIELAB (D65)，用于感知色彩损失。"""
    u = torch.clamp(rgb, 0.0, 1.0)
    lin = torch.where(u <= 0.04045, u / 12.92, torch.pow((u + 0.055) / 1.055, 2.4))
    m_xyz = rgb.new_tensor(_MAT_LIN_SRGB_TO_XYZ)
    xyz = lin @ m_xyz.T
    # D65 白点归一化
    xn = xyz / xyz.new_tensor(_XYZ_D65_WHITE)
    delta = 6.0 / 29.0
    thr = delta ** 3
    f = torch.where(
        xn > thr,
        torch.pow(torch.clamp(xn, min=1e-6), 1.0 / 3.0),
        xn / (3.0 * (delta ** 2)) + (4.0 / 29.0),
    )
    L = 116.0 * f[..., 1] - 16.0
    a = 500.0 * (f[..., 0] - f[..., 1])
    b = 200.0 * (f[..., 1] - f[..., 2])
    return torch.stack([L, a, b], dim=-1)


_M_709_TO_VGAMUT = np.array(
    [
        [0.58519615, 0.32264162, 0.09216223],
        [0.07858857, 0.81962711, 0.10178432],
        [0.02279424, 0.11421702, 0.86298874],
    ],
    dtype=np.float64,
)


def rec709_linear_to_vlog_vgamut_np(lin_709: np.ndarray, ev_shift: float = 0.0) -> np.ndarray:
    """将 Rec.709 线性 RGB 转换到 Panasonic V-Gamut / V-Log ([0, 1])。"""
    lin = np.maximum(np.asarray(lin_709, dtype=np.float64), 0.0)
    if ev_shift != 0.0:
        lin = lin * (2.0 ** float(ev_shift))
    vg = np.maximum(lin @ _M_709_TO_VGAMUT.T, 0.0)
    cut = 0.01
    c = 0.241514
    b = 0.00873
    d = 0.598206
    vlog = np.where(
        vg < cut,
        5.6 * vg + 0.125,
        c * np.log10(np.maximum(vg + b, 1e-12)) + d,
    )
    return np.clip(vlog, 0.0, 1.0).astype(np.float32)


def srgb_to_lab_np(rgb01: np.ndarray) -> np.ndarray:
    """将 [0, 1] sRGB NumPy 数组转为 CIELAB (D65)。"""
    with torch.no_grad():
        return torch_srgb_to_lab(torch.as_tensor(np.clip(rgb01, 0.0, 1.0), dtype=torch.float32)).cpu().numpy()


def lab_to_srgb_np(lab: np.ndarray) -> np.ndarray:
    """将 CIELAB (D65) 转回 [0, 1] sRGB（与 torch_srgb_to_lab 严格互逆）。"""
    fy = (lab[..., 0] + 16.0) / 116.0
    fx = lab[..., 1] / 500.0 + fy
    fz = fy - lab[..., 2] / 200.0
    f = np.stack([fx, fy, fz], axis=-1)
    delta = 6.0 / 29.0
    xn = np.where(f > delta, f ** 3, 3.0 * (delta ** 2) * (f - 4.0 / 29.0))
    xyz = xn * _XYZ_D65_WHITE
    lin = np.clip(xyz @ _MAT_XYZ_TO_LIN_SRGB.T, 0.0, 1.0)
    return linear_to_srgb_np(lin)


def differentiable_de00_loss(lab_p: torch.Tensor, lab_t: torch.Tensor) -> torch.Tensor:
    """无奇异点的一阶 CIEDE2000 可微感知损失（基于目标色局部正交标架与 SL/SC/SH）。"""
    d_lab = lab_p - lab_t
    dl, da, db = d_lab[..., 0], d_lab[..., 1], d_lab[..., 2]
    with torch.no_grad():
        lt, at, bt = lab_t[..., 0], lab_t[..., 1], lab_t[..., 2]
        ct = torch.sqrt(at * at + bt * bt + 1e-8)
        ht_deg = torch.remainder(torch.atan2(bt, at) * (180.0 / math.pi), 360.0)
        deg2rad = math.pi / 180.0
        t_val = (
            1.0
            - 0.17 * torch.cos((ht_deg - 30.0) * deg2rad)
            + 0.24 * torch.cos((2.0 * ht_deg) * deg2rad)
            + 0.32 * torch.cos((3.0 * ht_deg + 6.0) * deg2rad)
            - 0.20 * torch.cos((4.0 * ht_deg - 63.0) * deg2rad)
        )
        lt50_2 = (lt - 50.0) ** 2
        s_l = 1.0 + (0.015 * lt50_2) / torch.sqrt(20.0 + lt50_2)
        s_c = 1.0 + 0.045 * ct
        s_h = 1.0 + 0.015 * ct * t_val

        inv_ct = 1.0 / ct
        ec_a, ec_b = at * inv_ct, bt * inv_ct
        eh_a, eh_b = -ec_b, ec_a
        is_chroma = ct > 1e-2

    dc_proj = torch.where(is_chroma, da * ec_a + db * ec_b, da)
    dh_proj = torch.where(is_chroma, da * eh_a + db * eh_b, db)
    de_sq = (dl / s_l) ** 2 + (dc_proj / s_c) ** 2 + (dh_proj / s_h) ** 2
    return torch.sqrt(de_sq + 1e-6)


def build_memory_color_weights(
    rgb01: np.ndarray, is_gray_np: np.ndarray, skin_boost: float = 2.0
) -> np.ndarray:
    """按 CIELAB 感知区间为中低饱和记忆色与肤色弧段施加平滑加权（HDR 延展样本保持 1.0 均衡权重）。"""
    w = np.ones(len(rgb01), dtype=np.float32)
    if skin_boost <= 0.0:
        return w
    sdr_mask = np.max(rgb01, axis=1) <= (1.0 + 1e-4)
    lab = srgb_to_lab_np(rgb01)
    L, a, b = lab[:, 0], lab[:, 1], lab[:, 2]
    C = np.hypot(a, b)
    h = np.degrees(np.arctan2(b, a))
    mid_mask = sdr_mask & (~is_gray_np) & (C >= 6.0) & (C <= 55.0)
    w[mid_mask] += 0.25 * float(skin_boost)
    skin_mask = (
        sdr_mask
        & (~is_gray_np)
        & (h >= 15.0)
        & (h <= 75.0)
        & (L >= 25.0)
        & (L <= 85.0)
        & (C >= 8.0)
        & (C <= 48.0)
    )
    w[skin_mask] += float(skin_boost)
    return w


def torch_lab_delta_e00(lab1: torch.Tensor, lab2: torch.Tensor) -> torch.Tensor:
    """标准 Sharma et al. (2005) CIEDE2000 (ΔE00) 向量化实现（k_L=k_C=k_H=1）。"""
    l1, a1, b1 = lab1[..., 0].double(), lab1[..., 1].double(), lab1[..., 2].double()
    l2, a2, b2 = lab2[..., 0].double(), lab2[..., 1].double(), lab2[..., 2].double()
    rad2deg = 180.0 / math.pi
    deg2rad = math.pi / 180.0

    c1 = torch.sqrt(a1 * a1 + b1 * b1)
    c2 = torch.sqrt(a2 * a2 + b2 * b2)
    c_bar = 0.5 * (c1 + c2)
    c_bar7 = torch.pow(c_bar, 7)
    pow25_7 = 25.0 ** 7
    g = 0.5 * (1.0 - torch.sqrt(c_bar7 / (c_bar7 + pow25_7 + 1e-30)))

    a1p = (1.0 + g) * a1
    a2p = (1.0 + g) * a2
    c1p = torch.sqrt(a1p * a1p + b1 * b1)
    c2p = torch.sqrt(a2p * a2p + b2 * b2)

    h1p = torch.remainder(torch.atan2(b1, a1p) * rad2deg, 360.0)
    h2p = torch.remainder(torch.atan2(b2, a2p) * rad2deg, 360.0)
    h1p = torch.where(c1p > 1e-12, h1p, torch.zeros_like(h1p))
    h2p = torch.where(c2p > 1e-12, h2p, torch.zeros_like(h2p))

    d_lp = l2 - l1
    d_cp = c2p - c1p

    nz = (c1p * c2p) > 1e-12
    diff_h = h2p - h1p
    dhp_nz = torch.where(
        torch.abs(diff_h) <= 180.0,
        diff_h,
        torch.where(diff_h > 180.0, diff_h - 360.0, diff_h + 360.0),
    )
    dhp = torch.where(nz, dhp_nz, torch.zeros_like(dhp_nz))
    d_hp = 2.0 * torch.sqrt(c1p * c2p + 1e-30) * torch.sin(0.5 * dhp * deg2rad)

    lp_bar = 0.5 * (l1 + l2)
    cp_bar = 0.5 * (c1p + c2p)
    hsum = h1p + h2p
    hp_nz = torch.where(
        torch.abs(diff_h) <= 180.0,
        0.5 * hsum,
        torch.where(hsum < 360.0, 0.5 * (hsum + 360.0), 0.5 * (hsum - 360.0)),
    )
    hp_bar = torch.where(nz, hp_nz, hsum)

    t = (
        1.0
        - 0.17 * torch.cos((hp_bar - 30.0) * deg2rad)
        + 0.24 * torch.cos((2.0 * hp_bar) * deg2rad)
        + 0.32 * torch.cos((3.0 * hp_bar + 6.0) * deg2rad)
        - 0.20 * torch.cos((4.0 * hp_bar - 63.0) * deg2rad)
    )
    d_theta = 30.0 * torch.exp(-(((hp_bar - 275.0) / 25.0) ** 2))
    cp_bar7 = torch.pow(cp_bar, 7)
    r_c = 2.0 * torch.sqrt(cp_bar7 / (cp_bar7 + pow25_7 + 1e-30))
    lp_diff2 = (lp_bar - 50.0) ** 2
    s_l = 1.0 + (0.015 * lp_diff2) / torch.sqrt(20.0 + lp_diff2)
    s_c = 1.0 + 0.045 * cp_bar
    s_h = 1.0 + 0.015 * cp_bar * t
    r_t = -torch.sin(2.0 * d_theta * deg2rad) * r_c

    de00_sq = (
        (d_lp / s_l) ** 2
        + (d_cp / s_c) ** 2
        + (d_hp / s_h) ** 2
        + r_t * (d_cp / s_c) * (d_hp / s_h)
    )
    return torch.sqrt(torch.clamp(de00_sq, min=0.0)).float()


def compute_delta_e_metrics(pred_01: torch.Tensor, tgt_01: torch.Tensor) -> dict[str, float]:
    """同时计算 CIELAB ΔE76 与 CIEDE2000 (ΔE00) 均值/中位数/P95 指标。"""
    lab_p = torch_srgb_to_lab(pred_01)
    lab_t = torch_srgb_to_lab(tgt_01)
    de76 = torch.sqrt(torch.sum((lab_p - lab_t) ** 2, dim=-1) + 1e-6)
    de00 = torch_lab_delta_e00(lab_p, lab_t)
    return {
        "de76_mean": float(torch.mean(de76).item()),
        "de00_mean": float(torch.mean(de00).item()),
        "de00_median": float(torch.median(de00).item()),
        "de00_p95": float(torch.quantile(de00, 0.95).item()),
    }


def torch_rgb255_to_ycbcr601(rgb255: torch.Tensor) -> torch.Tensor:
    """JPEG Full-range BT.601: RGB[0..255] -> (Y[0..255], Cb[-128..128], Cr[-128..128])."""
    r, g, b = rgb255[..., 0], rgb255[..., 1], rgb255[..., 2]
    y = 0.299 * r + 0.587 * g + 0.114 * b
    cb = -0.168736 * r - 0.331264 * g + 0.5 * b
    cr = 0.5 * r - 0.418688 * g - 0.081312 * b
    return torch.stack([y, cb, cr], dim=-1)


def torch_ycbcr601_to_rgb255(ycc: torch.Tensor) -> torch.Tensor:
    y, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    r = y + 1.402 * cr
    g = y - 0.344136 * cb - 0.714136 * cr
    b = y + 1.772 * cb
    return torch.stack([r, g, b], dim=-1)


def load_cube_lut(cube_path: Path) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """解析标准 .cube 3D LUT，返回 (table[N,N,N,3] 以 R/G/B 顺序, domain_min, domain_max, title)。"""
    size = None
    dmin = np.array([0.0, 0.0, 0.0], dtype=np.float64)
    dmax = np.array([1.0, 1.0, 1.0], dtype=np.float64)
    title = cube_path.stem
    rows: list[list[float]] = []

    for raw in cube_path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        up = line.upper()
        if up.startswith("TITLE"):
            title = line.split(None, 1)[1].strip().strip('"') if " " in line else title
            continue
        if up.startswith("LUT_3D_SIZE"):
            size = int(line.split()[1])
            continue
        if up.startswith("DOMAIN_MIN"):
            dmin = np.array([float(x) for x in line.split()[1:4]], dtype=np.float64)
            continue
        if up.startswith("DOMAIN_MAX"):
            dmax = np.array([float(x) for x in line.split()[1:4]], dtype=np.float64)
            continue
        if up.startswith(("LUT_1D_SIZE", "LUT_1D_INPUT_RANGE", "LUT_3D_INPUT_RANGE")):
            raise ValueError(f"暂不支持 1D LUT 格式: {line}")
        parts = line.split()
        if len(parts) == 3:
            rows.append([float(parts[0]), float(parts[1]), float(parts[2])])

    if size is None:
        n = round(len(rows) ** (1.0 / 3.0))
        if n ** 3 != len(rows):
            raise ValueError(f"无法推算 LUT_3D_SIZE (行数={len(rows)})")
        size = n
    if len(rows) != size ** 3:
        raise ValueError(f".cube 行数不匹配: expected {size**3}, got {len(rows)}")

    # Adobe .cube 规范：R 最内层变化（C-order 中 axis=(B, G, R)）
    arr_bgr = np.array(rows, dtype=np.float64).reshape((size, size, size, 3))
    table_rgb = np.transpose(arr_bgr, (2, 1, 0, 3)).copy()
    return table_rgb, dmin, dmax, title


def load_xmp_lut(xmp_path: Path) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """解析 Adobe Camera Raw Enhanced Look .xmp 内嵌 Base85+zlib RGBTable，返回 ProPhoto [N,N,N,3]。"""
    root = ET.fromstring(xmp_path.read_text(encoding="utf-8", errors="replace"))
    desc = root.find(".//{http://www.w3.org/1999/02/22-rdf-syntax-ns#}Description")
    if desc is None:
        raise ValueError(f"XMP 缺少 rdf:Description: {xmp_path}")
    crs_ns = "{http://ns.adobe.com/camera-raw-settings/1.0/}"
    tbl_hash = desc.attrib.get(crs_ns + "RGBTable")
    if not tbl_hash:
        raise ValueError(f"XMP 缺少 crs:RGBTable 属性: {xmp_path}")
    b85_str = desc.attrib.get(crs_ns + "Table_" + tbl_hash)
    if not b85_str:
        raise ValueError(f"XMP 缺少 crs:Table_{tbl_hash}: {xmp_path}")

    out = bytearray()
    n = len(b85_str)
    i = 0
    while i < n:
        rem = min(5, n - i)
        val = 0
        for j, ch in enumerate(b85_str[i : i + rem]):
            val += _ACR_B85_DEC[ch] * (85 ** j)
        out.extend(val.to_bytes(4 if rem == 5 else rem - 1, "little"))
        i += rem

    if len(out) < 8:
        raise ValueError(f"XMP RGBTable 字节过短: {xmp_path}")
    ulen = struct.unpack_from("<I", out, 0)[0]
    data = zlib.decompress(bytes(out[4:]))
    if len(data) != ulen or len(data) < 16:
        raise ValueError(f"XMP RGBTable 解压长度不匹配 ({len(data)} != {ulen}): {xmp_path}")

    ver, sub, dims, size = struct.unpack_from("<4I", data, 0)
    if dims != 3 or size < 2 or len(data) < 16 + (size ** 3) * 6:
        raise ValueError(f"不支持的 XMP RGBTable 头: ver={ver}, sub={sub}, dims={dims}, size={size}")

    arr_u2 = np.frombuffer(data[16 : 16 + (size ** 3) * 6], dtype="<u2").reshape((size, size, size, 3))
    g = np.ceil(np.linspace(0.0, 65535.0, size)).astype(np.int64)
    r_ij, g_ij, b_ij = np.meshgrid(g, g, g, indexing="ij")
    ident = np.stack([r_ij, g_ij, b_ij], axis=-1)
    table_rgb = ((ident + arr_u2.astype(np.int64)) & 0xFFFF) / 65535.0

    # 提取可选 Name 属性或文件名作标题
    title = xmp_path.stem
    name_li = root.find(".//{http://ns.adobe.com/camera-raw-settings/1.0/}Name//{http://www.w3.org/1999/02/22-rdf-syntax-ns#}li")
    if name_li is not None and name_li.text:
        title = name_li.text.strip()
    dmin = np.array([0.0, 0.0, 0.0], dtype=np.float64)
    dmax = np.array([1.0, 1.0, 1.0], dtype=np.float64)
    return table_rgb.astype(np.float64), dmin, dmax, title


def load_any_lut(lut_path: Path) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    if lut_path.suffix.lower() == ".xmp":
        return load_xmp_lut(lut_path)
    return load_cube_lut(lut_path)


def eval_cube_trilinear(
    rgb01: np.ndarray, table_rgb: np.ndarray, dmin: np.ndarray, dmax: np.ndarray
) -> np.ndarray:
    """对输入 Nx3 RGB 执行 .cube 三线性插值。"""
    n = table_rgb.shape[0]
    u = (rgb01 - dmin[None, :]) / np.maximum(dmax[None, :] - dmin[None, :], 1e-8)
    u = np.clip(u, 0.0, 1.0) * (n - 1)
    i0 = np.clip(np.floor(u).astype(np.int64), 0, n - 2)
    f = u - i0
    r0, g0, b0 = i0[:, 0], i0[:, 1], i0[:, 2]
    fr, fg, fb = f[:, 0:1], f[:, 1:2], f[:, 2:3]

    c000 = table_rgb[r0, g0, b0]
    c100 = table_rgb[r0 + 1, g0, b0]
    c010 = table_rgb[r0, g0 + 1, b0]
    c110 = table_rgb[r0 + 1, g0 + 1, b0]
    c001 = table_rgb[r0, g0, b0 + 1]
    c101 = table_rgb[r0 + 1, g0, b0 + 1]
    c011 = table_rgb[r0, g0 + 1, b0 + 1]
    c111 = table_rgb[r0 + 1, g0 + 1, b0 + 1]

    c00 = c000 * (1 - fr) + c100 * fr
    c10 = c010 * (1 - fr) + c110 * fr
    c01 = c001 * (1 - fr) + c101 * fr
    c11 = c011 * (1 - fr) + c111 * fr

    c0 = c00 * (1 - fg) + c10 * fg
    c1 = c01 * (1 - fg) + c11 * fg
    return np.clip(c0 * (1 - fb) + c1 * fb, 0.0, 1.0)


def _generate_sample_palette() -> tuple[np.ndarray, np.ndarray]:
    """构建标准高覆盖率 sRGB [0..1] 样片（11^3 立体网格 + 33 灰阶 + 48 色相环 + 6 肤色）。"""
    g11 = np.linspace(0.02, 0.98, 11)
    rr, gg, bb = np.meshgrid(g11, g11, g11, indexing="ij")
    grid_pts = np.stack([rr.ravel(), gg.ravel(), bb.ravel()], axis=1)
    grays = np.repeat(np.linspace(0.01, 0.98, 33)[:, None], 3, axis=1)

    hues = np.linspace(0.0, 1.0, 24, endpoint=False)
    vivid = []
    for h in hues:
        for s in (0.45, 0.85):
            vivid.append(colorsys.hsv_to_rgb(float(h), s, 0.78))
    skin = [
        (0.75, 0.54, 0.45), (0.86, 0.68, 0.58), (0.58, 0.41, 0.34),
        (0.91, 0.77, 0.66), (0.45, 0.31, 0.25), (0.72, 0.56, 0.48),
    ]
    all_src = np.vstack([grid_pts, grays, np.array(vivid), np.array(skin)])
    is_gray = np.zeros(len(all_src), dtype=bool)
    is_gray[len(grid_pts) : len(grid_pts) + len(grays)] = True
    is_gray |= np.max(np.abs(all_src - all_src.mean(axis=1, keepdims=True)), axis=1) < 1e-4
    return all_src.astype(np.float64), is_gray


def _default_hdr_headroom_ev(input_space: str, hdr_headroom_ev: float | None) -> float:
    """Log 输入空间默认激活 1.0 EV HDR 过曝补充采样；非 Log 默认 0.0。"""
    raw = (1.0 if input_space in ("slog3", "vlog") else 0.0) if hdr_headroom_ev is None else float(hdr_headroom_ev)
    return min(max(raw, 0.0), 1.0)


def _convert_hdr_linear_to_cube_input(
    lin_hdr: np.ndarray, src_ext: np.ndarray, input_space: str, ev_shift: float = 0.0
) -> np.ndarray:
    """将 HDR 线性扩展样本转换至 .cube 期望的输入空间。"""
    if input_space == "slog3":
        return rec709_linear_to_slog3_sgamut3cine_np(lin_hdr, ev_shift=ev_shift)
    if input_space == "vlog":
        return rec709_linear_to_vlog_vgamut_np(lin_hdr, ev_shift=ev_shift)
    if input_space == "linear":
        return lin_hdr
    return src_ext


def _convert_srgb_to_cube_input(
    all_src: np.ndarray, input_space: str, ev_shift: float = 0.0
) -> np.ndarray:
    """将 sRGB [0..1] 样片转换到标准 .cube LUT 期望的输入空间。"""
    if input_space == "srgb":
        return all_src
    if input_space == "linear":
        return srgb_to_linear_np(all_src)
    if input_space == "slog3":
        lin709 = srgb_to_linear_np(all_src)
        return rec709_linear_to_slog3_sgamut3cine_np(lin709, ev_shift=ev_shift)
    if input_space == "vlog":
        lin709 = srgb_to_linear_np(all_src)
        return rec709_linear_to_vlog_vgamut_np(lin709, ev_shift=ev_shift)
    raise ValueError(f"未知 input_space: {input_space}")


def linear_to_extended_srgb_np(lin: np.ndarray) -> np.ndarray:
    """无上限线性 RGB [0..inf) -> 扩展 sRGB（lin <= 1.0 与标准 sRGB 完全一致，>1.0 保留 HDR 编码）。"""
    lin_pos = np.maximum(np.asarray(lin, dtype=np.float64), 0.0)
    return np.where(lin_pos <= 0.0031308, lin_pos * 12.92, 1.055 * (lin_pos ** (1.0 / 2.4)) - 0.055)


def _generate_hdr_linear_samples(headroom_ev: float) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """构造覆盖线性场景亮度 [1.0 .. 2^headroom_ev] 的 HDR 高光补充采样（上限 1.0 EV 匹配 8192/4096 硬件上限）。"""
    eff_ev = min(max(float(headroom_ev), 0.0), 1.0)
    top_lin = 2.0 ** eff_ev
    if top_lin <= 1.0 + 1e-6:
        return np.zeros((0, 3), dtype=np.float64), np.zeros((0, 3), dtype=np.float64), np.zeros((0,), dtype=bool)

    # 32 级纯白/中性灰高光肩部采样（精准踩中第 9 段全部 16 个节点）
    neutral_lv = np.linspace(1.03, top_lin, 32, dtype=np.float64)
    lin_neutral = np.repeat(neutral_lv[:, None], 3, axis=1)

    # 48 个彩色高光采样（覆盖天空青蓝、暖阳金橙、肤色高光在不同超白余量下的肩部压缩）
    color_rows: list[list[float]] = []
    hues = np.linspace(0.0, 1.0, 12, endpoint=False)
    for pk in np.linspace(1.12, top_lin, 4, dtype=np.float64):
        for h in hues:
            r, g, b = colorsys.hsv_to_rgb(float(h), 0.35, 1.0)
            m = max(r, g, b, 1e-6)
            color_rows.append([r / m * float(pk), g / m * float(pk), b / m * float(pk)])
    lin_color = np.array(color_rows, dtype=np.float64)

    lin_hdr = np.vstack([lin_neutral, lin_color])
    src_ext = linear_to_extended_srgb_np(lin_hdr)
    is_gray_hdr = np.zeros(len(lin_hdr), dtype=bool)
    is_gray_hdr[: len(lin_neutral)] = True
    return lin_hdr, src_ext, is_gray_hdr


def build_training_samples_from_cube(
    cube_path: Path,
    input_space: str,
    ev_shift: float = 0.0,
    hdr_headroom_ev: float | None = None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """生成高覆盖率训练集 (src_srgb01, tgt_srgb01, is_gray_mask, title)。"""
    if input_space == "prophoto18":
        return build_training_samples_from_paired_cubes(
            cube_path, base_cube_path=None, input_space="prophoto18", ev_shift=ev_shift, hdr_headroom_ev=hdr_headroom_ev
        )

    table_rgb, dmin, dmax, title = load_cube_lut(cube_path)
    all_src, is_gray = _generate_sample_palette()
    lut_in = _convert_srgb_to_cube_input(all_src, input_space, ev_shift=ev_shift)
    tgt = eval_cube_trilinear(lut_in, table_rgb, dmin, dmax)

    eff_ev = _default_hdr_headroom_ev(input_space, hdr_headroom_ev)
    if eff_ev > 0.0:
        lin_hdr, src_ext, gray_hdr = _generate_hdr_linear_samples(eff_ev)
        if len(lin_hdr) > 0:
            hdr_in = _convert_hdr_linear_to_cube_input(lin_hdr, src_ext, input_space, ev_shift=ev_shift)
            tgt_hdr = eval_cube_trilinear(hdr_in, table_rgb, dmin, dmax)
            all_src = np.vstack([all_src, src_ext])
            tgt = np.vstack([tgt, tgt_hdr])
            is_gray = np.concatenate([is_gray, gray_hdr])

    return all_src.astype(np.float32), tgt.astype(np.float32), is_gray, title


# ============================================================================
# 1b. Adobe DNG Camera Profile (.dcp) 解析与 LookTable/ToneCurve 渲染
# ============================================================================

# Linear sRGB (D65) <-> Linear ProPhoto/ROMM RGB (D50) via Bradford chromatic adaptation
_MAT_LIN_SRGB_TO_PROPHOTO = np.array(
    [
        [0.529317, 0.330092, 0.140591],
        [0.098368, 0.873465, 0.028167],
        [0.016879, 0.117663, 0.865458],
    ],
    dtype=np.float64,
)
_MAT_LIN_PROPHOTO_TO_SRGB = np.linalg.inv(_MAT_LIN_SRGB_TO_PROPHOTO)


def prophoto18_to_linear_srgb_np(pp: np.ndarray) -> np.ndarray:
    """将 ProPhoto/ROMM RGB (gamma=1.8) 转换到 Linear sRGB (D65)（不裁剪，供域内判定）。"""
    u = np.clip(pp, 0.0, 1.0)
    lin_pp = np.where(u < (16.0 / 512.0), u / 16.0, np.power(u, 1.8))
    return lin_pp @ _MAT_LIN_PROPHOTO_TO_SRGB.T


def linear_srgb_to_prophoto18_np(lin_srgb: np.ndarray) -> np.ndarray:
    """将 Linear sRGB (D65) 通过 Bradford 矩阵转换并编码为 ProPhoto/ROMM RGB (gamma=1.8)。"""
    lin_pp = np.clip(np.asarray(lin_srgb, dtype=np.float64) @ _MAT_LIN_SRGB_TO_PROPHOTO.T, 0.0, 1.0)
    return np.clip(
        np.where(lin_pp < (1.0 / 512.0), 16.0 * lin_pp, np.power(lin_pp, 1.0 / 1.8)),
        0.0,
        1.0,
    )


def prophoto18_to_srgb_np(pp: np.ndarray) -> np.ndarray:
    """将 ProPhoto/ROMM RGB (gamma=1.8) 转换到裁剪后的 sRGB [0..1]。"""
    return linear_to_srgb_np(np.clip(prophoto18_to_linear_srgb_np(pp), 0.0, 1.0))


def solve_scene_linear_ev_pair(
    calib_data: dict[str, Any], anchor_lut_path: Path
) -> tuple[float, float]:
    """二分求解使 18% 灰输出 0.476 的硬件基准 ev_hw 与家族锚点 LUT 的 ev_lut。"""
    sr = calib_data["stock_reference"]
    x_stk = build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], sr["ec_sub1_exps"])
    y_stk = np.array([0.0] + list(sr["ec_sub1_y96"]), dtype=np.float64)

    lo_hw, hi_hw = -4.0, 2.0
    for _ in range(40):
        mid = 0.5 * (lo_hw + hi_hw)
        y_val = float(np.interp(0.18 * 4096.0 * (2.0 ** mid), x_stk, y_stk) / 65500.0)
        if y_val < 0.476:
            lo_hw = mid
        else:
            hi_hw = mid
    ev_hw = 0.5 * (lo_hw + hi_hw)

    anc_table, anc_min, anc_max, _ = load_any_lut(anchor_lut_path)
    gray18 = np.array([[0.18, 0.18, 0.18]], dtype=np.float64)
    lo_lut, hi_lut = -4.0, 2.0
    for _ in range(40):
        mid = 0.5 * (lo_lut + hi_lut)
        pp_in = linear_srgb_to_prophoto18_np(gray18 * (2.0 ** mid))
        pp_out = eval_cube_trilinear(pp_in, anc_table, anc_min, anc_max)
        srgb_out = prophoto18_to_srgb_np(pp_out)[0]
        lum = 0.299 * float(srgb_out[0]) + 0.587 * float(srgb_out[1]) + 0.114 * float(srgb_out[2])
        if lum < 0.476:
            lo_lut = mid
        else:
            hi_lut = mid
    ev_lut = 0.5 * (lo_lut + hi_lut)
    return ev_hw, ev_lut


@torch.no_grad()
def forward_hw_stock_srgb(x_in_np: np.ndarray, calib_data: dict[str, Any]) -> np.ndarray:
    """用硬件原厂 Stock 管线直接渲染 x_in 物理线性信号得到基准 sRGB [0..1]。"""
    model = BionzLookForwardModel(calib_data, max_cross=127.0, matrix_mul=True, use_measured_coef_denom=True)
    x_t = torch.from_numpy(np.clip(np.asarray(x_in_np, dtype=np.float32), 0.0, 8192.0))
    out, _ = model(x_t, use_coef8=True, use_lut3d=True)
    return np.clip(out.cpu().numpy(), 0.0, 1.0).astype(np.float32)


# 由真机 6500K 原厂 Standard 96 色卡 (DSC00299 ARW<->JPG) 实测拟合的 Linear sRGB -> 硬件 pre-EC 线性空间矩阵
# 严格按行归一化至 1.0000，确保灰轴恒等不变且与后级 stock_coef8 (1.4x~2.2x 饱和增益) 色域匹配
K_SRGB_TO_PRE_EC_MAT = np.array(
    [
        [0.69879, 0.11170, 0.18951],
        [0.08449, 0.81766, 0.09785],
        [0.22635, -0.03706, 0.81071],
    ],
    dtype=np.float64,
)


def soft_knee_compress_to_unit(
    lin_arr: np.ndarray, knee: float = 0.65, max_in: float = 2.25, top_out: float = 0.996
) -> np.ndarray:
    """C1 连续软膝肩部压缩：lin <= knee 严格恒等，(knee, max_in] 平滑压缩至 (knee, top_out]。"""
    x = np.maximum(np.asarray(lin_arr, dtype=np.float64), 0.0)
    if max_in <= knee + 1e-6:
        return np.clip(x, 0.0, top_out)
    span_in = float(max_in - knee)
    span_out = float(top_out - knee)
    # 选择有理函数 y = knee + span_out * (t / (t + k)) 使得 t=0 斜率=1 且 t=span_in 时 y=top_out
    # 精确 C1 匹配：使用 y = knee + span_out * (alpha * s) / (1 + (alpha - 1) * s)，s = (x - knee) / span_in
    alpha = span_in / span_out
    t = np.maximum(x - knee, 0.0)
    s = np.minimum(t / span_in, 1.0)
    comp = knee + span_out * (alpha * s) / (1.0 + (alpha - 1.0) * s)
    return np.where(x <= knee, x, comp)


def build_scene_linear_samples(
    lut_path: Path,
    anchor_lut_path: Path,
    calib_data: dict[str, Any],
    warm_lut_path: Path | None = None,
    pre_ec_matrix: np.ndarray | None = None,
    highlight_rolloff: bool = False,
    rolloff_knee: float = 0.65,
    max_lin: float = 2.23,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray | None, np.ndarray, str, float, float]:
    """场景线性 ProPhoto(1.8) 硬件直映采样：使用真机校准 pre-EC 空间矩阵，消除双倍 S 曲线与色域失配。"""
    ev_hw, ev_lut = solve_scene_linear_ev_pair(calib_data, anchor_lut_path)
    tgt_table, tmin, tmax, title = load_any_lut(lut_path)
    warm_table, wmin, wmax = (None, None, None)
    if warm_lut_path is not None:
        warm_table, wmin, wmax, _ = load_any_lut(warm_lut_path)

    # 1) 高覆盖 SDR 彩色网格 + 色相环 + 肤色（排除灰轴留给单独线性灰阶）
    pal_srgb, pal_gray = _generate_sample_palette()
    color_srgb = pal_srgb[~pal_gray]
    lin_color = np.maximum(srgb_to_linear_np(color_srgb), 0.002)

    # 补充高光区柔和记忆色/肤色扩展点与 1.0 EV 高光延伸彩色点 (峰值覆盖 1.08..max_lin)
    extra_rows: list[list[float]] = []
    hues = np.linspace(0.0, 1.0, 12, endpoint=False)
    for pk in (1.08, 1.38, 1.75, min(2.20, float(max_lin))):
        for h in hues:
            r, g, b = colorsys.hsv_to_rgb(float(h), 0.28, 1.0)
            m = max(r, g, b, 1e-6)
            extra_rows.append([max(0.002, r / m * pk), max(0.002, g / m * pk), max(0.002, b / m * pk)])
    for r_s, g_s, b_s in ((0.78, 0.56, 0.46), (0.88, 0.70, 0.60), (0.64, 0.45, 0.37)):
        base_lin = srgb_to_linear_np(np.array([r_s, g_s, b_s], dtype=np.float64))
        for mult in (0.65, 1.45, 2.10):
            v = np.maximum(base_lin * mult, 0.002)
            extra_rows.append([float(v[0]), float(v[1]), float(v[2])])
    lin_extra = np.array(extra_rows, dtype=np.float64)

    # 2) 中性灰阶覆盖 [0.002 .. max_lin]（感知幂次分布兼顾暗部与高光节点密度）
    n_gray = 80 if highlight_rolloff else 64
    u_g = np.linspace(0.002 ** (1.0 / 2.2), float(max_lin) ** (1.0 / 2.2), n_gray, dtype=np.float64)
    lin_gray = np.repeat((u_g ** 2.2)[:, None], 3, axis=1)

    lin_all = np.vstack([lin_color, lin_extra, lin_gray])
    is_gray = np.zeros(len(lin_all), dtype=bool)
    is_gray[len(lin_color) + len(lin_extra) :] = True

    # 3) 硬件前向输入：经真机校准 M_sRGB_to_preEC 转至硬件 pre-EC 线性空间（灰轴因行和=1.0 保持恒等）
    m_pre = K_SRGB_TO_PRE_EC_MAT if pre_ec_matrix is None else np.asarray(pre_ec_matrix, dtype=np.float64)
    scale_hw = 4096.0 * (2.0 ** ev_hw)
    x_in_np = np.clip((lin_all @ m_pre.T) * scale_hw, 0.0, 8192.0).astype(np.float32)
    src_srgb = forward_hw_stock_srgb(x_in_np, calib_data)

    # 4) 目标 LUT 查找：同一家族共享 Anchor LUT 的 ev_lut；开启 highlight_rolloff 时对超白做 C1 软膝压缩避免硬截断
    lin_lut_in = lin_all * (2.0 ** ev_lut)
    if highlight_rolloff:
        top_lut_in = max(float(max_lin) * (2.0 ** ev_lut), rolloff_knee + 0.25)
        lin_lut_in = soft_knee_compress_to_unit(lin_lut_in, knee=rolloff_knee, max_in=top_lut_in, top_out=0.996)
    pp18_in = linear_srgb_to_prophoto18_np(lin_lut_in)
    tgt_srgb = prophoto18_to_srgb_np(eval_cube_trilinear(pp18_in, tgt_table, tmin, tmax)).astype(np.float32)
    warm_srgb = (
        prophoto18_to_srgb_np(eval_cube_trilinear(pp18_in, warm_table, wmin, wmax)).astype(np.float32)
        if (warm_table is not None and wmin is not None and wmax is not None)
        else None
    )
    return x_in_np, src_srgb, tgt_srgb, warm_srgb, is_gray, title, ev_hw, ev_lut


def solve_hw_midgray_ev(calib_data: dict[str, Any], target_luma: float = 0.476) -> float:
    """二分求解使硬件 STOCK sub1 在 18% 灰输出 target_luma 的基准 ev_hw。"""
    sr = calib_data["stock_reference"]
    x_stk = build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], sr["ec_sub1_exps"])
    y_stk = np.array([0.0] + list(sr["ec_sub1_y96"]), dtype=np.float64)
    lo_hw, hi_hw = -4.0, 2.0
    for _ in range(40):
        mid = 0.5 * (lo_hw + hi_hw)
        y_val = float(np.interp(0.18 * 4096.0 * (2.0 ** mid), x_stk, y_stk) / 65500.0)
        if y_val < target_luma:
            lo_hw = mid
        else:
            hi_hw = mid
    return 0.5 * (lo_hw + hi_hw)


def build_scene_linear_log_samples(
    cube_path: Path,
    log_space: str,
    calib_data: dict[str, Any],
    ev_shift: float = 0.0,
    max_lin: float = 4.5,
    pre_ec_matrix: np.ndarray | None = None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, str, float]:
    """Scene-Linear Log 直映采样器（统一服务 S-Log3 / V-Log 电影 LUT，彻底消除 +1.23 EV 输入扭曲）。"""
    if log_space not in ("slog3", "vlog"):
        raise ValueError(f"不支持的 log_space: {log_space}")

    ev_hw = solve_hw_midgray_ev(calib_data, target_luma=0.476)
    tgt_table, tmin, tmax, title = load_cube_lut(cube_path)

    pal_srgb, pal_gray = _generate_sample_palette()
    color_srgb = pal_srgb[~pal_gray]
    lin_color = np.maximum(srgb_to_linear_np(color_srgb), 0.0015)

    # 高光延伸彩色样本（覆盖 x ∈ [2000..8192] 全高光肩部）
    extra_rows: list[list[float]] = []
    hues = np.linspace(0.0, 1.0, 12, endpoint=False)
    for pk in (1.08, 1.45, 2.00, 2.80, 3.60, min(4.40, float(max_lin))):
        for h in hues:
            r, g, b = colorsys.hsv_to_rgb(float(h), 0.32, 1.0)
            m = max(r, g, b, 1e-6)
            extra_rows.append([max(0.0015, r / m * pk), max(0.0015, g / m * pk), max(0.0015, b / m * pk)])
    for r_s, g_s, b_s in ((0.78, 0.56, 0.46), (0.88, 0.70, 0.60), (0.64, 0.45, 0.37)):
        base_lin = srgb_to_linear_np(np.array([r_s, g_s, b_s], dtype=np.float64))
        for mult in (0.60, 1.45, 2.40, 3.60):
            v = np.maximum(base_lin * mult, 0.0015)
            extra_rows.append([float(v[0]), float(v[1]), float(v[2])])
    lin_extra = np.array(extra_rows, dtype=np.float64)

    # 80 级幂次分布灰阶 + 16 级极暗部加密（精确捕捉胶片抬黑 Fade）
    u_g = np.linspace(0.0015 ** (1.0 / 2.2), float(max_lin) ** (1.0 / 2.2), 64, dtype=np.float64)
    g_dark = np.linspace(0.0005, 0.04, 16, dtype=np.float64)
    lin_gray = np.vstack([
        np.repeat(g_dark[:, None], 3, axis=1),
        np.repeat((u_g ** 2.2)[:, None], 3, axis=1),
    ])

    lin_all = np.vstack([lin_color, lin_extra, lin_gray])
    is_gray = np.zeros(len(lin_all), dtype=bool)
    is_gray[len(lin_color) + len(lin_extra) :] = True

    m_pre = K_SRGB_TO_PRE_EC_MAT if pre_ec_matrix is None else np.asarray(pre_ec_matrix, dtype=np.float64)
    scale_hw = 4096.0 * (2.0 ** ev_hw)
    x_in_np = np.clip((lin_all @ m_pre.T) * scale_hw, 0.0, 8192.0).astype(np.float32)
    src_srgb = forward_hw_stock_srgb(x_in_np, calib_data)

    if log_space == "slog3":
        log_in = rec709_linear_to_slog3_sgamut3cine_np(lin_all, ev_shift=ev_shift)
    else:
        log_in = rec709_linear_to_vlog_vgamut_np(lin_all, ev_shift=ev_shift)
    tgt_srgb = eval_cube_trilinear(log_in, tgt_table, tmin, tmax).astype(np.float32)
    return x_in_np, src_srgb, tgt_srgb, is_gray, title, ev_hw


def _sample_paired_lut_tables(
    tgt_table: np.ndarray,
    tmin: np.ndarray,
    tmax: np.ndarray,
    title: str,
    base_cube_path: Path | None,
    input_space: str = "prophoto18",
    ev_shift: float = 0.0,
    max_samples: int = 1200,
    hdr_headroom_ev: float | None = None,
    warm_table: np.ndarray | None = None,
    wmin: np.ndarray | None = None,
    wmax: np.ndarray | None = None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray | None, np.ndarray, str]:
    """公共采样核心：支持单目标或 (Daylight + Warm) 双目标，保证一一对应样本格点。"""
    if input_space != "prophoto18":
        all_src, is_gray = _generate_sample_palette()
        lut_in = _convert_srgb_to_cube_input(all_src, input_space, ev_shift=ev_shift)
        if base_cube_path is not None:
            base_table, bmin, bmax, _ = load_any_lut(base_cube_path)
            src_out = eval_cube_trilinear(lut_in, base_table, bmin, bmax)
        else:
            src_out = all_src
        tgt_out = eval_cube_trilinear(lut_in, tgt_table, tmin, tmax)
        warm_out = (
            eval_cube_trilinear(lut_in, warm_table, wmin, wmax)
            if (warm_table is not None and wmin is not None and wmax is not None)
            else None
        )
        eff_ev = _default_hdr_headroom_ev(input_space, hdr_headroom_ev)
        if eff_ev > 0.0 and base_cube_path is None:
            lin_hdr, src_ext, gray_hdr = _generate_hdr_linear_samples(eff_ev)
            if len(lin_hdr) > 0:
                hdr_in = _convert_hdr_linear_to_cube_input(lin_hdr, src_ext, input_space, ev_shift=ev_shift)
                tgt_hdr = eval_cube_trilinear(hdr_in, tgt_table, tmin, tmax)
                src_out = np.vstack([src_out, src_ext])
                tgt_out = np.vstack([tgt_out, tgt_hdr])
                if warm_out is not None and warm_table is not None and wmin is not None and wmax is not None:
                    warm_hdr = eval_cube_trilinear(hdr_in, warm_table, wmin, wmax)
                    warm_out = np.vstack([warm_out, warm_hdr])
                is_gray = np.concatenate([is_gray, gray_hdr])
        return (
            src_out.astype(np.float32),
            tgt_out.astype(np.float32),
            (warm_out.astype(np.float32) if warm_out is not None else None),
            is_gray,
            title,
        )

    # ProPhoto(1.8) 工作空间：全网格直接筛选严格落在 sRGB [0.002, 0.995] 内的有效点，避免广色域截断
    n0, n1, n2, _ = tgt_table.shape
    g0 = np.linspace(float(tmin[0]), float(tmax[0]), n0)
    g1 = np.linspace(float(tmin[1]), float(tmax[1]), n1)
    g2 = np.linspace(float(tmin[2]), float(tmax[2]), n2)
    rr, gg, bb = np.meshgrid(g0, g1, g2, indexing="ij")
    grid_pts = np.stack([rr.ravel(), gg.ravel(), bb.ravel()], axis=1)

    if base_cube_path is not None:
        base_table, bmin, bmax, _ = load_any_lut(base_cube_path)
        if (
            base_table.shape == tgt_table.shape
            and np.allclose(bmin, tmin)
            and np.allclose(bmax, tmax)
        ):
            base_pp = base_table.reshape(-1, 3)
        else:
            base_pp = eval_cube_trilinear(grid_pts, base_table, bmin, bmax)
    else:
        base_pp = grid_pts
    tgt_pp = tgt_table.reshape(-1, 3)
    if warm_table is not None and wmin is not None and wmax is not None:
        if warm_table.shape == tgt_table.shape and np.allclose(wmin, tmin) and np.allclose(wmax, tmax):
            warm_pp = warm_table.reshape(-1, 3)
        else:
            warm_pp = eval_cube_trilinear(grid_pts, warm_table, wmin, wmax)
    else:
        warm_pp = None

    src_lin = prophoto18_to_linear_srgb_np(base_pp)
    src_srgb = linear_to_srgb_np(np.clip(src_lin, 0.0, 1.0))
    in_gamut = (
        np.all((src_lin >= 0.0) & (src_lin <= 1.0), axis=-1)
        & np.all((src_srgb >= 0.002) & (src_srgb <= 0.995), axis=-1)
    )
    src_valid = src_srgb[in_gamut]
    tgt_valid = prophoto18_to_srgb_np(tgt_pp[in_gamut])
    warm_valid = prophoto18_to_srgb_np(warm_pp[in_gamut]) if warm_pp is not None else None
    if len(src_valid) == 0:
        raise ValueError(f"配对 ProPhoto18 LUT 在 sRGB 域内无有效采样点: {title}")

    if len(src_valid) > max_samples:
        pick = np.linspace(0, len(src_valid) - 1, max_samples, dtype=np.int64)
        src_color = src_valid[pick]
        tgt_color = tgt_valid[pick]
        warm_color = warm_valid[pick] if warm_valid is not None else None
    else:
        src_color = src_valid
        tgt_color = tgt_valid
        warm_color = warm_valid

    # 补充 64 级主对角线中性灰样本，确保灰轴阶调与色度偏差约束稳定生效
    diag_u = np.linspace(
        max(0.02, float(np.max(tmin))), min(0.98, float(np.min(tmax))), 64
    )
    gray_in = np.repeat(diag_u[:, None], 3, axis=1)
    if base_cube_path is not None:
        gray_base_pp = eval_cube_trilinear(gray_in, base_table, bmin, bmax)
    else:
        gray_base_pp = gray_in
    gray_tgt_pp = eval_cube_trilinear(gray_in, tgt_table, tmin, tmax)
    src_gray = prophoto18_to_srgb_np(gray_base_pp)
    tgt_gray = prophoto18_to_srgb_np(gray_tgt_pp)

    all_src = np.vstack([src_color, src_gray])
    all_tgt = np.vstack([tgt_color, tgt_gray])
    if warm_color is not None and warm_table is not None and wmin is not None and wmax is not None:
        gray_warm_pp = eval_cube_trilinear(gray_in, warm_table, wmin, wmax)
        warm_gray = prophoto18_to_srgb_np(gray_warm_pp)
        all_warm = np.vstack([warm_color, warm_gray]).astype(np.float32)
    else:
        all_warm = None

    is_gray = np.zeros(len(all_src), dtype=bool)
    is_gray[len(src_color) :] = True
    return all_src.astype(np.float32), all_tgt.astype(np.float32), all_warm, is_gray, title


def build_training_samples_from_paired_cubes(
    cube_path: Path,
    base_cube_path: Path | None,
    input_space: str = "prophoto18",
    ev_shift: float = 0.0,
    max_samples: int = 1200,
    hdr_headroom_ev: float | None = None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """从成对基准/目标 LUT 提取 sRGB [0..1] 训练集，支持 .cube/.xmp 与 ProPhoto(1.8) 域内格点筛采样。"""
    tgt_table, tmin, tmax, title = load_any_lut(cube_path)
    src, tgt, _warm, is_gray, out_title = _sample_paired_lut_tables(
        tgt_table,
        tmin,
        tmax,
        title,
        base_cube_path=base_cube_path,
        input_space=input_space,
        ev_shift=ev_shift,
        max_samples=max_samples,
        hdr_headroom_ev=hdr_headroom_ev,
    )
    return src, tgt, is_gray, out_title


def build_warm_day_samples(
    lut_path: Path,
    warm_lut_path: Path | None,
    base_lut_path: Path | None = None,
    input_space: str = "prophoto18",
    ev_shift: float = 0.0,
    max_samples: int = 1200,
    hdr_headroom_ev: float | None = None,
) -> tuple[np.ndarray, np.ndarray, np.ndarray | None, np.ndarray, str]:
    """统一构建主目标与可选 Warm 目标的对齐采样集合（支持 .cube 与 .xmp）。"""
    tgt_table, tmin, tmax, title = load_any_lut(lut_path)
    warm_table, wmin, wmax = (None, None, None)
    if warm_lut_path is not None:
        warm_table, wmin, wmax, _ = load_any_lut(warm_lut_path)
    return _sample_paired_lut_tables(
        tgt_table,
        tmin,
        tmax,
        title,
        base_cube_path=base_lut_path,
        input_space=input_space,
        ev_shift=ev_shift,
        max_samples=max_samples,
        hdr_headroom_ev=hdr_headroom_ev,
        warm_table=warm_table,
        wmin=wmin,
        wmax=wmax,
    )


def _rgb_to_hsv_np(rgb: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """向量化 RGB [0..1] -> (H_deg [0..360), S [0..1], V [0..1])."""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    cmax = np.maximum(np.maximum(r, g), b)
    cmin = np.minimum(np.minimum(r, g), b)
    delta = cmax - cmin

    h = np.zeros_like(cmax)
    nz = delta > 1e-8
    mr = nz & (cmax == r)
    mg = nz & (cmax == g) & (~mr)
    mb = nz & (~mr) & (~mg)
    h[mr] = 60.0 * (((g[mr] - b[mr]) / delta[mr]) % 6.0)
    h[mg] = 60.0 * (((b[mg] - r[mg]) / delta[mg]) + 2.0)
    h[mb] = 60.0 * (((r[mb] - g[mb]) / delta[mb]) + 4.0)
    h = h % 360.0

    s = np.where(cmax > 1e-8, delta / np.maximum(cmax, 1e-8), 0.0)
    return h, s, cmax


def _hsv_to_rgb_np(h_deg: np.ndarray, s: np.ndarray, v: np.ndarray) -> np.ndarray:
    h = (h_deg % 360.0) / 60.0
    i = np.floor(h).astype(np.int64) % 6
    f = h - np.floor(h)
    p = v * (1.0 - s)
    q = v * (1.0 - f * s)
    t = v * (1.0 - (1.0 - f) * s)
    out = np.zeros(h.shape + (3,), dtype=np.float64)
    for k, (rc, gc, bc) in enumerate(
        [(v, t, p), (q, v, p), (p, v, t), (p, q, v), (t, p, v), (v, p, q)]
    ):
        m = i == k
        out[m, 0], out[m, 1], out[m, 2] = rc[m], gc[m], bc[m]
    return out


_PRO_TO_XYZ_D50 = np.array(
    [
        [0.7976749, 0.1351917, 0.0313534],
        [0.2880402, 0.7118741, 0.0000857],
        [0.0,       0.0,       0.8252100],
    ],
    dtype=np.float64,
)
_XYZ_D50_TO_PRO = np.linalg.inv(_PRO_TO_XYZ_D50)
_BRADFORD_D65_TO_D50 = np.array(
    [
        [1.0478112, 0.0228866, -0.0501270],
        [0.0295424, 0.9904844, -0.0170491],
        [-0.0092345, 0.0150436, 0.7521316],
    ],
    dtype=np.float64,
)
_BRADFORD_D50_TO_D65 = np.linalg.inv(_BRADFORD_D65_TO_D50)
_D65_WHITE_XYZ = np.array([0.95047, 1.00000, 1.08883], dtype=np.float64)


def parse_dcp_profile(dcp_path: Path) -> dict[str, Any]:
    """解析标准 Adobe .dcp TIFF IFD，提取 ProfileName、ColorMatrix/ForwardMatrix、LookTable、HueSatMap 与 ToneCurve。"""
    data = dcp_path.read_bytes()
    endian = "<" if data[:2] == b"II" else ">"
    _magic, ifd_off = struct.unpack_from(endian + "HI", data, 2)
    cnt = struct.unpack_from(endian + "H", data, ifd_off)[0]
    type_sizes = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 6: 1, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8}

    tags: dict[int, tuple[int, int, bytes]] = {}
    for i in range(cnt):
        eoff = ifd_off + 2 + i * 12
        tag, typ, nval, vo = struct.unpack_from(endian + "HHII", data, eoff)
        sz = type_sizes.get(typ, 1) * nval
        raw = data[eoff + 8 : eoff + 12] if sz <= 4 else data[vo : vo + sz]
        tags[tag] = (typ, nval, raw)

    def read_floats(t: int) -> np.ndarray | None:
        if t not in tags:
            return None
        _tp, nv, raw = tags[t]
        return np.array(struct.unpack_from(endian + f"{nv}f", raw, 0), dtype=np.float64)

    def read_u32s(t: int) -> tuple[int, ...] | None:
        if t not in tags:
            return None
        _tp, nv, raw = tags[t]
        return struct.unpack_from(endian + f"{nv}I", raw, 0)

    def read_u16(t: int) -> int | None:
        if t not in tags:
            return None
        _tp, _nv, raw = tags[t]
        return int(struct.unpack_from(endian + "H", raw, 0)[0])

    def read_srational_mat3(t: int) -> np.ndarray | None:
        if t not in tags:
            return None
        _tp, nv, raw = tags[t]
        if nv != 9:
            return None
        rats = struct.unpack_from(endian + "18i", raw, 0)
        vals = [rats[2 * k] / rats[2 * k + 1] if rats[2 * k + 1] != 0 else 0.0 for k in range(9)]
        return np.array(vals, dtype=np.float64).reshape((3, 3))

    name = dcp_path.stem
    if 50936 in tags:
        name = tags[50936][2].rstrip(b"\x00").decode("utf-8", errors="replace")

    look_dims = read_u32s(50981)
    look_raw = read_floats(50982)
    look_table = None
    if look_dims is not None and look_raw is not None:
        hd, sd, vd = look_dims
        # DNG Spec: (Val, Hue, Sat, 3)
        look_table = look_raw.reshape((vd, hd, sd, 3))

    hs_dims = read_u32s(50937)
    hs_raw = read_floats(50938)
    hs_raw2 = read_floats(50939)
    hs_table = None
    hs_table2 = None
    if hs_dims is not None and hs_raw is not None:
        hd, sd, vd = hs_dims
        hs_table = hs_raw.reshape((vd, hd, sd, 3))
        if hs_raw2 is not None and len(hs_raw2) == vd * hd * sd * 3:
            hs_table2 = hs_raw2.reshape((vd, hd, sd, 3))

    tone_raw = read_floats(50940)
    tone_curve = tone_raw.reshape((-1, 2)) if tone_raw is not None else None

    hs_enc = (read_u32s(51107) or (0,))[0]
    look_enc = (read_u32s(51108) or (0,))[0]
    exp_offset = 0.0
    if 51109 in tags:
        num, den = struct.unpack_from(endian + "2i", tags[51109][2], 0)
        if den != 0:
            exp_offset = num / den

    return {
        "name": name,
        "look_table": look_table,
        "look_encoding": int(look_enc),
        "hue_sat_table": hs_table,
        "hue_sat_table2": hs_table2,
        "hue_sat_encoding": int(hs_enc),
        "tone_curve": tone_curve,
        "baseline_exposure_offset": float(exp_offset),
        "color_matrix1": read_srational_mat3(50721),
        "color_matrix2": read_srational_mat3(50722),
        "forward_matrix1": read_srational_mat3(50964),
        "forward_matrix2": read_srational_mat3(50965),
        "calib_illum1": read_u16(50778),
        "calib_illum2": read_u16(50779),
    }


def _eval_dng_hsv_table(rgb01: np.ndarray, table_vhsc: np.ndarray) -> np.ndarray:
    """对 RGB [0..1] 按 DNG Spec (Val, Hue, Sat, 3) 执行三线性 HSV 查找。"""
    vd, hd, sd, _ = table_vhsc.shape
    h, s, v = _rgb_to_hsv_np(rgb01)

    fh = (h / 360.0) * hd
    ih0 = np.floor(fh).astype(np.int64) % hd
    ih1 = (ih0 + 1) % hd
    th = fh - np.floor(fh)

    fs = np.clip(s, 0.0, 1.0) * (sd - 1)
    is0 = np.clip(np.floor(fs).astype(np.int64), 0, max(0, sd - 2))
    is1 = np.minimum(is0 + 1, sd - 1)
    ts = fs - is0

    if vd > 1:
        fv = np.clip(v, 0.0, 1.0) * (vd - 1)
        iv0 = np.clip(np.floor(fv).astype(np.int64), 0, vd - 2)
        iv1 = np.minimum(iv0 + 1, vd - 1)
        tv = fv - iv0
    else:
        iv0 = np.zeros_like(ih0)
        iv1 = iv0
        tv = np.zeros_like(th)

    # 三线性 8 角点插值
    def g(vi, hi, si):
        return table_vhsc[vi, hi, si]

    c00 = g(iv0, ih0, is0) * (1 - ts[:, None]) + g(iv0, ih0, is1) * ts[:, None]
    c01 = g(iv0, ih1, is0) * (1 - ts[:, None]) + g(iv0, ih1, is1) * ts[:, None]
    c10 = g(iv1, ih0, is0) * (1 - ts[:, None]) + g(iv1, ih0, is1) * ts[:, None]
    c11 = g(iv1, ih1, is0) * (1 - ts[:, None]) + g(iv1, ih1, is1) * ts[:, None]

    c0 = c00 * (1 - th[:, None]) + c01 * th[:, None]
    c1 = c10 * (1 - th[:, None]) + c11 * th[:, None]
    dhsv = c0 * (1 - tv[:, None]) + c1 * tv[:, None]

    h_out = (h + dhsv[:, 0]) % 360.0
    s_out = np.clip(s * dhsv[:, 1], 0.0, 1.0)
    v_out = np.clip(v * dhsv[:, 2], 0.0, 1.0)
    return _hsv_to_rgb_np(h_out, s_out, v_out)


def _apply_dng_rgb_tone_curve(rgb_srgb01: np.ndarray, tc: np.ndarray) -> np.ndarray:
    """Adobe Camera Raw / DNG Spec 通道排序保色度 1D ToneCurve 应用。"""
    tx, ty = tc[:, 0], tc[:, 1]
    u = np.clip(rgb_srgb01, 0.0, 1.0)
    order = np.argsort(u, axis=-1)
    sorted_u = np.take_along_axis(u, order, axis=-1)
    s0, s1, s2 = sorted_u[:, 0], sorted_u[:, 1], sorted_u[:, 2]

    t0 = np.interp(s0, tx, ty)
    t2 = np.interp(s2, tx, ty)
    denom = s2 - s0
    t1 = np.where(denom > 1e-7, t0 + (t2 - t0) * ((s1 - s0) / np.maximum(denom, 1e-7)), t0)

    mapped_sorted = np.stack([t0, t1, t2], axis=-1)
    out = np.empty_like(u)
    np.put_along_axis(out, order, mapped_sorted, axis=-1)
    return np.clip(out, 0.0, 1.0)


def compute_dcp_style_matrix_prophoto(dcp: dict[str, Any]) -> np.ndarray | None:
    """提取 DCP ForwardMatrix 相对 D65 ColorMatrix 的风格色彩矩阵（仅在 FM != ProPhoto 标准阵时生效）。"""
    cm = dcp.get("color_matrix2") if dcp.get("color_matrix2") is not None else dcp.get("color_matrix1")
    fm = dcp.get("forward_matrix2") if dcp.get("forward_matrix2") is not None else dcp.get("forward_matrix1")
    if cm is None or fm is None:
        return None
    if float(np.max(np.abs(fm - _PRO_TO_XYZ_D50))) <= 1e-3:
        return None
    cam_w = cm @ _D65_WHITE_XYZ
    if not np.all(np.abs(cam_w) > 1e-5):
        return None
    m_d50 = fm @ np.diag(1.0 / cam_w) @ cm @ _BRADFORD_D50_TO_D65
    return _XYZ_D50_TO_PRO @ m_d50 @ _PRO_TO_XYZ_D50


def render_dcp_srgb(
    prophoto_lin01: np.ndarray,
    dcp: dict[str, Any],
    ev_adj: float = 0.0,
    use_forward_matrix: bool = True,
    soft_overrange: bool = False,
) -> np.ndarray:
    """在 Linear ProPhoto 场景下应用单个 DCP Profile（含可选 ForwardMatrix 与超白软膝）并转回 sRGB [0..1]。"""
    pp_raw = np.maximum(prophoto_lin01 * (2.0 ** ev_adj), 0.0)
    if soft_overrange and float(np.max(pp_raw)) > 1.0:
        max_v = max(float(np.max(pp_raw)), 1.25)
        pp = soft_knee_compress_to_unit(pp_raw, knee=0.58, max_in=max_v, top_out=0.998)
    else:
        pp = np.clip(pp_raw, 0.0, 1.0)

    if use_forward_matrix:
        m_style = compute_dcp_style_matrix_prophoto(dcp)
        if m_style is not None:
            pp = np.clip(pp @ m_style.T, 0.0, 1.0)

    hs_table = dcp.get("hue_sat_table2") if dcp.get("hue_sat_table2") is not None else dcp.get("hue_sat_table")
    if hs_table is not None:
        if int(dcp.get("hue_sat_encoding", 0)) == 1:
            pp_enc = linear_to_srgb_np(pp)
            pp_enc = _eval_dng_hsv_table(pp_enc, hs_table)
            pp = srgb_to_linear_np(pp_enc)
        else:
            pp = _eval_dng_hsv_table(pp, hs_table)

    if dcp["look_table"] is not None:
        if dcp["look_encoding"] == 1:
            pp_enc = linear_to_srgb_np(pp)
            pp_enc = _eval_dng_hsv_table(pp_enc, dcp["look_table"])
            pp = srgb_to_linear_np(pp_enc)
        else:
            pp = _eval_dng_hsv_table(pp, dcp["look_table"])

    if dcp["tone_curve"] is not None:
        # DNG Spec: ProfileToneCurve 接收线性 ProPhoto 输入，直接输出 Gamma/显示编码域 [0..1]
        pp_enc = _apply_dng_rgb_tone_curve(pp, dcp["tone_curve"])
        pp = srgb_to_linear_np(pp_enc)

    lin_srgb = np.clip(pp @ _MAT_LIN_PROPHOTO_TO_SRGB.T, 0.0, 1.0)
    return np.clip(linear_to_srgb_np(lin_srgb), 0.0, 1.0)


def _solve_dcp_midtone_ev(
    base_dcp: dict[str, Any], target_dcp: dict[str, Any], base_ev: float = 0.0, use_forward_matrix: bool = True
) -> float:
    """二分求解使 target_dcp 与 base_dcp 在 18% 中灰亮度一致的 EV 补偿值。"""
    g18 = np.array([[0.46, 0.46, 0.46]], dtype=np.float64)
    pp18 = srgb_to_linear_np(g18) @ _MAT_LIN_SRGB_TO_PROPHOTO.T
    y_base = float(render_dcp_srgb(pp18, base_dcp, ev_adj=base_ev, use_forward_matrix=use_forward_matrix)[0, 1])
    lo, hi = -2.5, 2.5
    for _ in range(32):
        mid = 0.5 * (lo + hi)
        ym = float(render_dcp_srgb(pp18, target_dcp, ev_adj=mid, use_forward_matrix=use_forward_matrix)[0, 1])
        if ym > y_base:
            hi = mid
        else:
            lo = mid
    return 0.5 * (lo + hi)


def build_training_samples_from_dcp(
    dcp_path: Path,
    base_dcp_path: Path | None = None,
    match_exposure: bool = True,
    hdr_headroom_ev: float = 0.0,
    scene_linear_mode: bool = False,
    use_forward_matrix: bool = True,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """从 Adobe .dcp 构建 ZV-E10 训练样片；若提供 base_dcp（如 Standard），提取相对纯风格迁移。"""
    target_dcp = parse_dcp_profile(dcp_path)
    all_src, is_gray = _generate_sample_palette()

    # 追加内圈宽容度密集采样 (0.14..0.86)，确保中饱和红/黄/绿/青/蓝/品全色域充足覆盖
    g_inner = np.linspace(0.14, 0.86, 11)
    rr, gg, bb = np.meshgrid(g_inner, g_inner, g_inner, indexing="ij")
    inner_pts = np.stack([rr.ravel(), gg.ravel(), bb.ravel()], axis=1)
    inner_gray = np.max(np.abs(inner_pts - inner_pts.mean(axis=1, keepdims=True)), axis=1) < 1e-4
    all_src = np.vstack([all_src, inner_pts])
    is_gray = np.concatenate([is_gray, inner_gray])

    # 将样片转至中性 Linear ProPhoto 场景
    lin_srgb = srgb_to_linear_np(all_src)
    pp_scene = np.clip(lin_srgb @ _MAT_LIN_SRGB_TO_PROPHOTO.T, 0.0, 1.0)

    ev_delta = 0.0
    if base_dcp_path is not None:
        base_dcp = parse_dcp_profile(base_dcp_path)
        if scene_linear_mode:
            # 场景线性全高光模式：保留 [0.002..2.23] 完整灰阶与柔和低饱和高光色彩，并过滤非灰阶硬截断垃圾点
            lin_hi_rows: list[list[float]] = []
            for pk in (1.02, 1.25, 1.55):
                for h in np.linspace(0.0, 1.0, 12, endpoint=False):
                    r, g, b = colorsys.hsv_to_rgb(float(h), 0.16, 1.0)
                    m = max(r, g, b, 1e-6)
                    lin_hi_rows.append([r / m * pk, g / m * pk, b / m * pk])
            lin_hi = np.array(lin_hi_rows, dtype=np.float64)
            u_g = np.linspace(0.002 ** (1.0 / 2.2), 2.23 ** (1.0 / 2.2), 80, dtype=np.float64)
            lin_g = np.repeat((u_g ** 2.2)[:, None], 3, axis=1)

            non_gray_lin = np.maximum(lin_srgb[~is_gray], 0.002)
            lin_all = np.vstack([non_gray_lin, lin_hi, lin_g])
            is_gray_out = np.zeros(len(lin_all), dtype=bool)
            is_gray_out[len(non_gray_lin) + len(lin_hi) :] = True
            pp_all = np.maximum(lin_all @ _MAT_LIN_SRGB_TO_PROPHOTO.T, 0.0)

            base_ev = 0.0 if match_exposure else float(base_dcp["baseline_exposure_offset"])
            if match_exposure:
                target_ev = _solve_dcp_midtone_ev(base_dcp, target_dcp, base_ev=base_ev, use_forward_matrix=use_forward_matrix)
            else:
                target_ev = float(target_dcp["baseline_exposure_offset"])
            src_srgb = render_dcp_srgb(pp_all, base_dcp, ev_adj=base_ev, use_forward_matrix=use_forward_matrix, soft_overrange=True)
            tgt_srgb = render_dcp_srgb(pp_all, target_dcp, ev_adj=target_ev, use_forward_matrix=use_forward_matrix, soft_overrange=True)

            sat_clipped = (~is_gray_out) & (
                (np.min(src_srgb, axis=1) <= 0.002) | (np.max(src_srgb, axis=1) >= 0.996)
            )
            keep = is_gray_out | (~sat_clipped)
            if np.sum(keep) >= 400:
                src_srgb = src_srgb[keep]
                tgt_srgb = tgt_srgb[keep]
                is_gray_out = is_gray_out[keep]
            return src_srgb.astype(np.float32), tgt_srgb.astype(np.float32), is_gray_out, target_dcp["name"]

        src_srgb = render_dcp_srgb(pp_scene, base_dcp, ev_adj=0.0, use_forward_matrix=use_forward_matrix)
        if match_exposure:
            ev_delta = _solve_dcp_midtone_ev(base_dcp, target_dcp, base_ev=0.0, use_forward_matrix=use_forward_matrix)
        else:
            ev_delta = target_dcp["baseline_exposure_offset"] - base_dcp["baseline_exposure_offset"]
        tgt_srgb = render_dcp_srgb(pp_scene, target_dcp, ev_adj=ev_delta, use_forward_matrix=use_forward_matrix)

        # 过滤在基准 Look 下发生真实硬截断 (<= 0.001 或 >= 0.998 且非灰阶) 的超色域溢出点
        sat_clipped = (~is_gray) & (
            (np.min(src_srgb, axis=1) <= 0.001) | (np.max(src_srgb, axis=1) >= 0.998)
        )
        keep = ~sat_clipped
        if np.sum(keep) >= 400:
            src_srgb = src_srgb[keep]
            tgt_srgb = tgt_srgb[keep]
            is_gray = is_gray[keep]
    else:
        src_srgb = all_src
        tgt_srgb = render_dcp_srgb(pp_scene, target_dcp, ev_adj=0.0, use_forward_matrix=use_forward_matrix)

    eff_hdr_dcp = min(max(float(hdr_headroom_ev), 0.0), 1.0)
    if eff_hdr_dcp > 0.0 and base_dcp_path is None:
        lin_hdr, src_ext, gray_hdr = _generate_hdr_linear_samples(eff_hdr_dcp)
        if len(lin_hdr) > 0:
            pp_hdr = np.clip(lin_hdr @ _MAT_LIN_SRGB_TO_PROPHOTO.T, 0.0, None)
            tgt_hdr = render_dcp_srgb(pp_hdr, target_dcp, ev_adj=ev_delta, use_forward_matrix=use_forward_matrix)
            src_srgb = np.vstack([src_srgb, src_ext])
            tgt_srgb = np.vstack([tgt_srgb, tgt_hdr])
            is_gray = np.concatenate([is_gray, gray_hdr])

    return src_srgb.astype(np.float32), tgt_srgb.astype(np.float32), is_gray, target_dcp["name"]


def fit_rbf_lab_mapper(
    src_lab: np.ndarray,
    tgt_lab: np.ndarray,
    length_scale: float = 35.0,
    ridge: float = 0.08,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """一阶仿射基 + 高斯 RBF 平滑拟合 Lab -> Lab 基准偏移（用于映射 DCP 基准域至真机直出域）。"""
    src_f = np.asarray(src_lab, dtype=np.float64)
    tgt_f = np.asarray(tgt_lab, dtype=np.float64)
    ones = np.ones((len(src_f), 1), dtype=np.float64)
    x_mat = np.hstack([ones, src_f])
    reg_a = 1e-2 * np.eye(4, dtype=np.float64)
    reg_a[0, 0] = 0.0
    w_lin = np.linalg.solve(x_mat.T @ x_mat + reg_a, x_mat.T @ tgt_f)
    res = tgt_f - x_mat @ w_lin

    diff = src_f[:, None, :] - src_f[None, :, :]
    k_mat = np.exp(-np.sum(diff ** 2, axis=-1) / (2.0 * length_scale ** 2))
    alpha = np.linalg.solve(k_mat + ridge * np.eye(len(src_f), dtype=np.float64), res)
    return w_lin, alpha, src_f


def apply_rbf_lab_mapper(
    q_lab: np.ndarray,
    w_lin: np.ndarray,
    alpha: np.ndarray,
    anchors: np.ndarray,
    length_scale: float = 35.0,
) -> np.ndarray:
    """将查询 Lab 坐标经过仿射 + 高斯 RBF 基准映射到目标域 Lab。"""
    q_f = np.asarray(q_lab, dtype=np.float64)
    ones = np.ones((len(q_f), 1), dtype=np.float64)
    x_mat = np.hstack([ones, q_f])
    diff = q_f[:, None, :] - anchors[None, :, :]
    k_mat = np.exp(-np.sum(diff ** 2, axis=-1) / (2.0 * length_scale ** 2))
    return x_mat @ w_lin + k_mat @ alpha


def build_camera_anchored_dcp_samples(
    src_dcp: np.ndarray,
    tgt_dcp: np.ndarray,
    gray_dcp: np.ndarray,
    cam_patches01: np.ndarray,
    dcp_base_patches01: np.ndarray,
    dcp_tgt_patches01: np.ndarray,
    anchor_gray_mask: np.ndarray,
    anchor_repeat: int = 3,
    length_scale: float = 35.0,
    ridge: float = 0.08,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """将通用 DCP 相对风格增量映射到真机基准域，并混入真机闭环锚点（Lab_cam + Δ_DCP）。"""
    l_cam = srgb_to_lab_np(cam_patches01)
    l_base = srgb_to_lab_np(dcp_base_patches01)
    l_tgt = srgb_to_lab_np(dcp_tgt_patches01)

    w_lin, alpha, anchors = fit_rbf_lab_mapper(l_base, l_cam, length_scale=length_scale, ridge=ridge)
    l_syn_src = srgb_to_lab_np(src_dcp)
    l_syn_tgt = srgb_to_lab_np(tgt_dcp)
    l_syn_cam = apply_rbf_lab_mapper(l_syn_src, w_lin, alpha, anchors, length_scale=length_scale)
    cam_src_syn = lab_to_srgb_np(l_syn_cam)
    cam_tgt_syn = lab_to_srgb_np(l_syn_cam + (l_syn_tgt - l_syn_src))

    if anchor_repeat <= 0:
        return cam_src_syn.astype(np.float32), cam_tgt_syn.astype(np.float32), gray_dcp

    tgt_anchor = lab_to_srgb_np(l_cam + (l_tgt - l_base))
    src_mix = np.vstack([cam_src_syn, np.repeat(cam_patches01, anchor_repeat, axis=0)]).astype(np.float32)
    tgt_mix = np.vstack([cam_tgt_syn, np.repeat(tgt_anchor, anchor_repeat, axis=0)]).astype(np.float32)
    gray_mix = np.concatenate([gray_dcp, np.repeat(anchor_gray_mask, anchor_repeat, axis=0)])
    return src_mix, tgt_mix, gray_mix


def apply_camera_anchor_from_shot(
    src_dcp: np.ndarray,
    tgt_dcp: np.ndarray,
    gray_dcp: np.ndarray,
    shot_json_path: Path,
    arw_path: Path,
    dcp_path: Path,
    base_dcp_path: Path | None,
    match_exposure: bool = True,
    anchor_ev: float | None = None,
    anchor_repeat: int = 3,
) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """从实拍 96 色卡采样 JSON 与同场 ARW 构造真机基准闭环训练集。"""
    import color_calibration_target as cct

    if base_dcp_path is None:
        raise ValueError("启用 --anchor-shot-json 时必须同时提供 --base-dcp 作为真机基准对照配置。")

    shot = json.loads(shot_json_path.read_text(encoding="utf-8"))
    cam_patches01 = np.array([s["meas_rgb"] for s in shot["samples"]], dtype=np.float64) / 255.0
    ref_photo = Path(shot["photo"]) if shot.get("photo") and Path(shot["photo"]).exists() else None
    arw_lin = cct.sample_arw_cam_wb(
        arw_path,
        shot["markers_px"],
        ref_jpg_size=(6000, 3376) if ref_photo is None else None,
        ref_jpg_path=ref_photo,
    )

    base_dcp = parse_dcp_profile(base_dcp_path)
    target_dcp = parse_dcp_profile(dcp_path)

    if anchor_ev is None:
        # 自动扫描使 base_dcp 与实拍 cam_patches01 全卡 ΔE00 最小的全局曝光对齐 EV
        l_cam_t = torch.from_numpy(srgb_to_lab_np(cam_patches01))
        best_ev, best_de = 0.0, 1e18
        for cand in np.arange(-0.2, 2.01, 0.05):
            p_cand = render_dcp_srgb(arw_lin, base_dcp, ev_adj=float(cand))
            de = float(torch.mean(torch_lab_delta_e00(l_cam_t, torch.from_numpy(srgb_to_lab_np(p_cand)))).item())
            if de < best_de:
                best_de, best_ev = de, float(cand)
        ev_base = best_ev
    else:
        ev_base = float(anchor_ev)

    ev_delta = (
        _solve_dcp_midtone_ev(base_dcp, target_dcp)
        if match_exposure
        else (target_dcp["baseline_exposure_offset"] - base_dcp["baseline_exposure_offset"])
    )
    dcp_base_patches01 = render_dcp_srgb(arw_lin, base_dcp, ev_adj=ev_base)
    dcp_tgt_patches01 = render_dcp_srgb(arw_lin, target_dcp, ev_adj=ev_base + ev_delta)
    anchor_gray = np.array([48 <= i < 72 for i in range(96)], dtype=bool)
    return build_camera_anchored_dcp_samples(
        src_dcp,
        tgt_dcp,
        gray_dcp,
        cam_patches01,
        dcp_base_patches01,
        dcp_tgt_patches01,
        anchor_gray,
        anchor_repeat=anchor_repeat,
    )


def load_pairs_dir(pairs_dir: Path, max_samples: int = 2400) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """从 pairs_dir/{input,target} 或 before.*/after.* 采样成对参考像素。"""
    in_dir = pairs_dir / "input"
    tg_dir = pairs_dir / "target"
    pairs: list[tuple[Path, Path]] = []
    if in_dir.is_dir() and tg_dir.is_dir():
        for p in sorted(in_dir.iterdir()):
            cand = tg_dir / p.name
            if cand.exists():
                pairs.append((p, cand))
    else:
        for bname, aname in [("before.jpg", "after.jpg"), ("before.png", "after.png")]:
            if (pairs_dir / bname).exists() and (pairs_dir / aname).exists():
                pairs.append((pairs_dir / bname, pairs_dir / aname))
                break
    if not pairs:
        raise FileNotFoundError(f"未在 {pairs_dir} 找到 input/target 配对或 before/after 图片")

    rng = np.random.default_rng(42)
    src_list, tgt_list = [], []
    per_pair = max(64, max_samples // len(pairs))
    for p_in, p_tg in pairs:
        im_in = np.asarray(Image.open(p_in).convert("RGB").resize((256, 256)), dtype=np.float32) / 255.0
        im_tg = np.asarray(Image.open(p_tg).convert("RGB").resize((256, 256)), dtype=np.float32) / 255.0
        flat_in = im_in.reshape(-1, 3)
        flat_tg = im_tg.reshape(-1, 3)
        idx = rng.choice(len(flat_in), size=min(per_pair, len(flat_in)), replace=False)
        src_list.append(flat_in[idx])
        tgt_list.append(flat_tg[idx])

    src = np.vstack(src_list)
    tgt = np.vstack(tgt_list)
    is_gray = np.max(np.abs(src - src.mean(axis=1, keepdims=True)), axis=1) < 0.02
    return src, tgt, is_gray, pairs_dir.name


# ============================================================================
# 2. 实机标定可微前向物理引擎 (BionzLookForwardModel)
# ============================================================================

def build_ec_x_coords(seg_start: list[int], seg_width: list[int], exps: list[int]) -> np.ndarray:
    xs = [0.0]
    for s in range(9):
        ns = 1 << exps[s]
        step = seg_width[s] / ns
        for j in range(1, ns + 1):
            xs.append(seg_start[s] + j * step)
    return np.array(xs, dtype=np.float64)


def _is_monochrome_targets(tgt_np: np.ndarray) -> bool:
    """判断训练目标色块是否整体为黑白/单色风格（BT.601 Cb/Cr 标准差极小）。"""
    rgb = np.clip(np.asarray(tgt_np, dtype=np.float64), 0.0, 1.0)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    cb = -0.168736 * r - 0.331264 * g + 0.5 * b
    cr = 0.5 * r - 0.418688 * g - 0.081312 * b
    return float(np.std(cb)) < 0.015 and float(np.std(cr)) < 0.015


def _pchip_resample(x_old: np.ndarray, y_old: np.ndarray, x_eval: np.ndarray) -> np.ndarray:
    """纯 NumPy 保单调分段三次 Hermite 插值 (Fritsch-Carlson PCHIP)，防止重采样产生过冲。"""
    x = np.asarray(x_old, dtype=np.float64)
    y = np.asarray(y_old, dtype=np.float64)
    xe = np.clip(np.asarray(x_eval, dtype=np.float64), x[0], x[-1])
    h = np.diff(x)
    delta = np.diff(y) / np.maximum(h, 1e-12)
    n = len(x)
    d = np.zeros(n, dtype=np.float64)
    for k in range(1, n - 1):
        if delta[k - 1] * delta[k] > 0.0:
            w1 = 2.0 * h[k] + h[k - 1]
            w2 = h[k] + 2.0 * h[k - 1]
            d[k] = (w1 + w2) / (w1 / delta[k - 1] + w2 / delta[k])
    if n >= 3:
        d0 = ((2.0 * h[0] + h[1]) * delta[0] - h[0] * delta[1]) / max(h[0] + h[1], 1e-12)
        if d0 * delta[0] <= 0.0:
            d0 = 0.0
        elif abs(d0) > 3.0 * abs(delta[0]):
            d0 = 3.0 * delta[0]
        d[0] = d0
        dn = ((2.0 * h[-1] + h[-2]) * delta[-1] - h[-1] * delta[-2]) / max(h[-1] + h[-2], 1e-12)
        if dn * delta[-1] <= 0.0:
            dn = 0.0
        elif abs(dn) > 3.0 * abs(delta[-1]):
            dn = 3.0 * delta[-1]
        d[-1] = dn
    elif n == 2:
        d[0] = delta[0]
        d[1] = delta[0]

    idx = np.clip(np.searchsorted(x[1:-1], xe, side="right"), 0, n - 2)
    hi = np.maximum(h[idx], 1e-12)
    t = (xe - x[idx]) / hi
    t2 = t * t
    t3 = t2 * t
    h00 = 2.0 * t3 - 3.0 * t2 + 1.0
    h10 = t3 - 2.0 * t2 + t
    h01 = -2.0 * t3 + 3.0 * t2
    h11 = t3 - t2
    return h00 * y[idx] + h10 * hi * d[idx] + h01 * y[idx + 1] + h11 * hi * d[idx + 1]


def optimize_ec_sub1_exps(
    seg_start: list[int],
    seg_width: list[int],
    old_exps: list[int],
    y96_stage1: np.ndarray,
    x_samples: np.ndarray | None = None,
) -> tuple[list[int], float, float]:
    """用 9 段分组背包 DP 全局求解 sum(1<<e_s)==96 的最优 EC_Gamma 节点指数分配。"""
    old_x = build_ec_x_coords(seg_start, seg_width, old_exps)
    old_y = np.concatenate([[0.0], np.asarray(y96_stage1, dtype=np.float64)])
    # 保单调处理参考曲线
    for k in range(1, len(old_y)):
        if old_y[k] < old_y[k - 1]:
            old_y[k] = old_y[k - 1]

    x_flat = np.asarray(x_samples, dtype=np.float64).ravel() if x_samples is not None else None
    n_tot_samples = max(len(x_flat), 1) if x_flat is not None else 1

    seg_cands: list[list[int]] = []
    seg_costs: list[dict[int, float]] = []

    def _seg_cost(s: int, e: int) -> float:
        x_lo = float(seg_start[s])
        x_hi = float(seg_start[s] + seg_width[s])
        dense_x = np.linspace(x_lo, x_hi, 33, dtype=np.float64)
        dense_y = _pchip_resample(old_x, old_y, dense_x)
        dy_span = max(float(dense_y[-1] - dense_y[0]) / 65500.0, 0.02)
        ns = 1 << e
        kx = np.linspace(x_lo, x_hi, ns + 1, dtype=np.float64)
        ky = _pchip_resample(old_x, old_y, kx)
        approx_dense = np.interp(dense_x, kx, ky)
        mse_uni = float(np.mean(((approx_dense - dense_y) / 65500.0) ** 2))
        if x_flat is not None:
            if s == 0:
                mask = (x_flat >= x_lo) & (x_flat <= x_hi)
            else:
                mask = (x_flat > x_lo) & (x_flat <= x_hi)
            pts = x_flat[mask]
            if len(pts) >= 8:
                ref_pts = _pchip_resample(old_x, old_y, pts)
                app_pts = np.interp(pts, kx, ky)
                real_sse = float(np.sum(((app_pts - ref_pts) / 65500.0) ** 2)) / float(n_tot_samples)
                return real_sse + 0.15 * dy_span * mse_uni
        return dy_span * mse_uni

    for s in range(9):
        if s == 8:
            cands_s = [3, 4, 5]
        else:
            cands_s = [1, 2, 3, 4, 5] if seg_width[s] < 2048 else [2, 3, 4, 5]
        seg_cands.append(cands_s)
        seg_costs.append({e: _seg_cost(s, e) for e in cands_s})

    def _eval_exps(exps_vec: list[int]) -> float:
        tot = 0.0
        for s in range(9):
            e = int(exps_vec[s])
            tot += seg_costs[s][e] if e in seg_costs[s] else _seg_cost(s, e)
        return tot

    # 9x97 分组背包 DP 精确搜索
    inf = 1e30
    dp = [[inf] * 97 for _ in range(10)]
    choice = [[-1] * 97 for _ in range(10)]
    dp[0][0] = 0.0
    for s in range(9):
        for cap in range(97):
            if dp[s][cap] >= inf * 0.5:
                continue
            for e in seg_cands[s]:
                w = 1 << e
                if cap + w <= 96:
                    cand = dp[s][cap] + seg_costs[s][e]
                    if cand < dp[s + 1][cap + w]:
                        dp[s + 1][cap + w] = cand
                        choice[s + 1][cap + w] = e

    stock_err = _eval_exps(old_exps)
    if dp[9][96] >= inf * 0.5:
        return list(old_exps), stock_err, stock_err

    best_exps = [0] * 9
    rem = 96
    for s in range(8, -1, -1):
        e = choice[s + 1][rem]
        best_exps[s] = e
        rem -= 1 << e
    best_err = dp[9][96]
    if stock_err <= 1e-12 or best_err >= 0.92 * stock_err:
        return list(old_exps), stock_err, stock_err
    return best_exps, best_err, stock_err


class BionzLookForwardModel(nn.Module):
    """基于真机 9 组标定数据固化的 ZV-E10 四通道可微物理模拟模型。"""

    def __init__(
        self,
        calib_data: dict[str, Any],
        max_cross: float = 0.0,
        matrix_mul: bool = True,
        use_measured_coef_denom: bool = True,
    ):
        super().__init__()
        sr = calib_data["stock_reference"]
        cm = calib_data["channel_models"]
        self.max_cross = float(min(max(0.0, max_cross), 127.0))
        self.matrix_mul = bool(matrix_mul)
        self.use_measured_coef_denom = bool(use_measured_coef_denom)

        self.register_buffer("seg_start", torch.tensor(sr["ec_seg_start"], dtype=torch.float32))
        self.register_buffer("seg_width", torch.tensor(sr["ec_seg_width"], dtype=torch.float32))
        self.ec_sub1_exps = list(sr["ec_sub1_exps"])
        self.ec_sub0_exps = list(sr["ec_sub0_exps"])

        x1 = build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], self.ec_sub1_exps)
        y1_stock = np.array([0.0] + list(sr["ec_sub1_y96"]), dtype=np.float64)
        self.register_buffer("ec_x1_stock", torch.tensor(x1, dtype=torch.float32))
        self.register_buffer("ec_x1", torch.tensor(x1, dtype=torch.float32))
        self.register_buffer("ec_y1_stock", torch.tensor(y1_stock, dtype=torch.float32))

        x0 = build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], self.ec_sub0_exps)
        y0_stock = np.array([0.0] + list(sr["ec_sub0_y96"]), dtype=np.float64)
        self.register_buffer("ec_x0", torch.tensor(x0, dtype=torch.float32))
        self.register_buffer("ec_y0_stock", torch.tensor(y0_stock, dtype=torch.float32))

        # 3x3 Matrix 共轭空间变换 T_mat 与原厂基准矩阵
        mm = cm["matrix_3x3"]
        t_arr = np.asarray(mm.get("space_transform_t", np.eye(3)), dtype=np.float64)
        t_inv_arr = np.linalg.inv(t_arr)
        self.register_buffer("t_mat", torch.tensor(t_arr, dtype=torch.float32))
        self.register_buffer("t_mat_inv", torch.tensor(t_inv_arr, dtype=torch.float32))
        m_stk_arr = np.asarray(sr["matrix_q10_6500k"], dtype=np.float64).reshape(3, 3) / 1024.0
        self.register_buffer("stock_mat_inv", torch.tensor(np.linalg.inv(m_stk_arr), dtype=torch.float32))

        # 8-Coef 实测标定分母与符号（优先使用实测分母 263.682/261.27，支持 --ideal-coef-denom 回退 256.0）
        c8m = cm["coef_8"]
        if self.use_measured_coef_denom:
            self.s_cb2cr = float(c8m.get("measured_cross_denom_cb2cr", c8m.get("cross_denom_cb2cr", 256.0)))
            self.s_cr2cb = float(c8m.get("measured_cross_denom_cr2cb", c8m.get("cross_denom_cr2cb", 256.0)))
        else:
            self.s_cb2cr = float(c8m.get("cross_denom_cb2cr", 256.0))
            self.s_cr2cb = float(c8m.get("cross_denom_cr2cb", 256.0))
        cam = c8m.get("cross_axis_map", {})
        self.c8_cr_pos_idx = int(cam.get("cr_pos_to_cb_idx", 0))
        self.c8_cb_neg_idx = int(cam.get("cb_neg_to_cr_idx", 1))
        self.c8_cr_neg_idx = int(cam.get("cr_neg_to_cb_idx", 2))
        self.c8_cb_pos_idx = int(cam.get("cb_pos_to_cr_idx", 3))
        self.c8_cr2cb_sign = float(cam.get("cr_pos_to_cb_sign", 1))
        self.c8_cb2cr_sign = float(cam.get("cb_pos_to_cr_sign", 1))

        # 5x9x9 3D LUT 参数与固件非线性色度查表（优先使用 nl_both）
        lm = cm["lut3d_5x9x9"]
        self.lut_nl_mode = str(lm.get("nl_mode", "linear"))
        self.lut_grid_scale = float(lm.get("grid_scale", 4.0))
        self.lut_c_scale = float(lm.get("c_scale", 0.75))
        self.lut_scale_y = float(lm.get("scale_y_with_shift", lm["scale_y"]))
        self.lut_y_shift = float(lm.get("y_axis_shift", 0.0))
        self.lut_scale_cb = float(lm["scale_cb"])
        self.lut_scale_cr = float(lm["scale_cr"])
        if "w_lut_3x3" in lm:
            w_lut = np.asarray(lm["w_lut_3x3"], dtype=np.float32)
        else:
            w_lut = np.diag([self.lut_scale_y, self.lut_scale_cb, self.lut_scale_cr]).astype(np.float32)
        self.register_buffer("w_lut_3x3", torch.from_numpy(w_lut))
        self.lut3d_perm = list(sr["lut3d_perm"])

        if self.lut_nl_mode == "nl_both" and "lut3d_nl_fwd_129" in sr and "lut3d_nl_inv_513" in sr:
            fwd = np.asarray(sr["lut3d_nl_fwd_129"], dtype=np.float32)
            inv = np.asarray(sr["lut3d_nl_inv_513"], dtype=np.float32)
            fwd_sym = np.concatenate([-fwd[:0:-1], fwd])
            inv_sym = np.concatenate([-inv[:0:-1], inv])
            self.register_buffer("lut_nl_fwd_sym", torch.from_numpy(fwd_sym))
            self.register_buffer("lut_nl_inv_sym", torch.from_numpy(inv_sym))
            self.lut_nl_active = True
        else:
            self.lut_nl_active = False

        stock_lut_raw = sr.get("lut3d_standard_deltas")
        if stock_lut_raw is not None and len(stock_lut_raw) == 405:
            stock_lut_arr = np.asarray(stock_lut_raw, dtype=np.float32).reshape(5, 9, 9, 3)
            self.register_buffer("stock_lut3d_delta", torch.from_numpy(stock_lut_arr))
        else:
            self.stock_lut3d_delta = None

        # 可训练硬件参数（均使用连续影子权重 + STE 整数化）
        # 1) Q10 Matrix (matrix_mul=True 时以 1024 单位阵初始化，否则以原厂基准初始化)
        if self.matrix_mul:
            init_mat = torch.eye(3, dtype=torch.float32) * 1024.0
        else:
            init_mat = torch.tensor(sr["matrix_q10_6500k"], dtype=torch.float32).reshape(3, 3)
        self.mat_q10 = nn.Parameter(init_mat)

        # 2) EC_Gamma 96 节点（以原厂 sub1 y96 初始化）
        self.ec_y96 = nn.Parameter(torch.tensor(sr["ec_sub1_y96"], dtype=torch.float32))

        # 3) 8-Coef [cross_0..3, diag_4..7] —— stock_coef8 保留原厂基准，初始交叉项受 max_cross 约束
        self.stock_coef8 = list(sr["coef8_6500k"])
        self.register_buffer("stock_coef8_t", torch.tensor(self.stock_coef8, dtype=torch.float32))
        init_coef = list(self.stock_coef8)
        for i in range(4):
            init_coef[i] = float(max(-self.max_cross, min(self.max_cross, init_coef[i])))
        self.coef8 = nn.Parameter(torch.tensor(init_coef, dtype=torch.float32))

        # 4) 5x9x9x3 3D LUT delta 与色域平滑权重掩码
        self.lut3d_delta = nn.Parameter(torch.zeros((5, 9, 9, 3), dtype=torch.float32))
        nl_fwd_np = self.lut_nl_fwd_sym.cpu().numpy() if self.lut_nl_active else None
        self.register_buffer(
            "lut3d_lap_weights",
            build_lut3d_gamut_weights(nl_fwd_sym=nl_fwd_np, grid_scale=self.lut_grid_scale),
        )

        # 5) V3 扩展：黑白分治（秩-1 灰度矩阵 + 均匀 Y 层染色）与 3D LUT 高光/中性轴护栏
        self.mono_mode: str = "color"
        self.mono_w_logits = nn.Parameter(
            torch.log(torch.tensor([0.299, 0.587, 0.114], dtype=torch.float32))
        )
        self.tinted_mono_y_chroma = nn.Parameter(torch.zeros((5, 2), dtype=torch.float32))
        self.tinted_mono_max_c: float = 63.0
        self.tinted_mono_iy4_max_c: float = 0.0
        self.lut_iy3_max_dy: float = 63.0
        self.lut_neutral_dy_max: float | None = None

    def set_v3_constraints(
        self,
        mono_mode: str = "color",
        lut_iy3_max_dy: float = 63.0,
        lut_neutral_dy_max: float | None = None,
        tinted_mono_max_c: float = 63.0,
        tinted_mono_iy4_max_c: float = 0.0,
    ) -> None:
        if mono_mode not in ("color", "true_mono", "tinted_mono"):
            raise ValueError(f"不支持的 mono_mode: {mono_mode}")
        self.mono_mode = mono_mode
        self.lut_iy3_max_dy = float(lut_iy3_max_dy)
        self.lut_neutral_dy_max = None if lut_neutral_dy_max is None else float(lut_neutral_dy_max)
        self.tinted_mono_max_c = float(tinted_mono_max_c)
        self.tinted_mono_iy4_max_c = float(tinted_mono_iy4_max_c)

    @torch.no_grad()
    def _srgb_sdr_to_pre_ec_linear(self, srgb01: np.ndarray, strip_stock_lut: bool = False) -> np.ndarray:
        """SDR [0..1] 逆序剥离 Stock LUT -> Stock Coef8 -> sub1^{-1}，反推线性信号 [0..4096]。"""
        rgb255 = np.clip(srgb01, 0.0, 1.0) * 255.0
        r, g, b = rgb255[..., 0], rgb255[..., 1], rgb255[..., 2]
        y = 0.299 * r + 0.587 * g + 0.114 * b
        cb_o = -0.168736 * r - 0.331264 * g + 0.5 * b
        cr_o = 0.5 * r - 0.418688 * g - 0.081312 * b

        if strip_stock_lut and self.stock_lut3d_delta is not None:
            ycc_st = torch.from_numpy(np.stack([y, cb_o, cr_o], axis=-1).astype(np.float32))
            ycc_clean = ycc_st.clone()
            for _ in range(10):
                ycc_clean = ycc_st - (self._eval_lut3d(ycc_clean, self.stock_lut3d_delta) - ycc_clean)
            y = ycc_clean[:, 0].cpu().numpy().astype(np.float64)
            cb_o = ycc_clean[:, 1].cpu().numpy().astype(np.float64)
            cr_o = ycc_clean[:, 2].cpu().numpy().astype(np.float64)

        c = self.stock_coef8
        g_cr_o = np.where(cr_o >= 0.0, c[4] / 64.0, c[6] / 64.0)
        g_cb_o = np.where(cb_o < 0.0, c[5] / 64.0, c[7] / 64.0)
        cb_m = cb_o / np.maximum(g_cb_o, 1e-6)
        cr_m = cr_o / np.maximum(g_cr_o, 1e-6)

        cb_i = np.zeros_like(cb_m)
        cr_i = np.zeros_like(cr_m)
        for scb in (1, -1):
            for scr in (1, -1):
                k_cb2cr = self.c8_cb2cr_sign * (c[self.c8_cb_pos_idx] if scb > 0 else c[self.c8_cb_neg_idx]) / self.s_cb2cr
                k_cr2cb = self.c8_cr2cb_sign * (c[self.c8_cr_pos_idx] if scr > 0 else c[self.c8_cr_neg_idx]) / self.s_cr2cb
                mat2 = np.array([[1.0, k_cr2cb], [k_cb2cr, 1.0]], dtype=np.float64)
                sol = np.column_stack([cb_m, cr_m]) @ np.linalg.inv(mat2).T
                ok = (
                    (sol[:, 0] >= -1e-6) if scb > 0 else (sol[:, 0] < 1e-6)
                ) & ((sol[:, 1] >= -1e-6) if scr > 0 else (sol[:, 1] < 1e-6))
                cb_i[ok] = sol[ok, 0]
                cr_i[ok] = sol[ok, 1]

        rgb_ec = np.stack(
            [y + 1.402 * cr_i, y - 0.344136 * cb_i - 0.714136 * cr_i, y + 1.772 * cb_i],
            axis=-1,
        )
        rgb_ec = np.clip(rgb_ec, 0.0, 255.0)
        x1 = self.ec_x1_stock.cpu().numpy()
        y1 = self.ec_y1_stock.cpu().numpy()
        return np.interp(rgb_ec / 255.0 * 65500.0, y1, x1).astype(np.float32)

    @torch.no_grad()
    def srgb_to_pre_ec_linear(
        self, srgb01: np.ndarray, strip_stock_lut: bool = False, hdr_headroom_ev: float = 0.0
    ) -> np.ndarray:
        """逆序剥离原厂 Stock LUT(可选) -> H2 Stock Coef8 -> sub1^{-1}，反推进入 Matrix/EC_Gamma 前的线性信号 [0..8192]。"""
        u = np.maximum(np.asarray(srgb01, dtype=np.float64), 0.0)
        lin_in = np.where(u <= 0.04045, u / 12.92, ((u + 0.055) / 1.055) ** 2.4)
        peak = np.max(lin_in, axis=-1)
        hdr_mask = peak > (1.0 + 1e-6)
        if not np.any(hdr_mask):
            return self._srgb_sdr_to_pre_ec_linear(u, strip_stock_lut=strip_stock_lut)

        out_x = np.zeros_like(u, dtype=np.float32)
        if np.any(~hdr_mask):
            out_x[~hdr_mask] = self._srgb_sdr_to_pre_ec_linear(u[~hdr_mask], strip_stock_lut=strip_stock_lut)

        pk_hdr = peak[hdr_mask][:, None]
        srgb_dir = linear_to_srgb_np(lin_in[hdr_mask] / pk_hdr)
        x_dir = self._srgb_sdr_to_pre_ec_linear(srgb_dir, strip_stock_lut=strip_stock_lut).astype(np.float64)
        # 硬件 EC_Gamma 上限为 8192 (8192/4096 = +1.0 EV)，直接按物理线性倍率缩放并饱和于 8192 避免在 4096 处斜率折断
        _ = min(max(float(hdr_headroom_ev), 0.0), 1.0)
        out_x[hdr_mask] = np.clip(x_dir * pk_hdr, 0.0, 8192.0).astype(np.float32)
        return out_x

    @torch.no_grad()
    def set_ec_sub1_exps(self, new_exps: list[int]) -> None:
        """切换 sub1 9 段节点指数分配并无损重采样当前 ec_y96 影子参数。"""
        exps = [int(e) for e in new_exps]
        if len(exps) != 9 or any(e < 0 or e > 6 for e in exps) or sum(1 << e for e in exps) != 96:
            raise ValueError(f"非法 EC_Gamma exps: {new_exps}")
        if exps == self.ec_sub1_exps:
            return
        old_x = self.ec_x1.cpu().numpy().astype(np.float64)
        old_y = np.concatenate([[0.0], self.ec_y96.detach().cpu().numpy().astype(np.float64)])
        for i in range(1, len(old_y)):
            if old_y[i] < old_y[i - 1]:
                old_y[i] = old_y[i - 1]
        seg_start = [int(v) for v in self.seg_start.cpu().numpy().tolist()]
        seg_width = [int(v) for v in self.seg_width.cpu().numpy().tolist()]
        new_x = build_ec_x_coords(seg_start, seg_width, exps)
        new_y96 = _pchip_resample(old_x, old_y, new_x[1:])
        new_y96 = np.clip(new_y96, 0.0, 65500.0)
        for i in range(1, 96):
            if new_y96[i] < new_y96[i - 1]:
                new_y96[i] = new_y96[i - 1]
        self.ec_sub1_exps = exps
        self.ec_x1.copy_(torch.tensor(new_x, dtype=self.ec_x1.dtype, device=self.ec_x1.device))
        self.ec_y96.data.copy_(torch.tensor(new_y96, dtype=self.ec_y96.dtype, device=self.ec_y96.device))

    def _quantized_params(self) -> tuple[torch.Tensor, torch.Tensor, torch.Tensor, torch.Tensor]:
        ec_q = ste_round_clamp(self.ec_y96, 0.0, 65500.0)
        if self.mono_mode in ("true_mono", "tinted_mono"):
            # 严格秩-1 灰度矩阵：w = softmax(logits), M_srgb = [w; w; w], M_hw = T^-1 @ M_srgb @ T * 1024
            w = torch.softmax(self.mono_w_logits, dim=0)
            m_srgb = w.unsqueeze(0).expand(3, 3)
            m_hw = torch.matmul(torch.matmul(self.t_mat_inv, m_srgb), self.t_mat) * 1024.0
            mat_q = ste_round_clamp(m_hw, -4096.0, 4096.0)
            # 物理清零 coef8：确保任何色温/高饱和输入经前级矩阵后残留色度在进入 3D LUT 前严格归 0
            coef_q = ec_q.new_zeros((8,))
            if self.mono_mode == "true_mono":
                # 纯黑白 3D LUT 全零色度、中性轴 dY 锁 0（影调 100% 由 EC_Gamma 承担）
                lut_q = ec_q.new_zeros((5, 9, 9, 3))
            else:
                # tinted_mono: 每一 Y 层均匀广播 (dCb, dCr)，iy=4 按 tinted_mono_iy4_max_c 受控（默认严格归 0），dY=0
                c_lim = max(0.0, min(63.0, self.tinted_mono_max_c))
                c_lim4 = max(0.0, min(c_lim, self.tinted_mono_iy4_max_c))
                tc03_q = ste_round_clamp(self.tinted_mono_y_chroma[:4], -c_lim, c_lim)
                if c_lim4 > 0.0:
                    tc4_q = ste_round_clamp(self.tinted_mono_y_chroma[4:5], -c_lim4, c_lim4)
                else:
                    tc4_q = tc03_q.new_zeros((1, 2))
                c_layers = torch.cat([tc03_q, tc4_q], dim=0)  # [5, 2]
                c_grid = c_layers.view(5, 1, 1, 2).expand(5, 9, 9, 2)
                dy_grid = ec_q.new_zeros((5, 9, 9, 1))
                lut_q = torch.cat([dy_grid, c_grid], dim=-1)
            return mat_q, ec_q, coef_q, lut_q

        mat_q = ste_round_clamp(self.mat_q10, -4096.0, 4096.0)
        c_lim = self.max_cross
        coef_cross = ste_round_clamp(self.coef8[:4], -c_lim, c_lim)
        coef_diag = ste_round_clamp(self.coef8[4:], 0.0, 255.0)
        coef_q = torch.cat([coef_cross, coef_diag], dim=0)
        lut_q = ste_round_clamp(self.lut3d_delta, -64.0, 63.0)
        # Issue #127 + #167: 硬件 3D LUT 边界安全域
        #   iy=0: dy >= -2
        #   iy=3: dy <= lut_iy3_max_dy (V3 统一 <= +4)
        #   iy=4: dy <= 0 且近中性 3x3 核心 dy >= -10 (V3 下若设中性上限则更紧)、白点 dy >= -8
        dy4_min = lut_q.new_full((9, 9), -64.0)
        if self.lut_neutral_dy_max is not None:
            ndy_lo = max(-8.0, -float(self.lut_neutral_dy_max) - 4.0)
            dy4_min[3:6, 3:6] = ndy_lo
            dy4_min[4, 4] = max(-4.0, -float(self.lut_neutral_dy_max))
        else:
            dy4_min[3:6, 3:6] = -10.0
            dy4_min[4, 4] = -8.0

        dy0 = torch.clamp(lut_q[0, :, :, 0], min=-2.0, max=63.0)
        dy1 = lut_q[1, :, :, 0]
        dy2 = lut_q[2, :, :, 0]
        dy3 = torch.clamp(lut_q[3, :, :, 0], min=-64.0, max=float(self.lut_iy3_max_dy))
        dy4 = torch.minimum(torch.maximum(lut_q[4, :, :, 0], dy4_min), lut_q.new_zeros((9, 9)))

        if self.lut_neutral_dy_max is not None:
            nlim = float(self.lut_neutral_dy_max)
            def _clamp_center(dy_slice: torch.Tensor, lo_lim: float, hi_lim: float) -> torch.Tensor:
                c_val = torch.clamp(dy_slice[4, 4], min=lo_lim, max=hi_lim)
                out_s = dy_slice.clone()
                out_s[4, 4] = c_val
                return out_s
            dy0 = _clamp_center(dy0, max(-2.0, -nlim), nlim)
            dy1 = _clamp_center(dy1, -nlim, nlim)
            dy2 = _clamp_center(dy2, -nlim, nlim)
            dy3 = _clamp_center(dy3, -nlim, min(nlim, float(self.lut_iy3_max_dy)))
            dy4 = _clamp_center(dy4, -nlim, 0.0)

        lut_q = torch.stack(
            [
                torch.stack([dy0, lut_q[0, :, :, 1], lut_q[0, :, :, 2]], dim=-1),
                torch.stack([dy1, lut_q[1, :, :, 1], lut_q[1, :, :, 2]], dim=-1),
                torch.stack([dy2, lut_q[2, :, :, 1], lut_q[2, :, :, 2]], dim=-1),
                torch.stack([dy3, lut_q[3, :, :, 1], lut_q[3, :, :, 2]], dim=-1),
                torch.stack([dy4, lut_q[4, :, :, 1], lut_q[4, :, :, 2]], dim=-1),
            ],
            dim=0,
        )
        return mat_q, ec_q, coef_q, lut_q

    def _interp_ec_sub1(self, x_lin: torch.Tensor, ec_y96: torch.Tensor) -> torch.Tensor:
        """可微分段线性插值：x_lin ∈ [0, 8192] -> y_ec ∈ [0, 65500]。"""
        y_nodes = torch.cat([ec_y96.new_zeros((1,)), ec_y96], dim=0)  # [97]
        x_nodes = self.ec_x1  # [97]
        xc = torch.clamp(x_lin, 0.0, float(x_nodes[-1].item()))
        # 搜索区间索引 idx ∈ [0, 95]
        idx = torch.searchsorted(x_nodes[1:-1], xc, right=True)
        x0 = x_nodes[idx]
        x1 = x_nodes[idx + 1]
        y0 = y_nodes[idx]
        y1 = y_nodes[idx + 1]
        t = (xc - x0) / torch.clamp(x1 - x0, min=1e-6)
        return y0 + t * (y1 - y0)

    def _interp_sym_1d(self, val: torch.Tensor, tbl_sym: torch.Tensor, half: int) -> torch.Tensor:
        """零点无折痕对称一维插值：[-half..+half] -> 分段线性输出。"""
        idx_f = torch.clamp(val + float(half), 0.0, float(2 * half))
        i0 = torch.clamp(torch.floor(idx_f).to(torch.long), 0, 2 * half - 1)
        frac = idx_f - i0.to(val.dtype)
        return tbl_sym[i0] + frac * (tbl_sym[i0 + 1] - tbl_sym[i0])

    def _eval_lut3d(self, ycc255: torch.Tensor, lut_delta: torch.Tensor) -> torch.Tensor:
        """可微 5x9x9 固件精确非线性色度查表：输入 (Y[0..255], Cb[-128..128], Cr[-128..128])。"""
        y = ycc255[..., 0] + self.lut_y_shift
        cb = ycc255[..., 1]
        cr = ycc255[..., 2]

        if self.lut_nl_active:
            cb_c = self._interp_sym_1d(cb * self.lut_grid_scale, self.lut_nl_inv_sym, 512)
            cr_c = self._interp_sym_1d(cr * self.lut_grid_scale, self.lut_nl_inv_sym, 512)
        else:
            cb_c = cb
            cr_c = cr

        # grid_sample 规范化坐标 [-1, 1]：D=5 (Y: 0..256), H=9 (Cb_c: -128..128), W=9 (Cr_c: -128..128)
        gy = torch.clamp(y / 256.0, 0.0, 1.0) * 2.0 - 1.0
        gcb = torch.clamp((cb_c + 128.0) / 256.0, 0.0, 1.0) * 2.0 - 1.0
        gcr = torch.clamp((cr_c + 128.0) / 256.0, 0.0, 1.0) * 2.0 - 1.0

        # PyTorch 5D grid_sample grid 末维顺序为 (W_cr, H_cb, D_y)
        n = ycc255.shape[0]
        grid = torch.stack([gcr, gcb, gy], dim=-1).view(1, 1, 1, n, 3)
        # lut_delta: [5, 9, 9, 3] -> [1, 3, 5, 9, 9] (N, C, D, H, W)
        vol = lut_delta.permute(3, 0, 1, 2).unsqueeze(0)
        sampled = F.grid_sample(vol, grid, mode="bilinear", padding_mode="border", align_corners=True)
        delta = sampled.view(3, n).transpose(0, 1)  # [N, 3] -> [dY, dCb, dCr]

        if self.lut_nl_active:
            y_out = torch.clamp(y + delta[:, 0], 0.0, 255.0)
            cb_out = self._interp_sym_1d(cb_c + delta[:, 1] * self.lut_c_scale, self.lut_nl_fwd_sym, 128) / self.lut_grid_scale
            cr_out = self._interp_sym_1d(cr_c + delta[:, 2] * self.lut_c_scale, self.lut_nl_fwd_sym, 128) / self.lut_grid_scale
            return torch.stack([y_out, cb_out, cr_out], dim=-1)
        return ycc255 + torch.matmul(delta, self.w_lut_3x3.T)

    def forward_to_pre_coef8(
        self,
        x_in: torch.Tensor,
        mat_q: torch.Tensor,
        ec_q: torch.Tensor,
    ) -> torch.Tensor:
        """执行 Stage 1 (Q10 Matrix + T_mat 共轭) 与 Stage 2 (EC_Gamma 96) 并转至 YCbCr601。"""
        m_cmd = mat_q / 1024.0
        m_rel = m_cmd if self.matrix_mul else torch.matmul(m_cmd, self.stock_mat_inv)
        m_eff = torch.matmul(torch.matmul(self.t_mat, m_rel), self.t_mat_inv)
        x_mat = torch.clamp(x_in @ m_eff.T, 0.0, float(self.ec_x1[-1].item()))
        y_ec = self._interp_ec_sub1(x_mat, ec_q)
        rgb255 = y_ec / 65500.0 * 255.0
        return torch_rgb255_to_ycbcr601(rgb255)

    def apply_coef8_ycc(self, ycc: torch.Tensor, coef_q: torch.Tensor) -> torch.Tensor:
        """执行 8-Coef YCbCr 半轴交叉耦合与对角饱和度增益。"""
        y_ch, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
        c_cb2cr = self.c8_cb2cr_sign * torch.where(cb >= 0.0, coef_q[self.c8_cb_pos_idx], coef_q[self.c8_cb_neg_idx]) / self.s_cb2cr
        c_cr2cb = self.c8_cr2cb_sign * torch.where(cr >= 0.0, coef_q[self.c8_cr_pos_idx], coef_q[self.c8_cr_neg_idx]) / self.s_cr2cb
        cr_m = cr + c_cb2cr * cb
        cb_m = cb + c_cr2cb * cr
        g_cr = torch.where(cr_m >= 0.0, coef_q[4] / 64.0, coef_q[6] / 64.0)
        g_cb = torch.where(cb_m < 0.0, coef_q[5] / 64.0, coef_q[7] / 64.0)
        return torch.stack([y_ch, g_cb * cb_m, g_cr * cr_m], dim=-1)

    def forward_from_coef8_ycc(
        self,
        ycc_pre: torch.Tensor,
        coef_q: torch.Tensor,
        lut_q: torch.Tensor,
        use_coef8: bool = True,
        use_lut3d: bool = True,
    ) -> tuple[torch.Tensor, torch.Tensor]:
        """从预 Coef8 YCbCr 出发经过 8-Coef 与 5x9x9 3D LUT 输出 [0,1] sRGB 与 YCbCr。"""
        ycc = self.apply_coef8_ycc(ycc_pre, coef_q) if use_coef8 else ycc_pre
        if use_lut3d:
            ycc = self._eval_lut3d(ycc, lut_q)
        rgb_out_01 = torch.clamp(torch_ycbcr601_to_rgb255(ycc) / 255.0, 0.0, 1.0)
        return rgb_out_01, ycc

    def forward(
        self,
        x_in: torch.Tensor,
        use_coef8: bool = True,
        use_lut3d: bool = True,
    ) -> tuple[torch.Tensor, dict[str, torch.Tensor]]:
        mat_q, ec_q, coef_q, lut_q = self._quantized_params()
        ycc_pre = self.forward_to_pre_coef8(x_in, mat_q, ec_q)
        rgb_out_01, ycc = self.forward_from_coef8_ycc(
            ycc_pre, coef_q, lut_q, use_coef8=use_coef8, use_lut3d=use_lut3d
        )
        aux = {"mat_q": mat_q, "ec_q": ec_q, "coef_q": coef_q, "lut_q": lut_q, "ycc_out": ycc}
        return rgb_out_01, aux


# ============================================================================
# 3. 损失函数与两阶段 QAT 训练引擎
# ============================================================================

def build_lut3d_gamut_weights(
    nl_fwd_sym: np.ndarray | None = None,
    grid_scale: float = 4.0,
) -> torch.Tensor:
    """构建 5x9x9 3D LUT 色域权重掩码：sRGB 域内中低饱和/记忆色 0.5x，域外角点及 iy=0/4 高饱和边缘 2.5x。"""
    y_axis = np.array([0.0, 64.0, 128.0, 192.0, 256.0], dtype=np.float64)
    c_axis = np.linspace(-128.0, 128.0, 9, dtype=np.float64)
    if nl_fwd_sym is not None and len(nl_fwd_sym) == 257:
        c_bt = np.interp(c_axis + 128.0, np.arange(257, dtype=np.float64), nl_fwd_sym) / max(float(grid_scale), 1e-6)
    else:
        c_bt = c_axis

    yy, cbb, crr = np.meshgrid(y_axis, c_bt, c_bt, indexing="ij")
    r01 = (yy + 1.402 * crr) / 255.0
    g01 = (yy - 0.344136 * cbb - 0.714136 * crr) / 255.0
    b01 = (yy + 1.772 * cbb) / 255.0

    in_gamut = (
        (r01 >= -0.01) & (r01 <= 1.01)
        & (g01 >= -0.01) & (g01 <= 1.01)
        & (b01 >= -0.01) & (b01 <= 1.01)
    )
    chroma = np.hypot(cbb, crr)
    iy_grid = np.broadcast_to(np.arange(5)[:, None, None], (5, 9, 9))
    edge_hi_sat = ((iy_grid == 0) | (iy_grid == 4)) & (chroma >= 48.0)

    w = np.ones((5, 9, 9), dtype=np.float32)
    core_mask = in_gamut & (~edge_hi_sat) & (chroma <= 72.0)
    w[core_mask] = 0.5
    out_mask = (~in_gamut) | edge_hi_sat
    w[out_mask] = 2.5
    return torch.from_numpy(w)


_DEFAULT_LUT3D_GAMUT_WEIGHTS: torch.Tensor | None = None


def compute_lut3d_laplacian(
    lut_q: torch.Tensor,
    node_weights: torch.Tensor | None = None,
    split_tone_gray: bool = False,
) -> torch.Tensor:
    """5x9x9 色域权重掩码三维二阶平滑正则：域内核心 0.5x 保分色，域外/边角 2.5x 防尖峰伪色。"""
    global _DEFAULT_LUT3D_GAMUT_WEIGHTS
    if node_weights is None:
        if _DEFAULT_LUT3D_GAMUT_WEIGHTS is None:
            _DEFAULT_LUT3D_GAMUT_WEIGHTS = build_lut3d_gamut_weights()
        w = _DEFAULT_LUT3D_GAMUT_WEIGHTS.to(device=lut_q.device, dtype=lut_q.dtype)
    else:
        w = node_weights.to(device=lut_q.device, dtype=lut_q.dtype)

    dy2 = lut_q[2:, :, :] - 2.0 * lut_q[1:-1, :, :] + lut_q[:-2, :, :]
    dcb2 = lut_q[:, 2:, :] - 2.0 * lut_q[:, 1:-1, :] + lut_q[:, :-2, :]
    dcr2 = lut_q[:, :, 2:] - 2.0 * lut_q[:, :, 1:-1] + lut_q[:, :, :-2]

    wy = torch.clamp(0.5 * w[1:-1, :, :] + 0.25 * (w[2:, :, :] + w[:-2, :, :]), 0.5, 2.5).unsqueeze(-1)
    if split_tone_gray:
        # 分离色调胶片（2383/3513/Offset/Leica Classic）放宽中性轴沿 Y 轴的色度曲率惩罚
        wy_c = wy.expand(3, 9, 9, 3).clone()
        wy_c[:, 3:6, 3:6, 1:] *= 0.15
        wy_loss = torch.mean(wy_c * (dy2 ** 2))
    else:
        wy_loss = torch.mean(wy * (dy2 ** 2))
    wcb = torch.clamp(0.5 * w[:, 1:-1, :] + 0.25 * (w[:, 2:, :] + w[:, :-2, :]), 0.5, 2.5).unsqueeze(-1)
    wcr = torch.clamp(0.5 * w[:, :, 1:-1] + 0.25 * (w[:, :, 2:] + w[:, :, :-2]), 0.5, 2.5).unsqueeze(-1)
    return wy_loss + torch.mean(wcb * (dcb2 ** 2)) + torch.mean(wcr * (dcr2 ** 2))


def compute_loss(
    pred_01: torch.Tensor,
    tgt_01: torch.Tensor,
    is_gray: torch.Tensor,
    aux: dict[str, torch.Tensor],
    use_coef8: bool,
    use_lut3d: bool,
    preserve_gray: float = 0.08,
    stock_coef8: torch.Tensor | None = None,
    sample_weights: torch.Tensor | None = None,
    lut_lap_w: float = 0.008,
    lut_norm_w: float = 0.025,
    mat_off_w: float = 6.0,
    max_cross_eff: float = 0.0,
    lut_lap_weights: torch.Tensor | None = None,
    split_tone_gray: bool = False,
    fade_ec_relax: bool = False,
    mono_mode: str = "color",
    lut_neutral_dy_penalty: float = 0.0,
) -> tuple[torch.Tensor, dict[str, float]]:
    lab_p = torch_srgb_to_lab(pred_01)
    lab_t = torch_srgb_to_lab(tgt_01)
    de00_safe = differentiable_de00_loss(lab_p, lab_t)
    de76 = torch.sqrt(torch.sum((lab_p - lab_t) ** 2, dim=-1) + 1e-6)
    color_err = de00_safe + 0.15 * de76
    if sample_weights is not None:
        loss_de = torch.sum(sample_weights * color_err) / (torch.sum(sample_weights) + 1e-8)
    else:
        loss_de = torch.mean(color_err)
    loss_rgb = F.mse_loss(pred_01, tgt_01) * 40.0

    # EC_Gamma 严格单调增 + 曲线二阶光滑惩罚
    ec_q = aux["ec_q"]
    ec_diff = ec_q[1:] - ec_q[:-1]
    loss_mono = torch.sum(F.relu(1.0 - ec_diff)) * 0.05
    ec_d2 = ec_q[2:] - 2.0 * ec_q[1:-1] + ec_q[:-2]
    if fade_ec_relax:
        ec_d2_w = torch.ones_like(ec_d2)
        ec_d2_w[:3] = 0.10  # 放宽第 0..2 节点平滑权重，使 EC_Gamma 直接承接胶片抬黑
        loss_ec_smooth = torch.mean(ec_d2_w * ((ec_d2 / 655.0) ** 2)) * 0.25
    else:
        loss_ec_smooth = torch.mean((ec_d2 / 655.0) ** 2) * 0.25

    # 灰轴中性保持：仅当目标自身也是中性灰时约束预测灰阶 chroma 贴近目标灰阶 chroma
    loss_gray = pred_01.new_tensor(0.0)
    if torch.any(is_gray):
        chroma_p = lab_p[is_gray, 1:]
        chroma_t = lab_t[is_gray, 1:]
        loss_gray = torch.mean((chroma_p - chroma_t) ** 2) * preserve_gray

    # 能量分层约束：矩阵行和灰平衡锚定 1024 附近（防偏绿与 T_left 失真），8-Coef 锚定原厂安全区间，3D LUT 保持低范数平滑
    mat_q = aux["mat_q"]
    row_sums = torch.sum(mat_q, dim=1)
    loss_mat_bal = torch.mean(((row_sums - torch.mean(row_sums)) / 1024.0) ** 2) * 180.0
    loss_mat_sum = ((torch.mean(row_sums) - 1024.0) / 1024.0) ** 2 * 120.0
    if mono_mode in ("true_mono", "tinted_mono"):
        # 黑白/单色染色矩阵本身严格秩-1 归一化，跳过非对角惩罚
        loss_reg = loss_mat_bal + loss_mat_sum
    else:
        eye_mask = 1.0 - torch.eye(3, device=mat_q.device, dtype=mat_q.dtype)
        loss_mat_off = torch.mean(((mat_q * eye_mask) / 1024.0) ** 2) * mat_off_w
        loss_reg = loss_mat_bal + loss_mat_sum + loss_mat_off
    if use_coef8 and mono_mode not in ("true_mono", "tinted_mono"):
        coef_q = aux["coef_q"]
        if max_cross_eff > 32.0 and stock_coef8 is not None:
            # 完整原厂基准锚定模式：交叉项围绕原厂 stock_coef8[:4] (-30,-45,-107,+11) 温和正则，
            # 避免强行归零把原厂色相基准全部甩给 3x3 Matrix 导致矩阵畸变
            dc_cross = coef_q[:4] - stock_coef8[:4]
            loss_reg = loss_reg + torch.mean((dc_cross / 24.0) ** 2) * 0.06
        elif max_cross_eff > 0.0:
            c_cross = coef_q[:4]
            # 对受控释放的交叉耦合项施加幅度约束与相对象限连续性正则，避免 Cb=0/Cr=0 轴折痕
            loss_reg = loss_reg + torch.mean((c_cross / 16.0) ** 2) * 0.08
            sym_term = ((c_cross[0] - c_cross[2]) ** 2 + (c_cross[1] - c_cross[3]) ** 2) / (16.0 ** 2)
            loss_reg = loss_reg + sym_term * 0.06
        else:
            loss_reg = loss_reg + torch.mean((coef_q[:4] / 64.0) ** 2) * 0.02
        if stock_coef8 is not None:
            loss_reg = loss_reg + torch.mean(((coef_q[4:] - stock_coef8[4:]) / 64.0) ** 2) * 0.02
    if use_lut3d and mono_mode != "true_mono":
        lut_q = aux["lut_q"]
        eff_lap_w = (0.02 * lut_lap_w) if mono_mode == "tinted_mono" else lut_lap_w
        loss_reg = (
            loss_reg
            + compute_lut3d_laplacian(lut_q, node_weights=lut_lap_weights, split_tone_gray=split_tone_gray) * eff_lap_w
            + torch.mean((lut_q / 63.0) ** 2) * lut_norm_w
        )
        if mono_mode == "tinted_mono":
            # 防止暗部 iy=0 被拉偏泛红，施加轻量向 0 正则
            loss_reg = loss_reg + 0.02 * torch.mean((lut_q[0, 4, 4, 1:] / 16.0) ** 2)
        if lut_neutral_dy_penalty > 0.0:
            ndy = lut_q[:, 4, 4, 0]
            loss_reg = loss_reg + torch.mean((ndy / 4.0) ** 2) * float(lut_neutral_dy_penalty)

    total = loss_de + loss_rgb + loss_mono + loss_ec_smooth + loss_gray + loss_reg
    stats = {
        "total": float(total.item()),
        "de": float(loss_de.item()),
        "gray_c": float(torch.sqrt(torch.mean((lab_p[is_gray, 1:] - lab_t[is_gray, 1:]) ** 2) + 1e-6).item())
        if torch.any(is_gray)
        else 0.0,
    }
    return total, stats


def enforce_monotone_sub0_sub1(
    ec_sub1_y: np.ndarray,
    calib_data: dict[str, Any],
    sub1_exps: list[int] | None = None,
) -> tuple[list[int], list[int]]:
    """确保导出的 96 节点整数严格单调增 [0..65500]，并按等亮度物理映射派生 sub0_y96。"""
    y1 = np.clip(np.round(ec_sub1_y), 0, 65500).astype(np.int64)
    for i in range(1, 96):
        if y1[i] < y1[i - 1]:
            y1[i] = y1[i - 1]

    # 等亮度物理映射：求每个原厂 sub0 输出在原厂 sub1 曲线上的等效输入 x_eq，再取新 sub1(x_eq)
    # 保证 STOCK 恒等误差 == 0 LSB 且精准维持 +1.0 EV 与 k_sat 平台关系
    sr = calib_data["stock_reference"]
    eff_exps = list(sub1_exps) if sub1_exps is not None else list(sr["ec_sub1_exps"])
    x1_opt_full = build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], eff_exps)
    x1_stock_full = build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], sr["ec_sub1_exps"])
    y1_new_full = np.concatenate([[0.0], y1.astype(np.float64)])
    y1_stock_full = np.concatenate([[0.0], np.array(sr["ec_sub1_y96"], dtype=np.float64)])
    y0_stock = np.array(sr["ec_sub0_y96"], dtype=np.float64)
    x_eq = np.interp(y0_stock, y1_stock_full, x1_stock_full)
    y0 = np.clip(np.round(np.interp(x_eq, x1_opt_full, y1_new_full)), 0, 65500).astype(np.int64)
    for i in range(1, 96):
        if y0[i] < y0[i - 1]:
            y0[i] = y0[i - 1]
    return y0.tolist(), y1.tolist()


def pack_lut_word(dy: int, dcb: int, dcr: int) -> int:
    dy_c = max(-64, min(63, int(dy)))
    dcb_c = max(-64, min(63, int(dcb)))
    dcr_c = max(-64, min(63, int(dcr)))
    return ((dy_c & 0x7F) << 16) | ((dcb_c & 0x7F) << 8) | (dcr_c & 0x7F)


def _is_monochrome_mat3x3(photo_mat: list[int]) -> bool:
    """判断 Q10 3x3 矩阵三行通道权重是否近似重合（黑白/单色风格）。"""
    max_row_diff = max(
        max(abs(photo_mat[c] - photo_mat[3 + c]), abs(photo_mat[c] - photo_mat[6 + c]), abs(photo_mat[3 + c] - photo_mat[6 + c]))
        for c in range(3)
    )
    return max_row_diff <= 48


def blend_live_matrix(photo_mat: list[int], strength: float = 0.85) -> list[int]:
    """为 LiveView 生成温和低噪点的联动矩阵（黑白/单色直接复用拍照矩阵以免取景残留彩色）。"""
    if _is_monochrome_mat3x3(photo_mat):
        return list(photo_mat)
    ident = [1024, 0, 0, 0, 1024, 0, 0, 0, 1024]
    return [int(round(idv + (pv - idv) * strength)) for idv, pv in zip(ident, photo_mat)]


def blend_live_coef(photo_coef: list[int], stock_coef: list[int], strength: float = 0.95) -> list[int]:
    return [int(round(sv + (pv - sv) * strength)) for sv, pv in zip(stock_coef, photo_coef)]


def _run_stage3_wb_optimization(
    model: BionzLookForwardModel,
    recipe: dict[str, Any],
    x_in: torch.Tensor,
    tgt_day_t: torch.Tensor,
    tgt_warm_np: np.ndarray | None,
    sw_t: torch.Tensor,
    wb_telemetry: dict[str, Any],
    wb_reg: float = 0.02,
    steps_stage3_wb: int = 160,
    wb_targets_by_point: dict[str, np.ndarray] | None = None,
) -> dict[str, Any] | None:
    """方案 B Stage 3：冻结 6500K 基础参数，联合优化多色温 24-Coef dyn_d1/dyn_d2 并闭环择优。"""
    photo_mat = recipe["photo"]["mat3x3"]
    photo_coef = [int(v) for v in recipe["photo"]["coef8"]]
    if _is_monochrome_mat3x3(photo_mat) or _is_monochrome_targets(tgt_day_t.cpu().numpy()):
        return None

    samples = wb_telemetry.get("samples", [])
    if not samples:
        raise ValueError("wb_telemetry 缺少 samples 数组")

    pt_6500 = next(
        (p for p in samples if p.get("name") == "6500K" or (int(p.get("kelvin", 0)) == 6500 and int(p.get("gm_shift", 0)) == 0)),
        None,
    )
    if pt_6500 is None:
        raise ValueError("wb_telemetry 缺少 6500K 基准锚点")

    base_stock_coef = [int(v) for v in pt_6500["sampled_stock_coef"]]
    w_6500 = [int(v) for v in pt_6500["sampled_chroma_weights"]]
    corr_6500 = [int(v) for v in pt_6500["sampled_chroma_corr"]]

    d1_init, d2_init, ref_init, s_scale = compute_p1_dyn_chroma_params(photo_coef)

    # 同步冻结后的 6500K 整数参数到 model（兼容 opt_exps 切换后的参数）
    with torch.no_grad():
        exps_opt = list(recipe["ec_gamma"]["sub1_exps"])
        if exps_opt != model.ec_sub1_exps:
            model.set_ec_sub1_exps(exps_opt)
        mat_q_const = torch.tensor(photo_mat, dtype=torch.float32, device=x_in.device).view(3, 3)
        ec_q_const = torch.tensor(recipe["ec_gamma"]["sub1_y96"], dtype=torch.float32, device=x_in.device)
        lut_q_const = torch.tensor(recipe["lut3d"]["grid_deltas"], dtype=torch.float32, device=x_in.device).view(5, 9, 9, 3)
        ycc_pre_const = model.forward_to_pre_coef8(x_in, mat_q_const, ec_q_const)

    tgt_warm_t = (
        torch.from_numpy(np.asarray(tgt_warm_np, dtype=np.float32)).to(x_in.device)
        if tgt_warm_np is not None
        else None
    )

    wb_points: list[dict[str, Any]] = []
    for pt in samples:
        kelvin = float(pt["kelvin"])
        weights = [int(v) for v in pt["sampled_chroma_weights"]]
        corr = [int(v) for v in pt["sampled_chroma_corr"]]
        stock_coef = [int(v) for v in pt["sampled_stock_coef"]]
        delta_st = [stock_coef[i] - base_stock_coef[i] for i in range(8)]
        delta_st_scaled = [delta_st[i] * s_scale[i] for i in range(8)]

        pt_name = str(pt.get("name", f"{int(kelvin)}K"))
        if wb_targets_by_point is not None and pt_name in wb_targets_by_point:
            tgt_k = torch.from_numpy(np.asarray(wb_targets_by_point[pt_name], dtype=np.float32)).to(x_in.device)
            is_anchor_only = (weights == w_6500 and corr == corr_6500 and pt_name == "6500K")
        else:
            t_day = min(max((kelvin - 4100.0) / (5400.0 - 4100.0), 0.0), 1.0)
            tgt_k = tgt_day_t if tgt_warm_t is None else ((1.0 - t_day) * tgt_warm_t + t_day * tgt_day_t)
            is_anchor_only = (weights == w_6500 and corr == corr_6500 and (tgt_warm_t is None or t_day >= 1.0 - 1e-6))
        with torch.no_grad():
            lab_tgt_k = torch_srgb_to_lab(tgt_k)

        wb_points.append(
            {
                "name": pt_name,
                "kelvin": int(kelvin),
                "weights": weights,
                "corr": corr,
                "corr_t": torch.tensor(corr, dtype=torch.float32, device=x_in.device),
                "delta_st_scaled": delta_st_scaled,
                "delta_st_scaled_t": torch.tensor(delta_st_scaled, dtype=torch.float32, device=x_in.device),
                "tgt_k": tgt_k,
                "lab_tgt_k": lab_tgt_k,
                "is_anchor_only": is_anchor_only,
            }
        )

    @torch.no_grad()
    def _eval_int_wb(d1_i: list[int], d2_i: list[int], ref_i: list[int]) -> tuple[dict[str, float], float, int]:
        coef_65 = eval_dyn_coef8_int(photo_coef, corr_6500, w_6500, d1_i, d2_i, ref_i)
        drift_6500 = max(abs(a - b) for a, b in zip(coef_65, photo_coef))
        per_pt: dict[str, float] = {}
        vals: list[float] = []
        for p in wb_points:
            interp_i = eval_dyn_interp_int(d1_i, d2_i, p["weights"])
            coef_eff_k = [0] * 8
            for ch in range(8):
                delta_dyn = p["corr"][ch] + interp_i[ch] - ref_i[ch]
                delta_eff = float(delta_dyn) - p["delta_st_scaled"][ch]
                lo = -255 if ch < 4 else 0
                coef_eff_k[ch] = max(lo, min(255, round_i32_c(float(photo_coef[ch]) + delta_eff)))
            coef_t = torch.tensor(coef_eff_k, dtype=torch.float32, device=x_in.device)
            pred_k, _ = model.forward_from_coef8_ycc(ycc_pre_const, coef_t, lut_q_const, True, True)
            de = compute_delta_e_metrics(pred_k, p["tgt_k"])["de00_mean"]
            per_pt[p["name"]] = round(de, 4)
            vals.append(de)
        return per_pt, float(sum(vals) / max(1, len(vals))), drift_6500

    init_by_pt, init_mean, init_drift = _eval_int_wb(d1_init, d2_init, ref_init)

    # 若没有任何可产生梯度的非锚点样本（异常精简遥测表），直接返回 P1 基线对比
    active_pts = [p for p in wb_points if not p["is_anchor_only"]]
    if not active_pts:
        return {
            "accepted": False,
            "reason": "no_active_wb_points",
            "weighted_mean_p1": round(init_mean, 4),
            "weighted_mean_stage3": round(init_mean, 4),
            "drift_6500k_lsb": init_drift,
            "points": {k: {"p1_init": v, "stage3_opt": v} for k, v in init_by_pt.items()},
        }

    model.mat_q10.requires_grad_(False)
    model.ec_y96.requires_grad_(False)
    model.coef8.requires_grad_(False)
    model.lut3d_delta.requires_grad_(False)

    d1_param = nn.Parameter(torch.tensor(d1_init, dtype=torch.float32, device=x_in.device))
    d2_param = nn.Parameter(torch.tensor(d2_init, dtype=torch.float32, device=x_in.device))
    d1_init_t = torch.tensor(d1_init, dtype=torch.float32, device=x_in.device)
    d2_init_t = torch.tensor(d2_init, dtype=torch.float32, device=x_in.device)
    photo_coef_t = torch.tensor(photo_coef, dtype=torch.float32, device=x_in.device)
    corr_6500_t = torch.tensor(corr_6500, dtype=torch.float32, device=x_in.device)
    sw_sum = torch.sum(sw_t) + 1e-8

    r1_65, _w0_65, w1_65, w2_65, b_65 = [float(v) for v in w_6500]
    d1_lo_t = torch.clamp(d1_init_t - 12.0, -128.0, 127.0)
    d1_hi_t = torch.clamp(d1_init_t + 12.0, -128.0, 127.0)
    d2_lo_t = torch.clamp(d2_init_t - 12.0, -128.0, 127.0)
    d2_hi_t = torch.clamp(d2_init_t + 12.0, -128.0, 127.0)
    opt3 = torch.optim.Adam([d1_param, d2_param], lr=1.2)
    sch3 = torch.optim.lr_scheduler.CosineAnnealingLR(opt3, T_max=max(1, steps_stage3_wb), eta_min=0.05)

    for _ in range(max(1, steps_stage3_wb)):
        opt3.zero_grad()
        d1_c = torch.maximum(torch.minimum(d1_param, d1_hi_t), d1_lo_t)
        d2_c = torch.maximum(torch.minimum(d2_param, d2_hi_t), d2_lo_t)
        d1_q = ste_round_clamp(d1_c, -128.0, 127.0)
        d2_q = ste_round_clamp(d2_c, -128.0, 127.0)

        a_65 = ste_asr8(d1_q * r1_65)
        b_65_t = ste_asr8(d1_q * w2_65 + d2_q * w1_65)
        ref_q = corr_6500_t + ste_asr8((256.0 - b_65) * a_65 + b_65 * b_65_t)

        loss_pts = x_in.new_tensor(0.0)
        for p in active_pts:
            r1_k, _w0_k, w1_k, w2_k, b_k = [float(v) for v in p["weights"]]
            a_k = ste_asr8(d1_q * r1_k)
            b_k_t = ste_asr8(d1_q * w2_k + d2_q * w1_k)
            interp_k = ste_asr8((256.0 - b_k) * a_k + b_k * b_k_t)
            delta_eff_k = (p["corr_t"] + interp_k - ref_q) - p["delta_st_scaled_t"]
            coef_k = torch.cat(
                [
                    torch.clamp(photo_coef_t[:4] + delta_eff_k[:4], -255.0, 255.0),
                    torch.clamp(photo_coef_t[4:] + delta_eff_k[4:], 0.0, 255.0),
                ],
                dim=0,
            )
            pred_k, _ = model.forward_from_coef8_ycc(ycc_pre_const, coef_k, lut_q_const, True, True)
            lab_p = torch_srgb_to_lab(pred_k)
            de_k = differentiable_de00_loss(lab_p, p["lab_tgt_k"])
            loss_de_k = torch.sum(sw_t * de_k) / sw_sum
            loss_mse_k = F.mse_loss(pred_k, p["tgt_k"]) * 20.0
            loss_pts = loss_pts + loss_de_k + loss_mse_k

        loss_pts = loss_pts / float(len(active_pts))
        # 软约束 + 硬边界：防止 d1/d2 反向拉扯导致 FL_CoolWhite/3200K 相对 P1 漂移超过安全门禁 (<=20 LSB)
        d1_diff = d1_q - d1_init_t
        d2_diff = d2_q - d2_init_t
        fl_swing = torch.abs(d2_diff - d1_diff * (r1_65 / 256.0))
        loss_gate = torch.sum(F.relu(fl_swing - 18.0) ** 2) * 0.5
        loss_reg = wb_reg * (
            torch.mean((d1_diff / 12.0) ** 2)
            + torch.mean((d2_diff / 12.0) ** 2)
        ) + loss_gate
        total3 = loss_pts + loss_reg
        total3.backward()
        opt3.step()
        sch3.step()
        with torch.no_grad():
            d1_param.copy_(torch.maximum(torch.minimum(d1_param, d1_hi_t), d1_lo_t))
            d2_param.copy_(torch.maximum(torch.minimum(d2_param, d2_hi_t), d2_lo_t))

    with torch.no_grad():
        d1_cand = [
            max(-128, min(127, max(d1_init[i] - 12, min(d1_init[i] + 12, int(round(v))))))
            for i, v in enumerate(d1_param.cpu().numpy().tolist())
        ]
        d2_cand = [
            max(-128, min(127, max(d2_init[i] - 12, min(d2_init[i] + 12, int(round(v))))))
            for i, v in enumerate(d2_param.cpu().numpy().tolist())
        ]
        interp_65 = eval_dyn_interp_int(d1_cand, d2_cand, w_6500)
        ref_cand = [int(corr_6500[i] + interp_65[i]) for i in range(8)]

    # 7 色温点安全硬门禁：相对 P1 物理基准的额外温漂偏移 <= 20 LSB（防止 3200K/荧光灯下黄轴 c[5] 暴涨或交叉项破界）
    c65_cand = eval_dyn_coef8_int(photo_coef, corr_6500, w_6500, d1_cand, d2_cand, ref_cand)
    c65_p1 = eval_dyn_coef8_int(photo_coef, corr_6500, w_6500, d1_init, d2_init, ref_init)
    max_drift_vs_p1 = 0
    max_drift_vs_stock = 0
    for pt in samples:
        pt_corr = [int(v) for v in pt["sampled_chroma_corr"]]
        pt_w = [int(v) for v in pt["sampled_chroma_weights"]]
        ck = eval_dyn_coef8_int(photo_coef, pt_corr, pt_w, d1_cand, d2_cand, ref_cand)
        ck_p1 = eval_dyn_coef8_int(photo_coef, pt_corr, pt_w, d1_init, d2_init, ref_init)
        st_k = [int(v) for v in pt["sampled_stock_coef"]]
        for ch in range(8):
            drift_p1 = abs((ck[ch] - c65_cand[ch]) - (ck_p1[ch] - c65_p1[ch]))
            if drift_p1 > max_drift_vs_p1:
                max_drift_vs_p1 = drift_p1
            drift_st = abs((ck[ch] - st_k[ch]) - (c65_cand[ch] - base_stock_coef[ch]))
            if drift_st > max_drift_vs_stock:
                max_drift_vs_stock = drift_st

    opt_by_pt, opt_mean, opt_drift = _eval_int_wb(d1_cand, d2_cand, ref_cand)
    safety_ok = (max_drift_vs_p1 <= 20)
    accepted = safety_ok and (opt_drift <= 1) and (opt_mean < init_mean - 1e-4)

    if accepted:
        recipe["dyn_chroma"] = {
            "d1": d1_cand,
            "d2": d2_cand,
            "ref_offset": ref_cand,
        }

    return {
        "accepted": bool(accepted),
        "safety_gate_ok": bool(safety_ok),
        "max_drift_vs_p1_lsb": int(max_drift_vs_p1),
        "max_drift_vs_stock_lsb": int(max_drift_vs_stock),
        "weighted_mean_p1": round(init_mean, 4),
        "weighted_mean_stage3": round(opt_mean if accepted else init_mean, 4),
        "candidate_mean_stage3": round(opt_mean, 4),
        "drift_6500k_lsb": int(opt_drift if accepted else init_drift),
        "points": {
            k: {
                "p1_init": init_by_pt[k],
                "stage3_opt": opt_by_pt[k] if accepted else init_by_pt[k],
                "stage3_candidate": opt_by_pt[k],
            }
            for k in init_by_pt
        },
    }


def train_look(
    src_np: np.ndarray,
    tgt_np: np.ndarray,
    is_gray_np: np.ndarray,
    calib_data: dict[str, Any],
    name: str,
    source_meta: dict[str, Any],
    steps_stage1: int = 350,
    steps_stage2_coef: int = 250,
    steps_stage2_joint: int = 600,
    preserve_gray: float = 0.08,
    matrix_mul: bool = True,
    max_cross: int = -1,
    auto_cross: bool = True,
    auto_ec_exps: bool = True,
    strip_stock_lut: bool = False,
    sample_weights_np: np.ndarray | None = None,
    skin_weight: float = 2.0,
    lut_lap_w: float = 0.008,
    lut_norm_w: float = 0.025,
    mat_off_w: float = 6.0,
    hdr_headroom_ev: float = 0.0,
    use_measured_coef_denom: bool = True,
    steps_stage2_live: int = 60,
    wb_telemetry: dict[str, Any] | None = None,
    tgt_warm_np: np.ndarray | None = None,
    wb_reg: float = 0.02,
    steps_stage3_wb: int = 160,
    x_in_override: np.ndarray | None = None,
    wb_targets_by_point: dict[str, np.ndarray] | None = None,
    mono_mode: str = "auto",
    tail_mode: str = "auto",
    lut_iy3_max_dy: float = 63.0,
    lut_neutral_dy_max: float | None = None,
    split_tone_gray: bool = False,
    fade_ec_relax: bool = False,
    gray_loss_boost: float = 1.0,
    tinted_mono_max_c: float = 63.0,
    tinted_mono_iy4_max_c: float = 0.0,
) -> tuple[dict[str, Any], np.ndarray]:
    hdr_headroom_ev = min(max(float(hdr_headroom_ev), 0.0), 1.0)
    if mono_mode not in ("auto", "color", "true_mono", "tinted_mono"):
        raise ValueError(f"不支持的 mono_mode: {mono_mode}")
    if tail_mode not in ("auto", "flat_4096", "hdr_rolloff"):
        raise ValueError(f"不支持的 tail_mode: {tail_mode}")

    eff_mono_mode = mono_mode
    if eff_mono_mode == "auto":
        eff_mono_mode = "color"

    if int(max_cross) < 0:
        src_clip = np.clip(np.asarray(src_np, dtype=np.float64), 0.0, 1.0)
        near_identity = float(np.mean(np.abs(np.asarray(tgt_np, dtype=np.float64) - src_clip))) < 0.015
        if auto_cross and not near_identity and eff_mono_mode == "color" and not _is_monochrome_targets(tgt_np):
            max_cross_val = 24
        else:
            max_cross_val = 0
    else:
        if int(max_cross) > 127:
            raise ValueError(f"max_cross 必须在 [-1, 127] 内，实际收到: {max_cross}")
        max_cross_val = int(max_cross)

    if eff_mono_mode in ("true_mono", "tinted_mono"):
        max_cross_val = 0

    torch.manual_seed(42)
    model = BionzLookForwardModel(
        calib_data,
        max_cross=float(max_cross_val),
        matrix_mul=matrix_mul,
        use_measured_coef_denom=use_measured_coef_denom,
    )
    model.set_v3_constraints(
        mono_mode=eff_mono_mode,
        lut_iy3_max_dy=lut_iy3_max_dy,
        lut_neutral_dy_max=lut_neutral_dy_max,
        tinted_mono_max_c=tinted_mono_max_c,
        tinted_mono_iy4_max_c=tinted_mono_iy4_max_c,
    )
    hdr_headroom_ev = min(max(float(hdr_headroom_ev), 0.0), 1.0)
    if int(max_cross) < 0 and eff_mono_mode == "color":
        # 自动受控模式从零交叉偏色出发，由 Stage 2a 仅按目标色偏需要逐步打开，防止原厂默认 -30/-45/-107 截断残留
        with torch.no_grad():
            model.coef8[:4].zero_()

    if x_in_override is not None:
        x_in_np = np.clip(np.asarray(x_in_override, dtype=np.float32), 0.0, 8192.0)
    else:
        x_in_np = model.srgb_to_pre_ec_linear(
            src_np,
            strip_stock_lut=strip_stock_lut,
            hdr_headroom_ev=hdr_headroom_ev,
        )
    has_hdr_samples = bool(np.any(x_in_np > 4096.5))
    if has_hdr_samples:
        # 离开 stock 65500 钳位平台以激活 PyTorch torch.clamp 对第 9 段 79..95 节点的梯度回传
        with torch.no_grad():
            y78 = float(model.ec_y96[78].item())
            lo_hi = min(65490.0, max(y78 + 20.0, 65050.0))
            ramp = np.linspace(lo_hi, 65495.0, 17, dtype=np.float32)
            model.ec_y96[79:].copy_(torch.from_numpy(ramp))

    x_in = torch.from_numpy(x_in_np)
    tgt_t = torch.from_numpy(tgt_np)
    gray_t = torch.from_numpy(is_gray_np)
    if sample_weights_np is None:
        sample_weights_np = build_memory_color_weights(src_np, is_gray_np, skin_boost=skin_weight)
    sw_arr = np.asarray(sample_weights_np, dtype=np.float32).copy()
    if gray_loss_boost > 1.0 and np.any(is_gray_np):
        sw_arr[is_gray_np] *= float(gray_loss_boost)
    sw_t = torch.from_numpy(sw_arr)

    loss_kw = {
        "preserve_gray": preserve_gray,
        "stock_coef8": model.stock_coef8_t,
        "sample_weights": sw_t,
        "lut_lap_w": lut_lap_w,
        "lut_norm_w": lut_norm_w,
        "mat_off_w": mat_off_w,
        "max_cross_eff": float(max_cross_val),
        "lut_lap_weights": model.lut3d_lap_weights,
        "split_tone_gray": bool(split_tone_gray),
        "fade_ec_relax": bool(fade_ec_relax),
        "mono_mode": eff_mono_mode,
        "lut_neutral_dy_penalty": 0.45 if lut_neutral_dy_max is not None else 0.0,
    }

    # ---------- Stage 1: 全局 Matrix + 96-knot EC_Gamma (保持原厂 Coef8 饱和基准；mono 模式仅学秩-1 logits + EC_Gamma) ----------
    model.coef8.requires_grad_(False)
    model.lut3d_delta.requires_grad_(False)
    model.tinted_mono_y_chroma.requires_grad_(False)
    if eff_mono_mode in ("true_mono", "tinted_mono"):
        model.mat_q10.requires_grad_(False)
        model.mono_w_logits.requires_grad_(True)
        opt1 = torch.optim.Adam(
            [
                {"params": [model.mono_w_logits], "lr": 0.06},
                {"params": [model.ec_y96], "lr": 25.0},
            ]
        )
    else:
        model.mono_w_logits.requires_grad_(False)
        opt1 = torch.optim.Adam([model.mat_q10, model.ec_y96], lr=25.0)
    sch1 = torch.optim.lr_scheduler.CosineAnnealingLR(opt1, T_max=max(1, steps_stage1), eta_min=0.005 if eff_mono_mode in ("true_mono", "tinted_mono") else 2.0)
    for _ in range(steps_stage1):
        opt1.zero_grad()
        pred, aux = model(x_in, use_coef8=True, use_lut3d=False)
        loss, _ = compute_loss(pred, tgt_t, gray_t, aux, True, False, **loss_kw)
        loss.backward()
        opt1.step()
        sch1.step()

    # ---------- Stage 2 + 整型真值导出闭环辅助（支持候选 exps 无退步择优） ----------
    def _run_stage2_and_export() -> tuple[dict[str, Any], np.ndarray]:
        if eff_mono_mode in ("true_mono", "tinted_mono"):
            model.mat_q10.requires_grad_(False)
            model.coef8.requires_grad_(False)
            model.lut3d_delta.requires_grad_(False)
            model.mono_w_logits.requires_grad_(True)
            if eff_mono_mode == "tinted_mono":
                model.tinted_mono_y_chroma.requires_grad_(True)
                opt2b = torch.optim.Adam(
                    [
                        {"params": [model.tinted_mono_y_chroma], "lr": 0.45},
                        {"params": [model.mono_w_logits], "lr": 0.02},
                        {"params": [model.ec_y96], "lr": 8.0},
                    ]
                )
            else:
                model.tinted_mono_y_chroma.requires_grad_(False)
                opt2b = torch.optim.Adam(
                    [
                        {"params": [model.mono_w_logits], "lr": 0.02},
                        {"params": [model.ec_y96], "lr": 8.0},
                    ]
                )
            sch2b = torch.optim.lr_scheduler.CosineAnnealingLR(opt2b, T_max=max(1, steps_stage2_joint), eta_min=0.05)
            for _ in range(steps_stage2_joint):
                opt2b.zero_grad()
                pred, aux = model(x_in, use_coef8=True, use_lut3d=(eff_mono_mode == "tinted_mono"))
                loss, _ = compute_loss(pred, tgt_t, gray_t, aux, True, (eff_mono_mode == "tinted_mono"), **loss_kw)
                loss.backward()
                opt2b.step()
                sch2b.step()
        else:
            model.coef8.requires_grad_(True)
            model.lut3d_delta.requires_grad_(False)
            opt2a = torch.optim.Adam(
                [
                    {"params": [model.coef8], "lr": 1.2},
                    {"params": [model.mat_q10], "lr": 3.0},
                    {"params": [model.ec_y96], "lr": 12.0},
                ]
            )
            for _ in range(steps_stage2_coef):
                opt2a.zero_grad()
                pred, aux = model(x_in, use_coef8=True, use_lut3d=False)
                loss, _ = compute_loss(pred, tgt_t, gray_t, aux, True, False, **loss_kw)
                loss.backward()
                opt2a.step()
                with torch.no_grad():
                    model.coef8[:4].clamp_(-float(max_cross_val), float(max_cross_val))

            model.lut3d_delta.requires_grad_(True)
            opt2b = torch.optim.Adam(
                [
                    {"params": [model.lut3d_delta], "lr": 0.45},
                    {"params": [model.coef8], "lr": 0.35},
                    {"params": [model.mat_q10], "lr": 1.5},
                    {"params": [model.ec_y96], "lr": 6.0},
                ]
            )
            sch2b = torch.optim.lr_scheduler.CosineAnnealingLR(opt2b, T_max=max(1, steps_stage2_joint), eta_min=0.05)
            for _ in range(steps_stage2_joint):
                opt2b.zero_grad()
                pred, aux = model(x_in, use_coef8=True, use_lut3d=True)
                loss, _ = compute_loss(pred, tgt_t, gray_t, aux, True, True, **loss_kw)
                loss.backward()
                opt2b.step()
                sch2b.step()
                with torch.no_grad():
                    model.coef8[:4].clamp_(-float(max_cross_val), float(max_cross_val))

        with torch.no_grad():
            pred_qat, aux = model(x_in, use_coef8=True, use_lut3d=True)
            qat_metrics = compute_delta_e_metrics(pred_qat, tgt_t)
            qat_de = qat_metrics["de76_mean"]
            qat_de00 = qat_metrics["de00_mean"]
            photo_mat = [int(round(v)) for v in torch.clamp(aux["mat_q"], -4096, 4096).cpu().numpy().ravel()]
            photo_coef = [int(round(v)) for v in aux["coef_q"].cpu().numpy().ravel()]
            ec_q_np = aux["ec_q"].cpu().numpy().copy()
            if tail_mode == "flat_4096":
                x_phys_cur = model.ec_x1.cpu().numpy()[1:]
                idx_4096 = next((k for k, xv in enumerate(x_phys_cur) if xv >= 4095.5), 79)
                # 正常白点目标（灰阶最高 >= 0.985）收敛到 65500，压白复古风格（如 SH/IN/Hasselblad）保留其目标平台
                if np.any(is_gray_np) and float(np.max(tgt_np[is_gray_np])) >= 0.985 and ec_q_np[idx_4096] >= 61500.0:
                    ec_q_np[idx_4096:] = 65500.0
                else:
                    ec_q_np[idx_4096:] = ec_q_np[idx_4096]
            y0_list, y1_list = enforce_monotone_sub0_sub1(
                ec_q_np, calib_data, sub1_exps=model.ec_sub1_exps
            )
            lut_grid = np.clip(np.round(aux["lut_q"].cpu().numpy()), -64, 63).astype(np.int64)
            if eff_mono_mode == "true_mono":
                photo_coef = [0] * 8
                lut_grid[:] = 0
            elif eff_mono_mode == "tinted_mono":
                photo_coef = [0] * 8
                lut_grid[:, :, :, 0] = 0
                if tinted_mono_iy4_max_c <= 0.0:
                    lut_grid[4, :, :, 1:] = 0
                else:
                    c4_lim_i = int(round(max(0.0, min(63.0, tinted_mono_iy4_max_c))))
                    lut_grid[4, :, :, 1:] = np.clip(lut_grid[4, :, :, 1:], -c4_lim_i, c4_lim_i)
            else:
                lut_grid[0, :, :, 0] = np.clip(lut_grid[0, :, :, 0], -2, 63)
                lut_grid[3, :, :, 0] = np.clip(lut_grid[3, :, :, 0], -64, int(round(lut_iy3_max_dy)))
                lut_grid[4, :, :, 0] = np.clip(lut_grid[4, :, :, 0], -64, 0)
                if lut_neutral_dy_max is not None:
                    nlim_i = int(round(lut_neutral_dy_max))
                    ndy_lo_i = max(-8, -nlim_i - 4)
                    lut_grid[4, 3:6, 3:6, 0] = np.clip(lut_grid[4, 3:6, 3:6, 0], ndy_lo_i, 0)
                    lut_grid[4, 4, 4, 0] = np.clip(lut_grid[4, 4, 4, 0], max(-4, -nlim_i), 0)
                    for iy_i in range(4):
                        lo_i = max(-2, -nlim_i) if iy_i == 0 else -nlim_i
                        hi_i = min(nlim_i, int(round(lut_iy3_max_dy))) if iy_i == 3 else nlim_i
                        lut_grid[iy_i, 4, 4, 0] = np.clip(lut_grid[iy_i, 4, 4, 0], lo_i, hi_i)
                else:
                    lut_grid[4, 3:6, 3:6, 0] = np.clip(lut_grid[4, 3:6, 3:6, 0], -10, 0)
                    lut_grid[4, 4, 4, 0] = np.clip(lut_grid[4, 4, 4, 0], -8, 0)

            model.mat_q10.copy_(torch.tensor(photo_mat, dtype=torch.float32).view(3, 3))
            model.ec_y96.copy_(torch.tensor(y1_list, dtype=torch.float32))
            model.coef8.copy_(torch.tensor(photo_coef, dtype=torch.float32))
            model.lut3d_delta.copy_(torch.tensor(lut_grid, dtype=torch.float32))
            if eff_mono_mode in ("true_mono", "tinted_mono"):
                # 使用真实导出整数 mat_q/coef_q/lut_q 前向校验（绕过 logits 重建避免微小浮点差）
                ycc_pre_chk = model.forward_to_pre_coef8(x_in, model.mat_q10, model.ec_y96)
                pred_int, _ = model.forward_from_coef8_ycc(ycc_pre_chk, model.coef8, model.lut3d_delta, True, True)
            else:
                pred_int, _ = model(x_in, use_coef8=True, use_lut3d=True)
            int_metrics = compute_delta_e_metrics(pred_int, tgt_t)
            quant_de = int_metrics["de76_mean"]
            quant_de00 = int_metrics["de00_mean"]
            lab_int = torch_srgb_to_lab(pred_int)
            lab_tgt = torch_srgb_to_lab(tgt_t)
            gray_max_chroma = (
                float(torch.max(torch.sqrt(torch.sum((lab_int[gray_t, 1:] - lab_tgt[gray_t, 1:]) ** 2, dim=-1) + 1e-6)).item())
                if torch.any(gray_t)
                else 0.0
            )

        perm = model.lut3d_perm
        hw_words = [0] * 405
        grid_deltas: list[list[int]] = []
        for iy in range(5):
            for icb in range(9):
                for icr in range(9):
                    idx = iy * 81 + icb * 9 + icr
                    dy, dcb, dcr = int(lut_grid[iy, icb, icr, 0]), int(lut_grid[iy, icb, icr, 1]), int(lut_grid[iy, icb, icr, 2])
                    grid_deltas.append([dy, dcb, dcr])
                    hw_words[perm[idx]] = pack_lut_word(dy, dcb, dcr)

        # ---------- Stage 2c: LiveView 与 Photo 所见即所得闭环对齐 ----------
        ident = [1024, 0, 0, 0, 1024, 0, 0, 0, 1024]
        mat_dev = max(abs(pv - idv) for pv, idv in zip(photo_mat, ident))
        if eff_mono_mode in ("true_mono", "tinted_mono") or _is_monochrome_mat3x3(photo_mat) or _is_monochrome_targets(tgt_np) or mat_dev <= 160:
            live_mat = list(photo_mat)
            live_coef = list(photo_coef)
            pred_live_int = pred_int
        else:
            live_mat = blend_live_matrix(photo_mat, 0.90)
            live_coef_blend = blend_live_coef(photo_coef, model.stock_coef8, 0.95)
            for i in range(4):
                live_coef_blend[i] = max(-max_cross_val, min(max_cross_val, int(live_coef_blend[i])))

            with torch.no_grad():
                photo_mat_bak = model.mat_q10.detach().clone()
                photo_coef_bak = model.coef8.detach().clone()
                pred_photo_ref = pred_int.detach()
                lab_photo_ref = torch_srgb_to_lab(pred_photo_ref).detach()
                model.mat_q10.copy_(torch.tensor(live_mat, dtype=torch.float32).view(3, 3))

                c_init = [float(v) for v in photo_coef]
                if max_cross_val > 0:
                    lim_in = float(max_cross_val) - 0.02
                    for i in range(4):
                        c_init[i] = max(-lim_in, min(lim_in, c_init[i]))
                else:
                    for i in range(4):
                        c_init[i] = 0.0
                model.coef8.copy_(torch.tensor(c_init, dtype=torch.float32))

            model.mat_q10.requires_grad_(False)
            model.ec_y96.requires_grad_(False)
            model.lut3d_delta.requires_grad_(False)
            model.coef8.requires_grad_(True)
            opt2c = torch.optim.Adam([model.coef8], lr=0.8)
            for _ in range(max(1, int(steps_stage2_live))):
                opt2c.zero_grad()
                pred_live, aux_live = model(x_in, use_coef8=True, use_lut3d=True)
                lab_live = torch_srgb_to_lab(pred_live)
                loss_de00 = torch.mean(differentiable_de00_loss(lab_live, lab_photo_ref))
                loss_mse = F.mse_loss(pred_live, pred_photo_ref) * 20.0
                loss_live = loss_de00 + loss_mse
                if max_cross_val > 0:
                    cc_l = aux_live["coef_q"][:4]
                    sym_l = ((cc_l[0] - cc_l[2]) ** 2 + (cc_l[1] - cc_l[3]) ** 2) / (16.0 ** 2)
                    loss_live = loss_live + sym_l * 0.04
                loss_live.backward()
                opt2c.step()
                with torch.no_grad():
                    model.coef8[:4].clamp_(-float(max_cross_val), float(max_cross_val))
                    model.coef8[4:].clamp_(1.0, 255.0)

            with torch.no_grad():
                live_coef_opt = [int(round(v)) for v in ste_round_clamp(model.coef8, -float(max_cross_val), 255.0).cpu().numpy().ravel()]
                for i in range(4):
                    live_coef_opt[i] = max(-max_cross_val, min(max_cross_val, int(live_coef_opt[i])))
                for i in range(4, 8):
                    live_coef_opt[i] = max(0, min(255, int(live_coef_opt[i])))

                model.coef8.copy_(torch.tensor(live_coef_opt, dtype=torch.float32))
                pred_opt, _ = model(x_in, use_coef8=True, use_lut3d=True)
                de00_opt = compute_delta_e_metrics(pred_opt, pred_photo_ref)["de00_mean"]

                model.coef8.copy_(torch.tensor(live_coef_blend, dtype=torch.float32))
                pred_blend, _ = model(x_in, use_coef8=True, use_lut3d=True)
                de00_blend = compute_delta_e_metrics(pred_blend, pred_photo_ref)["de00_mean"]

                if de00_opt <= de00_blend:
                    live_coef = live_coef_opt
                    pred_live_int = pred_opt
                else:
                    live_coef = live_coef_blend
                    pred_live_int = pred_blend
                de00_live_90 = compute_delta_e_metrics(pred_live_int, pred_photo_ref)["de00_mean"]

            # 若 0.90 blend 后 LiveView 差异仍 > 0.55，依次尝试 0.96 与直接复用 photo 参数
            if de00_live_90 > 0.55:
                live_mat_96 = blend_live_matrix(photo_mat, 0.96)
                with torch.no_grad():
                    model.mat_q10.copy_(torch.tensor(live_mat_96, dtype=torch.float32).view(3, 3))
                    model.coef8.copy_(torch.tensor(c_init, dtype=torch.float32))
                model.mat_q10.requires_grad_(False)
                model.ec_y96.requires_grad_(False)
                model.lut3d_delta.requires_grad_(False)
                model.coef8.requires_grad_(True)
                opt2c_96 = torch.optim.Adam([model.coef8], lr=0.8)
                for _ in range(max(1, int(steps_stage2_live))):
                    opt2c_96.zero_grad()
                    pl96, al96 = model(x_in, use_coef8=True, use_lut3d=True)
                    ll96 = torch.mean(differentiable_de00_loss(torch_srgb_to_lab(pl96), lab_photo_ref)) + F.mse_loss(pl96, pred_photo_ref) * 20.0
                    if max_cross_val > 0:
                        cc96 = al96["coef_q"][:4]
                        ll96 = ll96 + (((cc96[0] - cc96[2]) ** 2 + (cc96[1] - cc96[3]) ** 2) / (16.0 ** 2)) * 0.04
                    ll96.backward()
                    opt2c_96.step()
                    with torch.no_grad():
                        model.coef8[:4].clamp_(-float(max_cross_val), float(max_cross_val))
                        model.coef8[4:].clamp_(1.0, 255.0)
                with torch.no_grad():
                    lc96 = [int(round(v)) for v in ste_round_clamp(model.coef8, -float(max_cross_val), 255.0).cpu().numpy().ravel()]
                    for i in range(4):
                        lc96[i] = max(-max_cross_val, min(max_cross_val, int(lc96[i])))
                    for i in range(4, 8):
                        lc96[i] = max(0, min(255, int(lc96[i])))
                    model.coef8.copy_(torch.tensor(lc96, dtype=torch.float32))
                    pred_96, _ = model(x_in, use_coef8=True, use_lut3d=True)
                    if compute_delta_e_metrics(pred_96, pred_photo_ref)["de00_mean"] <= 0.55:
                        live_mat = live_mat_96
                        live_coef = lc96
                        pred_live_int = pred_96
                    else:
                        live_mat = list(photo_mat)
                        live_coef = list(photo_coef)
                        pred_live_int = pred_int

            with torch.no_grad():
                model.mat_q10.copy_(photo_mat_bak)
                model.coef8.copy_(photo_coef_bak)

        live_photo_metrics = compute_delta_e_metrics(pred_live_int, pred_int)

        sr = calib_data["stock_reference"]
        recipe = {
            "schema_version": 1,
            "format": "zvp-color-look-v1",
            "license": "GPL-3.0-or-later",
            "name": name,
            "source": source_meta,
            "channels": {
                "matrix": True,
                "coef8": True,
                "gamma96": True,
                "lut3d": True,
            },
            "flags": {
                "matrix_mul": bool(matrix_mul),
                "force_lut_write": False,
                "strip_stock_lut": bool(strip_stock_lut),
            },
            "photo": {
                "mat3x3": photo_mat,
                "coef8": photo_coef,
            },
            "live": {
                "mat3x3": live_mat,
                "coef8": live_coef,
            },
            "ec_gamma": {
                "active_subtable": "sub1",
                "sub0_y96": y0_list,
                "sub1_y96": y1_list,
                "sub0_exps": sr["ec_sub0_exps"],
                "sub1_exps": list(model.ec_sub1_exps),
            },
            "lut3d": {
                "dims": [5, 9, 9],
                "blend_y": 32,
                "blend_c": 32,
                "mode_flag": 1,
                "bypass_hi": 0,
                "grid_deltas": grid_deltas,
                "hw_words_permuted": hw_words,
            },
            "metrics": {
                "qat_mean_delta_e76": round(qat_de, 4),
                "quantized_mean_delta_e76": round(quant_de, 4),
                "quant_drop_delta_e76": round(abs(quant_de - qat_de), 5),
                "qat_mean_delta_e00": round(qat_de00, 4),
                "quantized_mean_delta_e00": round(quant_de00, 4),
                "quantized_median_delta_e00": round(int_metrics["de00_median"], 4),
                "quantized_p95_delta_e00": round(int_metrics["de00_p95"], 4),
                "quant_drop_delta_e00": round(abs(quant_de00 - qat_de00), 5),
                "live_vs_photo_mean_delta_e00": round(live_photo_metrics["de00_mean"], 4),
                "live_vs_photo_p95_delta_e00": round(live_photo_metrics["de00_p95"], 4),
                "gray_max_chroma_diff": round(gray_max_chroma, 4),
                "effective_max_cross": int(max_cross_val),
                "coef_denom_cb2cr": round(model.s_cb2cr, 3),
                "coef_denom_cr2cb": round(model.s_cr2cb, 3),
                "hdr_headroom_ev": round(float(hdr_headroom_ev), 3),
                "coef8_cross_used": [int(v) for v in photo_coef[:4]],
                "ec_sub1_exps_optimized": list(model.ec_sub1_exps),
                "monotone_ok": all(y1_list[i] >= y1_list[i - 1] for i in range(1, 96)),
                "hardware_bounds_ok": (
                    all(-255 <= v <= 255 for v in photo_coef[:4])
                    and all(-max_cross_val <= v <= max_cross_val for v in photo_coef[:4])
                    and all(-255 <= v <= 255 for v in live_coef[:4])
                    and all(-max_cross_val <= v <= max_cross_val for v in live_coef[:4])
                    and all(0 <= v <= 255 for v in photo_coef[4:])
                    and all(-64 <= v <= 63 for trip in grid_deltas for v in trip)
                    and all(0 <= v <= 65500 for v in y1_list)
                ),
            },
        }
        return recipe, pred_int.cpu().numpy()

    # 保存 Stage 1 状态快照：始终跑原厂 exps 基准，再闭环实测 DP 候选 exps 择优（严格零退步）
    stock_exps = list(model.ec_sub1_exps)
    s1_state = {k: v.detach().clone() for k, v in model.state_dict().items()}
    opt_exps = list(stock_exps)
    if auto_ec_exps:
        sr = calib_data["stock_reference"]
        with torch.no_grad():
            if eff_mono_mode in ("true_mono", "tinted_mono"):
                w_s1 = torch.softmax(model.mono_w_logits, dim=0)
                m_srgb_s1 = w_s1.unsqueeze(0).expand(3, 3)
                m_rel_s1 = torch.matmul(torch.matmul(model.t_mat_inv, m_srgb_s1), model.t_mat)
            else:
                mat_q_s1 = ste_round_clamp(model.mat_q10, -4096.0, 4096.0)
                m_cmd_s1 = mat_q_s1 / 1024.0
                m_rel_s1 = m_cmd_s1 if model.matrix_mul else torch.matmul(m_cmd_s1, model.stock_mat_inv)
            m_eff_s1 = torch.matmul(torch.matmul(model.t_mat, m_rel_s1), model.t_mat_inv)
            x_s1_np = torch.clamp(x_in @ m_eff_s1.T, 0.0, float(model.ec_x1[-1].item())).cpu().numpy().ravel()
        opt_exps, _, _ = optimize_ec_sub1_exps(
            sr["ec_seg_start"],
            sr["ec_seg_width"],
            stock_exps,
            model.ec_y96.detach().cpu().numpy(),
            x_samples=x_s1_np,
        )

    torch.manual_seed(42)
    best_recipe, best_pred = _run_stage2_and_export()

    if auto_ec_exps and opt_exps != stock_exps:
        model.load_state_dict(s1_state)
        model.ec_sub1_exps = list(stock_exps)
        model.set_ec_sub1_exps(opt_exps)
        torch.manual_seed(42)
        cand_recipe, cand_pred = _run_stage2_and_export()

        ms = best_recipe["metrics"]
        mc = cand_recipe["metrics"]
        score_stock = ms["quantized_mean_delta_e00"] + 0.15 * ms["quantized_p95_delta_e00"]
        score_cand = mc["quantized_mean_delta_e00"] + 0.15 * mc["quantized_p95_delta_e00"]
        if (
            mc["monotone_ok"]
            and mc["hardware_bounds_ok"]
            and mc["quantized_mean_delta_e00"] <= ms["quantized_mean_delta_e00"]
            and score_cand < score_stock
        ):
            best_recipe, best_pred = cand_recipe, cand_pred

    if wb_telemetry is not None and eff_mono_mode == "color":
        wb_report = _run_stage3_wb_optimization(
            model=model,
            recipe=best_recipe,
            x_in=x_in,
            tgt_day_t=tgt_t,
            tgt_warm_np=tgt_warm_np,
            sw_t=sw_t,
            wb_telemetry=wb_telemetry,
            wb_reg=wb_reg,
            steps_stage3_wb=steps_stage3_wb,
            wb_targets_by_point=wb_targets_by_point,
        )
        if wb_report is not None:
            best_recipe["metrics"]["wb_de00_by_point"] = wb_report

    return best_recipe, best_pred


def render_preview_comparison(src_np: np.ndarray, tgt_np: np.ndarray, pred_np: np.ndarray, out_png: Path) -> None:
    """渲染对比预览网格（前 64 个色块：上左=输入, 上右=目标LUT, 下=硬件量化模拟）。"""
    n_show = min(64, len(src_np))
    cols, rows = 8, (n_show + 7) // 8
    cell = 56
    pad = 8
    w = cols * cell + pad * 2
    h = rows * cell + pad * 2 + 28
    img = Image.new("RGB", (w, h), (26, 26, 26))
    draw = ImageDraw.Draw(img)
    draw.text((pad, 6), "Top-L: Input | Top-R: Target | Bottom: ZV-E10 HW Sim", fill=(230, 230, 230))
    for i in range(n_show):
        r, c = i // cols, i % cols
        x0 = pad + c * cell + 3
        y0 = pad + 26 + r * cell + 3
        bw = cell - 6
        bh = (cell - 6) // 2
        s = tuple(int(np.clip(round(v * 255), 0, 255)) for v in src_np[i])
        t = tuple(int(np.clip(round(v * 255), 0, 255)) for v in tgt_np[i])
        p = tuple(int(np.clip(round(v * 255), 0, 255)) for v in pred_np[i])
        draw.rectangle([x0, y0, x0 + bw // 2, y0 + bh], fill=s)
        draw.rectangle([x0 + bw // 2, y0, x0 + bw, y0 + bh], fill=t)
        draw.rectangle([x0, y0 + bh, x0 + bw, y0 + bw], fill=p)
    out_png.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_png)


def main() -> int:
    parser = argparse.ArgumentParser(description="ZV-E10 Phase 2 优化版离线色彩滤镜训练器")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--cube", type=Path, help="输入 .cube 3D LUT 路径")
    group.add_argument("--xmp", type=Path, help="输入 Adobe .xmp Look Profile 路径 (RGBTable)")
    group.add_argument("--dcp", type=Path, help="输入 Adobe .dcp 相机配置文件路径")
    group.add_argument("--pairs-dir", type=Path, help="输入成对参考图目录（含 input/ & target/ 或 before/after）")
    parser.add_argument("--base-cube", type=Path, default=None, help="当使用 --cube/--xmp 时的基准 LUT（如 Standard .cube，提取相对风格差异）")
    parser.add_argument(
        "--scene-linear-anchor",
        type=Path,
        default=None,
        help="场景线性 ProPhoto(1.8) 硬件直映锚点 LUT（.cube/.xmp），以家族统一 ev_lut 绕过 srgb_to_pre_ec_linear 消除双倍 S 曲线",
    )
    parser.add_argument("--warm-cube", type=Path, default=None, help="可选：<=4100K 暖光对应 LUT 路径（与 --wb-telemetry 联动触发 Stage 3 多色温拟合）")
    parser.add_argument("--wb-telemetry", type=Path, default=None, help="可选：机内实采多色温遥测 JSON (如 docs/zve10_wb_telemetry.json)")
    parser.add_argument("--wb-reg", type=float, default=0.02, help="Stage 3 多色温 (d1, d2) 先验 L2 正则系数（默认 0.02）")
    parser.add_argument("--base-dcp", type=Path, default=None, help="当使用 --dcp 时的基准 Standard .dcp（提取相对风格差异）")
    parser.add_argument("--dcp-raw-exposure", action="store_true", help="保留 target 与 base DCP 间的 BaselineExposureOffset 差值")
    parser.add_argument("--input-space", choices=["srgb", "slog3", "vlog", "linear", "prophoto18"], default="srgb", help=".cube 输入色彩空间")
    parser.add_argument("--ev-shift", type=float, default=0.0, help="当 input-space=slog3/vlog 时的 EV 补偿")
    parser.add_argument(
        "--hdr-headroom-ev",
        type=float,
        default=None,
        help="延伸 x ∈ [4096, 8192] 的 HDR 高光补充采样余量 EV（默认 0.0 保持兼容；--input-space slog3 时自动激活 1.0 EV）",
    )
    parser.add_argument("--calib", type=Path, default=DEFAULT_CALIB_JSON, help="硬件响应标定 JSON 路径")
    parser.add_argument("--name", type=str, default=None, help="滤镜展示名称")
    parser.add_argument("--out", type=Path, required=True, help="输出单滤镜 JSON 路径")
    parser.add_argument("--preview", type=Path, default=None, help="可选输出前后对比模拟图 (.png)")
    parser.add_argument("--preserve-gray", type=float, default=0.08, help="灰轴中性约束权重")
    parser.add_argument("--skin-weight", type=float, default=2.0, help="中低饱和记忆色与肤色弧段加权系数（0 关闭）")
    parser.add_argument("--lut-lap-w", type=float, default=0.008, help="3D LUT 三维拉普拉斯平滑权重")
    parser.add_argument("--lut-norm-w", type=float, default=0.025, help="3D LUT 幅值 L2 正则权重")
    parser.add_argument("--anchor-shot-json", type=Path, default=None, help="实拍基准色卡采样 JSON（启用真机基准闭环对齐）")
    parser.add_argument("--anchor-arw", type=Path, default=None, help="同场基准 .ARW 路径（与 --anchor-shot-json 配套使用）")
    parser.add_argument("--anchor-ev", type=float, default=None, help="真机锚点对齐 --base-dcp 的全局 EV（默认自动扫描最优）")
    parser.add_argument("--anchor-repeat", type=int, default=3, help="真机锚点在混合样本中的重复权重次数（默认 3）")
    parser.add_argument("--max-cross", type=int, default=-1, help="8-Coef 交叉耦合项 coef8[0..3] 允许最大幅值（-1 自动受控释放=彩色24/单色0；0..127 手动固定）")
    parser.add_argument(
        "--ideal-coef-denom",
        action="store_true",
        help="回退使用理想 8-Coef 交叉分母 256.0（默认采用实测 calibrated 分母 263.682 / 261.27）",
    )
    parser.add_argument(
        "--auto-cross",
        dest="auto_cross",
        action=argparse.BooleanOptionalAction,
        default=True,
        help="当 --max-cross<0 时自动对彩色滤镜受控释放 8-Coef 交叉耦合（单色自动禁用，默认开启）",
    )
    parser.add_argument(
        "--auto-ec-exps",
        dest="auto_ec_exps",
        action=argparse.BooleanOptionalAction,
        default=True,
        help="Stage 1 后按曲线曲率自适应优化 EC_Gamma 9 段节点密度 exps[9]（默认开启）",
    )
    parser.add_argument("--no-matrix-mul", action="store_true", help="关闭 MATRIX_MUL 保留 AWB 标志（默认开启）")
    parser.add_argument(
        "--strip-stock-lut",
        dest="strip_stock_lut",
        action=argparse.BooleanOptionalAction,
        default=None,
        help="从输入基准逆解剥离原厂 Standard 3D LUT（--base-cube / --base-dcp 默认开启，其余默认关闭）",
    )
    parser.add_argument("--quick", action="store_true", help="快速训练模式（缩短迭代步数）")
    args = parser.parse_args()

    calib_data = json.loads(args.calib.read_text(encoding="utf-8"))
    eff_hdr_ev = _default_hdr_headroom_ev(args.input_space, args.hdr_headroom_ev)
    wb_telemetry = (
        json.loads(args.wb_telemetry.read_text(encoding="utf-8"))
        if args.wb_telemetry is not None
        else None
    )
    tgt_warm_np: np.ndarray | None = None
    strip_stock_lut = (
        bool(args.strip_stock_lut)
        if args.strip_stock_lut is not None
        else bool(args.base_cube is not None or args.base_dcp is not None)
    )
    x_in_override: np.ndarray | None = None
    if args.cube or args.xmp:
        lut_file = args.cube if args.cube is not None else args.xmp
        assert lut_file is not None
        if args.scene_linear_anchor is not None:
            x_in_override, src_np, tgt_np, tgt_warm_np, gray_np, title, ev_hw, ev_lut = build_scene_linear_samples(
                lut_file,
                args.scene_linear_anchor,
                calib_data,
                warm_lut_path=args.warm_cube,
            )
            strip_stock_lut = False
            source_meta = {
                "type": "xmp" if args.xmp else "cube",
                "file": lut_file.name,
                "scene_linear_anchor": args.scene_linear_anchor.name,
                "warm_file": args.warm_cube.name if args.warm_cube else None,
                "title": title,
                "input_space": "scene_linear_prophoto18",
                "ev_hw": round(ev_hw, 5),
                "ev_lut": round(ev_lut, 5),
            }
        else:
            if args.base_cube is not None or args.warm_cube is not None or args.input_space == "prophoto18":
                src_np, tgt_np, tgt_warm_np, gray_np, title = build_warm_day_samples(
                    lut_file,
                    args.warm_cube,
                    base_lut_path=args.base_cube,
                    input_space=args.input_space,
                    ev_shift=args.ev_shift,
                    hdr_headroom_ev=eff_hdr_ev,
                )
            else:
                src_np, tgt_np, gray_np, title = build_training_samples_from_cube(
                    lut_file,
                    args.input_space,
                    ev_shift=args.ev_shift,
                    hdr_headroom_ev=eff_hdr_ev,
                )
            source_meta = {
                "type": "xmp" if args.xmp else "cube",
                "file": lut_file.name,
                "base_file": args.base_cube.name if args.base_cube else None,
                "warm_file": args.warm_cube.name if args.warm_cube else None,
                "title": title,
                "input_space": args.input_space,
                "ev_shift": args.ev_shift,
                "hdr_headroom_ev": eff_hdr_ev,
            }
    elif args.dcp:
        src_np, tgt_np, gray_np, title = build_training_samples_from_dcp(
            args.dcp,
            base_dcp_path=args.base_dcp,
            match_exposure=not args.dcp_raw_exposure,
            hdr_headroom_ev=eff_hdr_ev,
        )
        source_meta = {
            "type": "dcp",
            "file": args.dcp.name,
            "base_file": args.base_dcp.name if args.base_dcp else None,
            "title": title,
            "hdr_headroom_ev": eff_hdr_ev,
        }
        if args.anchor_shot_json is not None:
            if args.anchor_arw is None:
                parser.error("使用 --anchor-shot-json 时必须同时提供 --anchor-arw")
            src_np, tgt_np, gray_np = apply_camera_anchor_from_shot(
                src_np,
                tgt_np,
                gray_np,
                shot_json_path=args.anchor_shot_json,
                arw_path=args.anchor_arw,
                dcp_path=args.dcp,
                base_dcp_path=args.base_dcp,
                match_exposure=not args.dcp_raw_exposure,
                anchor_ev=args.anchor_ev,
                anchor_repeat=args.anchor_repeat,
            )
            source_meta["camera_anchor"] = args.anchor_shot_json.name
    else:
        src_np, tgt_np, gray_np, title = load_pairs_dir(args.pairs_dir)
        source_meta = {
            "type": "image_pairs",
            "dir": str(args.pairs_dir),
            "title": title,
        }

    look_name = args.name or title
    s1, s2c, s2j = (140, 100, 180) if args.quick else (350, 250, 600)
    s3_wb = 60 if args.quick else 160
    recipe, pred_np = train_look(
        src_np=src_np,
        tgt_np=tgt_np,
        is_gray_np=gray_np,
        calib_data=calib_data,
        name=look_name,
        source_meta=source_meta,
        steps_stage1=s1,
        steps_stage2_coef=s2c,
        steps_stage2_joint=s2j,
        preserve_gray=args.preserve_gray,
        matrix_mul=not args.no_matrix_mul,
        max_cross=args.max_cross,
        auto_cross=args.auto_cross,
        auto_ec_exps=args.auto_ec_exps,
        strip_stock_lut=strip_stock_lut,
        skin_weight=args.skin_weight,
        lut_lap_w=args.lut_lap_w,
        lut_norm_w=args.lut_norm_w,
        hdr_headroom_ev=eff_hdr_ev,
        use_measured_coef_denom=not args.ideal_coef_denom,
        wb_telemetry=wb_telemetry,
        tgt_warm_np=tgt_warm_np,
        wb_reg=args.wb_reg,
        steps_stage3_wb=s3_wb,
        x_in_override=x_in_override,
    )

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(recipe, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if args.preview:
        render_preview_comparison(src_np, tgt_np, pred_np, args.preview)

    m = recipe["metrics"]
    print(f"OK 导出滤镜 JSON: {args.out}")
    print(f"  名称: {recipe['name']} | samples={len(src_np)}")
    print(f"  QAT ΔE76={m['qat_mean_delta_e76']:.3f} -> 整型导出 ΔE76={m['quantized_mean_delta_e76']:.3f} (量化落差={m['quant_drop_delta_e76']:.4f})")
    print(
        f"  QAT ΔE00={m['qat_mean_delta_e00']:.3f} -> 整型导出 ΔE00={m['quantized_mean_delta_e00']:.3f} "
        f"(median={m['quantized_median_delta_e00']:.3f}, P95={m['quantized_p95_delta_e00']:.3f})"
    )
    print(f"  Live vs Photo ΔE00={m['live_vs_photo_mean_delta_e00']:.3f} (P95={m['live_vs_photo_p95_delta_e00']:.3f})")
    if "wb_de00_by_point" in m:
        wb = m["wb_de00_by_point"]
        print(
            f"  Stage 3 多色温 ΔE00: P1={wb['weighted_mean_p1']:.3f} -> Opt={wb['weighted_mean_stage3']:.3f} "
            f"(accepted={wb['accepted']}, 6500K_drift={wb['drift_6500k_lsb']} LSB)"
        )
    print(f"  灰轴最大色度差={m['gray_max_chroma_diff']:.3f} | monotone={m['monotone_ok']} | hw_bounds={m['hardware_bounds_ok']}")
    print(f"  Matrix(photo)={recipe['photo']['mat3x3']}")
    print(f"  Coef8 (photo)={recipe['photo']['coef8']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
