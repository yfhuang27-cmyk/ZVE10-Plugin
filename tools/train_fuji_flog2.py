#!/usr/bin/env python3
"""
ZV-E10 富士官方 GFX ETERNA 55 F-Log2 65Grid 3D LUT 重训脚本（两版并行对比）。

数据源：
  C:\\Users\\stars\\Downloads\\gfx-eterna-55-3d-lut-v110\\gfx-eterna-55-3d-lut-v110\\65Grid\\F-Log2\\
  10 款胶片模拟 LUT（PROVIA / Velvia / ASTIA / CLASSIC-CHROME / PRO-Neg.Std / ETERNA /
  REALA-ACE / CLASSIC-Neg. / ETERNA-BB / ACROS），输入为官方 F-Log2 OETF + F-Gamut 色域。

两版参数：
  - bal (平衡档): max_lin=2.24, tail_mode="flat_4096"   -> x@90 约 1500~2100, 亮灰通透
  - hdr (柔高光档): max_lin=4.5, tail_mode="hdr_rolloff" -> x@90 更宽, 高光滚降更电影

输出（均位于 build-looks/v3_fuji_flog2/，独立 .zplook 包位于 assets/lut/）：
  build-looks/v3_fuji_flog2/json_bal/<id>.json
  build-looks/v3_fuji_flog2/json_hdr/<id>.json
  assets/lut/zvp_fuji_flog2_bal10.zplook
  assets/lut/zvp_fuji_flog2_hdr10.zplook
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
from pathlib import Path
from typing import Any

import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "tools"
FLOG2_DIR = Path(
    r"C:\Users\stars\Downloads\gfx-eterna-55-3d-lut-v110\gfx-eterna-55-3d-lut-v110\65Grid\F-Log2"
)
OUT_DIR = REPO_ROOT / "build-looks" / "v3_fuji_flog2"

CALIB_JSON = REPO_ROOT / "docs" / "zve10_calibrated_response.json"
WB_JSON = REPO_ROOT / "docs" / "zve10_wb_telemetry.json"

# 官方 F-Gamut 色域（D65）: BT.709 linear -> F-Gamut linear 矩阵
M_709_TO_FGAMUT = np.array(
    [
        [0.627404, 0.329283, 0.043313],
        [0.069097, 0.919540, 0.011362],
        [0.016391, 0.088013, 0.895595],
    ],
    dtype=np.float64,
)
# 官方 F-Log2 分段 OETF 常数（18% 灰 -> 0.391007，黑位 offset 0.092864）
FLOG2_CUT1 = 0.000889
FLOG2_A = 5.555556
FLOG2_B = 0.064829
FLOG2_C = 0.245281
FLOG2_D = 0.384316
FLOG2_E = 8.799461
FLOG2_F = 0.092864

FLOG2_SPECS: list[dict[str, Any]] = [
    {"id": "flog2-provia", "name": "F2-Provia",        "short": "F-PRV", "cube": "FLog2_to_PROVIA_65grid_V.1.00.cube",         "split_tone_gray": False, "fade_ec_relax": False},
    {"id": "flog2-velvia", "name": "F2-Velvia",        "short": "F-VLV", "cube": "FLog2_to_Velvia_65grid_V.1.00.cube",        "split_tone_gray": False, "fade_ec_relax": False},
    {"id": "flog2-astia",  "name": "F2-Astia",         "short": "F-AST", "cube": "FLog2_to_ASTIA_65grid_V.1.00.cube",         "split_tone_gray": False, "fade_ec_relax": False},
    {"id": "flog2-cc",     "name": "F2-ClassicChrome", "short": "F-CC",  "cube": "FLog2_to_CLASSIC-CHROME_65grid_V.1.00.cube", "split_tone_gray": True,  "fade_ec_relax": False},
    {"id": "flog2-pnstd",  "name": "F2-ProNegStd",     "short": "F-PNS", "cube": "FLog2_to_PRO-Neg.Std_65grid_V.1.00.cube",    "split_tone_gray": False, "fade_ec_relax": False},
    {"id": "flog2-eterna", "name": "F2-Eterna",        "short": "F-ET",  "cube": "FLog2_to_ETERNA_65grid_V.1.00.cube",        "split_tone_gray": True,  "fade_ec_relax": True},
    {"id": "flog2-reala",  "name": "F2-RealaAce",      "short": "F-RA",  "cube": "FLog2_to_REALA-ACE_65grid_V.1.00.cube",     "split_tone_gray": False, "fade_ec_relax": False},
    {"id": "flog2-nc",     "name": "F2-ClassicNeg",    "short": "F-NC",  "cube": "FLog2_to_CLASSIC-Neg._65grid_V.1.00.cube",  "split_tone_gray": True,  "fade_ec_relax": True},
    {"id": "flog2-ebb",    "name": "F2-BleachBypass",  "short": "F-EBB", "cube": "FLog2_to_ETERNA-BB_65grid_V.1.00.cube",     "split_tone_gray": True,  "fade_ec_relax": True},
    {"id": "flog2-acros",  "name": "F2-Acros",         "short": "F-ACR", "cube": "FLog2_to_ACROS_65grid_V.1.00.cube",         "mono_mode": "true_mono"},
]

VARIANTS: dict[str, dict[str, Any]] = {
    "bal": {"max_lin": 2.24, "tail_mode": "flat_4096",  "ev_shift_prov": 0.0, "pack_name": "zvp_fuji_flog2_bal10.zplook"},
    "hdr": {"max_lin": 4.50, "tail_mode": "hdr_rolloff", "ev_shift_prov": 0.0, "pack_name": "zvp_fuji_flog2_hdr10.zplook"},
}


def flog2_oetf(lin_fg: np.ndarray) -> np.ndarray:
    x = np.maximum(np.asarray(lin_fg, dtype=np.float64), 0.0)
    low = FLOG2_E * x + FLOG2_F
    high = FLOG2_C * np.log10(np.maximum(FLOG2_A * x + FLOG2_B, 1e-12)) + FLOG2_D
    return np.clip(np.where(x < FLOG2_CUT1, low, high), 0.0, 1.0)


def rec709_linear_to_flog2_fgamut_np(lin_709: np.ndarray, ev_shift: float = 0.0) -> np.ndarray:
    lin = np.maximum(np.asarray(lin_709, dtype=np.float64), 0.0) * (2.0 ** float(ev_shift))
    fg = np.maximum(lin @ M_709_TO_FGAMUT.T, 0.0)
    return flog2_oetf(fg).astype(np.float32)


def build_flog2_samples(
    cube_path: Path,
    calib_data: dict[str, Any],
    ev_shift: float = 0.0,
    max_lin: float = 2.24,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, str, float]:
    sys.path.insert(0, str(TOOLS_DIR))
    import train_zve10_look as trainer

    ev_hw = trainer.solve_hw_midgray_ev(calib_data, target_luma=0.476)
    tgt_table, tmin, tmax, title = trainer.load_cube_lut(cube_path)

    pal_srgb, pal_gray = trainer._generate_sample_palette()
    color_srgb = pal_srgb[~pal_gray]
    lin_color = np.maximum(trainer.srgb_to_linear_np(color_srgb), 0.0015)

    # 高饱和扩展色相样本（中低饱和避免硬截断垃圾点）
    extra_rows: list[list[float]] = []
    hues = np.linspace(0.0, 1.0, 12, endpoint=False)
    for pk in (0.85, 1.25, 1.85, min(2.6, max_lin), min(3.6, max_lin), min(4.4, max_lin)):
        for h in hues:
            r, g, b = colorsys.hsv_to_rgb(float(h), 0.28, 1.0)
            m = max(r, g, b, 1e-6)
            extra_rows.append([max(0.0015, r / m * pk), max(0.0015, g / m * pk), max(0.0015, b / m * pk)])
    for r_s, g_s, b_s in ((0.78, 0.56, 0.46), (0.88, 0.70, 0.60), (0.64, 0.45, 0.37)):
        base_lin = trainer.srgb_to_linear_np(np.array([r_s, g_s, b_s], dtype=np.float64))
        for mult in (0.60, 1.45, 2.40, 3.60):
            v = np.maximum(base_lin * mult, 0.0015)
            extra_rows.append([float(v[0]), float(v[1]), float(v[2])])
    lin_extra = np.array(extra_rows, dtype=np.float64)

    u_g = np.linspace(0.0015 ** (1.0 / 2.2), float(max_lin) ** (1.0 / 2.2), 64, dtype=np.float64)
    g_dark = np.linspace(0.0005, 0.04, 16, dtype=np.float64)
    lin_gray = np.vstack([
        np.repeat(g_dark[:, None], 3, axis=1),
        np.repeat((u_g ** 2.2)[:, None], 3, axis=1),
    ])

    lin_all = np.vstack([lin_color, lin_extra, lin_gray])
    is_gray = np.zeros(len(lin_all), dtype=bool)
    is_gray[len(lin_color) + len(lin_extra) :] = True

    scale_hw = 4096.0 * (2.0 ** ev_hw)
    x_in_np = np.clip((lin_all @ trainer.K_SRGB_TO_PRE_EC_MAT.T) * scale_hw, 0.0, 8192.0).astype(np.float32)
    src_srgb = trainer.forward_hw_stock_srgb(x_in_np, calib_data)

    log_in = rec709_linear_to_flog2_fgamut_np(lin_all, ev_shift=ev_shift)
    tgt_srgb = trainer.eval_cube_trilinear(log_in, tgt_table, tmin, tmax).astype(np.float32)
    return x_in_np, src_srgb, tgt_srgb, is_gray, title, ev_hw


def train_one_worker(task: tuple[str, dict[str, Any], bool]) -> tuple[str, str, float, dict[str, Any]]:
    variant, item, force = task
    import torch

    torch.set_num_threads(4)
    sys.path.insert(0, str(TOOLS_DIR))
    import train_zve10_look as trainer

    jdir = OUT_DIR / f"json_{variant}"
    jdir.mkdir(parents=True, exist_ok=True)
    out_json = jdir / f"{item['id']}.json"
    if out_json.exists() and not force:
        return variant, item["id"], 0.0, json.loads(out_json.read_text(encoding="utf-8"))

    vcfg = VARIANTS[variant]
    max_lin = float(vcfg["max_lin"])
    tail_mode = str(vcfg["tail_mode"])
    calib_data = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    wb_data = json.loads(WB_JSON.read_text(encoding="utf-8"))
    mono_mode = str(item.get("mono_mode", "color"))
    mc_val = 0 if mono_mode == "true_mono" else 120
    cube_path = FLOG2_DIR / item["cube"]

    t0 = time.perf_counter()
    # 统一曝光对齐：使该版本基准 PROVIA 18% 中灰落在 0.476（因为输入是标准 F-Log2，18% 灰就是 0.391 码值，无需偏移）
    ev_shift = 0.0
    x_in_ovr, src_np, tgt_np, gray_np, title, ev_hw = build_flog2_samples(
        cube_path, calib_data, ev_shift=ev_shift, max_lin=max_lin
    )

    recipe, _ = trainer.train_look(
        src_np=src_np,
        tgt_np=tgt_np,
        is_gray_np=gray_np,
        calib_data=calib_data,
        name=item["name"],
        source_meta={
            "type": "cube",
            "file": cube_path.name,
            "title": title,
            "input_space": f"scene_linear_flog2_{variant}",
            "ev_shift": ev_shift,
            "max_lin": max_lin,
            "tail_mode": tail_mode,
            "ev_hw": round(ev_hw, 5),
        },
        steps_stage1=380,
        steps_stage2_coef=250,
        steps_stage2_joint=650,
        max_cross=mc_val,
        mat_off_w=8.0,
        strip_stock_lut=False,
        hdr_headroom_ev=1.0 if tail_mode == "hdr_rolloff" else 0.0,
        use_measured_coef_denom=True,
        wb_telemetry=wb_data if mono_mode == "color" else None,
        wb_reg=0.03,
        steps_stage3_wb=160,
        x_in_override=x_in_ovr,
        mono_mode=mono_mode,
        tail_mode=tail_mode,
        lut_iy3_max_dy=4.0,
        lut_neutral_dy_max=2.0,
        split_tone_gray=bool(item.get("split_tone_gray", False)),
        fade_ec_relax=bool(item.get("fade_ec_relax", False)),
        gray_loss_boost=3.5,
    )
    out_json.write_text(json.dumps(recipe, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return variant, item["id"], time.perf_counter() - t0, recipe


def _s7(v: int) -> int:
    v &= 0x7F
    return v - 128 if v >= 64 else v


def _parse_bundle_all(raw: bytes, perm: list[int]) -> dict[str, dict[str, Any]]:
    ver, count, esz, _ = struct.unpack_from("<IIII", raw, 8)
    out: dict[str, dict[str, Any]] = {}
    for i in range(count):
        e = raw[24 + i * esz : 24 + (i + 1) * esz]
        lid = e[:32].split(b"\x00", 1)[0].decode("utf-8")
        flags = struct.unpack_from("<I", e, 116)[0]
        pmat = list(struct.unpack_from("<9h", e, 120))
        pcoef = list(struct.unpack_from("<8h", e, 156))
        words = struct.unpack_from("<405I", e, 192)
        y1 = np.array(struct.unpack_from("<96I", e, 2196), dtype=np.float64)
        ex1 = list(struct.unpack_from("<9B", e, 2589))
        lut = np.zeros((5, 9, 9, 3), dtype=np.int32)
        for idx in range(405):
            w = words[perm[idx]]
            iy, rem = idx // 81, idx % 81
            icb, icr = rem // 9, rem % 9
            lut[iy, icb, icr] = [_s7(w >> 16), _s7(w >> 8), _s7(w)]
        out[lid] = {"flags": flags, "pmat": pmat, "pcoef": pcoef, "lut": lut, "y1": y1, "ex1": ex1}
    return out


def _recipe_to_entry(rec: dict[str, Any]) -> dict[str, Any]:
    mat_mul = bool(rec.get("flags", {}).get("matrix_mul", True))
    return {
        "flags": 2 if mat_mul else 0,
        "pmat": list(rec["photo"]["mat3x3"]),
        "pcoef": list(rec["photo"]["coef8"]),
        "lut": np.array(rec["lut3d"]["grid_deltas"], dtype=np.int32).reshape(5, 9, 9, 3),
        "y1": np.array(rec["ec_gamma"]["sub1_y96"], dtype=np.float64),
        "ex1": list(rec["ec_gamma"]["sub1_exps"]),
    }


def run_qc_compare_and_pack(
    recipes_by_variant: dict[str, dict[str, dict[str, Any]]], do_pack: bool
) -> bool:
    import torch
    from PIL import Image, ImageDraw, ImageFont

    sys.path.insert(0, str(TOOLS_DIR))
    import pack_zplook as pz
    import retrain_v3_all as r3
    import train_zve10_look as trainer

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    wb_data = json.loads(WB_JSON.read_text(encoding="utf-8"))
    pts_wb = {s["name"]: s for s in wb_data["samples"]}
    sr = calib["stock_reference"]
    ss, sw, perm = sr["ec_seg_start"], sr["ec_seg_width"], sr["lut3d_perm"]
    v3_xmp_all = _parse_bundle_all((REPO_ROOT / "assets/lut/zvp_default.zplook").read_bytes(), perm)
    # Also V1/V2 for table reference? Keep focused on F-Log2 bal vs hdr vs V3-XMP

    model = trainer.BionzLookForwardModel(calib, max_cross=127.0, matrix_mul=True, use_measured_coef_denom=True)
    pal_srgb, _ = trainer._generate_sample_palette()
    pal96 = pal_srgb[np.linspace(0, len(pal_srgb) - 1, 96, dtype=np.int64)]
    x_pal96 = torch.from_numpy(model.srgb_to_pre_ec_linear(pal96, strip_stock_lut=True))

    import colorsys as _cs
    vivid_srgb = np.array(
        [_cs.hsv_to_rgb(float(h), 0.95, 0.72) for h in np.linspace(0.0, 1.0, 24, endpoint=False)],
        dtype=np.float64,
    )
    x_vivid = torch.from_numpy(model.srgb_to_pre_ec_linear(vivid_srgb, strip_stock_lut=True))
    wb_mats = {
        "3200K": torch.tensor([[1.15, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 0.78]], dtype=torch.float32),
        "6500K": torch.eye(3, dtype=torch.float32),
        "8000K": torch.tensor([[0.90, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.18]], dtype=torch.float32),
    }

    def sim(lk: dict[str, Any], x_t: torch.Tensor, wb_mat: torch.Tensor | None = None) -> np.ndarray:
        m_run = trainer.BionzLookForwardModel(calib, max_cross=127.0, matrix_mul=bool(lk["flags"] & 2), use_measured_coef_denom=True)
        m_run.set_ec_sub1_exps(lk["ex1"])
        mat_t = torch.tensor(lk["pmat"], dtype=torch.float32).view(3, 3)
        if wb_mat is not None:
            mat_t = torch.matmul(mat_t, wb_mat)
        with torch.no_grad():
            ycc = m_run.forward_to_pre_coef8(x_t, mat_t, torch.tensor(lk["y1"], dtype=torch.float32))
            rgb, _ = m_run.forward_from_coef8_ycc(ycc, torch.tensor(lk["pcoef"], dtype=torch.float32), torch.tensor(lk["lut"], dtype=torch.float32), True, True)
            return rgb.cpu().numpy()

    all_fails: list[str] = []
    sim96_by_variant: dict[str, dict[str, np.ndarray]] = {"bal": {}, "hdr": {}}
    xmp_by_flog2_id: dict[str, str] = {
        "flog2-provia": "fuji-provia", "flog2-velvia": "fuji-velvia", "flog2-astia": "fuji-astia",
        "flog2-cc": "fuji-cc", "flog2-pnstd": "fuji-pnstd", "flog2-eterna": "fuji-eterna",
        "flog2-reala": "fuji-reala", "flog2-nc": "fuji-nc", "flog2-ebb": "fuji-ebb", "flog2-acros": "fuji-acros",
    }

    md = [
        "# 富士官方 GFX ETERNA 55 F-Log2 65Grid 两版重训对比报告",
        "",
        "- **数据源**：`65Grid/F-Log2/FLog2_to_*_65grid_V.1.00.cube`（富士原厂 65³ LUT，标准 F-Log2 OETF `0.3910`=18% 灰 + F-Gamut 色域矩阵）",
        "- **两版参数**：`bal` (`max_lin=2.24`, `tail_mode=flat_4096`) 与 `hdr` (`max_lin=4.5`, `tail_mode=hdr_rolloff`)，其余统一 `ev_shift=0.0`（F-Log2 标准 18% 灰已对齐）",
        "",
    ]

    for variant in ("bal", "hdr"):
        vcfg = VARIANTS[variant]
        md.extend([
            f"## {variant.upper()} 版（`max_lin={vcfg['max_lin']}`, `{vcfg['tail_mode']}`）10 款门禁验收",
            "",
            "| # | ID | dE00 (m/p95) | Live | x@50 / x@90 (hr90) / y_top | (-9,-9,-9) Δ90/Δ98.5/Δ50 (y50) | ndy[0..4] | iy0/iy3/iy4 | mono_C | maxΔP1 | 状态 |",
            "| :-: | :--- | :--- | :-: | :--- | :--- | :--- | :--- | :-: | :-: | :-: |",
        ])
        for idx, item in enumerate(FLOG2_SPECS, start=1):
            lid = item["id"]
            rec = recipes_by_variant[variant][lid]
            lk = _recipe_to_entry(rec)
            mono_mode = str(item.get("mono_mode", "color"))
            cube_path = FLOG2_DIR / item["cube"]
            x_sl, _s, tgt_sl, _g, _, _ = build_flog2_samples(cube_path, calib, ev_shift=0.0, max_lin=float(vcfg["max_lin"]))

            xp1 = r3._build_ec_x(ss, sw, lk["ex1"])
            y1 = lk["y1"]
            y_top = float(y1[95])
            y90_ref = (y_top * 0.90) if y_top < 59500.0 else 58950.0
            x50 = float(np.interp(32750.0, y1, xp1))
            x90 = float(np.interp(y90_ref, y1, xp1))
            x98 = float(np.interp(y_top * 0.985, y1, xp1))
            y_nnn, _ = r3._apply_v3_tone_curve_py(y1, lk["ex1"], ss, sw, -9, -9, -9)
            d90 = math.log2(max(float(np.interp(y90_ref, y_nnn, xp1)), 1.0) / max(x90, 1.0))
            d98 = math.log2(max(float(np.interp(y_top * 0.985, y_nnn, xp1)), 1.0) / max(x98, 1.0))
            d50 = -math.log2(max(float(np.interp(32750.0, y_nnn, xp1)), 1.0) / max(x50, 1.0))
            y50_n = float(np.interp(x50, xp1, y_nnn)) / 65500.0
            hr90 = math.log2(max(x90, 1.0) / max(x50, 1.0))

            lut = lk["lut"]
            ndy = [int(lut[iy, 4, 4, 0]) for iy in range(5)]
            iy0_min = int(np.min(lut[0, :, :, 0]))
            iy3_max = int(np.max(lut[3, :, :, 0]))
            iy4_max = int(np.max(lut[4, :, :, 0]))
            iy4_c3_min = int(np.min(lut[4, 3:6, 3:6, 0]))

            out_p = sim(lk, torch.from_numpy(x_sl))
            out_l_lk = dict(lk)
            out_l_lk["pmat"] = list(rec["live"]["mat3x3"])
            out_l_lk["pcoef"] = list(rec["live"]["coef8"])
            out_l = sim(out_l_lk, torch.from_numpy(x_sl))
            md_de = trainer.compute_delta_e_metrics(torch.from_numpy(out_p), torch.from_numpy(tgt_sl))
            ml_de = trainer.compute_delta_e_metrics(torch.from_numpy(out_l), torch.from_numpy(out_p))

            mono_c = None
            mp1 = None
            if mono_mode == "true_mono":
                max_c = 0.0
                for wm in wb_mats.values():
                    rv = sim(lk, x_vivid, wb_mat=wm) * 255.0
                    cb = np.abs(-0.168736 * rv[:, 0] - 0.331264 * rv[:, 1] + 0.5 * rv[:, 2])
                    cr = np.abs(0.5 * rv[:, 0] - 0.418688 * rv[:, 1] - 0.081312 * rv[:, 2])
                    max_c = max(max_c, float(np.max(cb)), float(np.max(cr)))
                mono_c = max_c
            else:
                d1_p1, d2_p1, ref_p1, _ = trainer.compute_p1_dyn_chroma_params(lk["pcoef"])
                dc = rec.get("dyn_chroma")
                d1, d2, ref = (dc["d1"], dc["d2"], dc["ref_offset"]) if dc else (d1_p1, d2_p1, ref_p1)
                c65 = trainer.eval_dyn_coef8_int(lk["pcoef"], pts_wb["6500K"]["sampled_chroma_corr"], pts_wb["6500K"]["sampled_chroma_weights"], d1, d2, ref)
                c65_p1 = trainer.eval_dyn_coef8_int(lk["pcoef"], pts_wb["6500K"]["sampled_chroma_corr"], pts_wb["6500K"]["sampled_chroma_weights"], d1_p1, d2_p1, ref_p1)
                mp1 = 0
                for pinfo in pts_wb.values():
                    ck = trainer.eval_dyn_coef8_int(lk["pcoef"], pinfo["sampled_chroma_corr"], pinfo["sampled_chroma_weights"], d1, d2, ref)
                    ck_p1 = trainer.eval_dyn_coef8_int(lk["pcoef"], pinfo["sampled_chroma_corr"], pinfo["sampled_chroma_weights"], d1_p1, d2_p1, ref_p1)
                    for ch in range(8):
                        mp1 = max(mp1, abs((ck[ch] - c65[ch]) - (ck_p1[ch] - c65_p1[ch])))

            ok = True
            notes: list[str] = []
            m = rec["metrics"]
            if not m.get("monotone_ok") or not m.get("hardware_bounds_ok"):
                ok = False; notes.append("bounds/mono")
            lv_lim = 1e-6 if mono_mode == "true_mono" else 0.8
            if ml_de["de00_mean"] >= lv_lim + (0.0 if lv_lim > 1e-5 else 1e-6):
                ok = False; notes.append(f"live={ml_de['de00_mean']:.3f}")
            if x90 < 1050.0:
                ok = False; notes.append(f"x90={x90:.0f}<1050")
            hr_min = 1.45 if variant == "bal" else 1.80
            if hr90 < hr_min:
                ok = False; notes.append(f"hr90={hr90:.2f}<{hr_min}")
            hi_ok = (
                d90 >= 0.80
                or (d90 >= 0.62 and d98 >= 0.90)
                or (x90 < 1200.0 and d90 >= 0.50 and d98 >= 0.95)
            )
            if not hi_ok:
                ok = False; notes.append(f"d90={d90:+.2f}/d98={d98:+.2f}")
            if d50 < -0.58 and y50_n < 0.435:
                ok = False; notes.append(f"d50={d50:+.2f}(y50={y50_n:.3f})")
            if any(abs(v) > 3 for v in ndy):
                ok = False; notes.append(f"ndy={ndy}")
            if iy3_max > 6 or iy4_max > 0 or iy4_c3_min < -8:
                ok = False; notes.append(f"lut_bounds={iy3_max}/{iy4_max}/{iy4_c3_min}")
            if mono_mode == "true_mono":
                if any(v != 0 for v in lk["pcoef"]) or np.any(lut[..., 1:] != 0) or (mono_c or 0) > 1e-3:
                    ok = False; notes.append(f"mono_leak={mono_c}")
            elif (mp1 or 0) > 20:
                ok = False; notes.append(f"mp1={mp1}")

            status = "PASS" if ok else "FAIL:" + ",".join(notes)
            if not ok:
                all_fails.append(f"{variant}:{lid}: {status}")
            sim96_by_variant[variant][lid] = sim(lk, x_pal96)
            mc_s = f"{mono_c:.3f}" if mono_c is not None else "-"
            mp1_s = str(mp1) if mp1 is not None else "-"
            md.append(
                f"| {idx:02d} | `{lid}` | {md_de['de00_mean']:.3f}/{md_de['de00_p95']:.3f} | {ml_de['de00_mean']:.3f} | "
                f"{x50:.0f} / {x90:.0f} ({hr90:.2f}) / {y_top:.0f} | {d90:+.2f}/{d98:+.2f}/{d50:+.2f} ({y50_n:.3f}) | "
                f"{ndy} | {iy0_min}/{iy3_max:+d}/{iy4_max:+d} | {mc_s} | {mp1_s} | {status} |"
            )
        # Group distinctiveness
        lids = [it["id"] for it in FLOG2_SPECS]
        min_de = 1e9
        min_pair = ("", "")
        for i in range(len(lids)):
            for j in range(i + 1, len(lids)):
                de = trainer.compute_delta_e_metrics(torch.from_numpy(sim96_by_variant[variant][lids[i]]), torch.from_numpy(sim96_by_variant[variant][lids[j]]))["de00_mean"]
                if de < min_de:
                    min_de = de
                    min_pair = (lids[i], lids[j])
        if min_de <= 0.8:
            all_fails.append(f"{variant}_group_dup: {min_pair}")
        md.extend([
            "",
            f"- **{variant.upper()} 组内最小两两区分度**：`{min_pair[0]}` vs `{min_pair[1]}` = **`{min_de:.3f}`**",
            "",
        ])

    # Cross comparison bal vs hdr vs V3-XMP
    md.extend([
        "## 三版横向观感差异（96 色卡：BAL / HDR / V3-XMP）",
        "",
        "| ID | BAL vs HDR ΔE00 (m/p95) | BAL vs V3-XMP ΔE00 | BAL−V3 ΔL*/ΔC* | HDR vs V3-XMP ΔE00 | HDR−V3 ΔL*/ΔC* |",
        "| :--- | :--- | :--- | :---: | :--- | :---: |",
    ])
    for item in FLOG2_SPECS:
        lid = item["id"]
        o_b = sim96_by_variant["bal"][lid]
        o_h = sim96_by_variant["hdr"][lid]
        o_x = sim(v3_xmp_all[xmp_by_flog2_id[lid]], x_pal96)
        m_bh = trainer.compute_delta_e_metrics(torch.from_numpy(o_b), torch.from_numpy(o_h))
        m_bx = trainer.compute_delta_e_metrics(torch.from_numpy(o_b), torch.from_numpy(o_x))
        m_hx = trainer.compute_delta_e_metrics(torch.from_numpy(o_h), torch.from_numpy(o_x))
        lb, lh, lx = trainer.srgb_to_lab_np(o_b), trainer.srgb_to_lab_np(o_h), trainer.srgb_to_lab_np(o_x)
        md.append(
            f"| `{lid}` | {m_bh['de00_mean']:.2f} / {m_bh['de00_p95']:.2f} | {m_bx['de00_mean']:.2f} | "
            f"{np.mean(lb[:,0]-lx[:,0]):+.2f}/{np.mean(np.hypot(lb[:,1],lb[:,2])-np.hypot(lx[:,1],lx[:,2])):+.2f} | "
            f"{m_hx['de00_mean']:.2f} | {np.mean(lh[:,0]-lx[:,0]):+.2f}/{np.mean(np.hypot(lh[:,1],lh[:,2])-np.hypot(lx[:,1],lx[:,2])):+.2f} |"
        )

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    (OUT_DIR / "compare_report.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"QC Report saved: {OUT_DIR / 'compare_report.md'} | failures={len(all_fails)}", flush=True)
    for f in all_fails:
        print("  FAIL:", f, flush=True)

    if do_pack:
        if all_fails:
            print("SKIPPED --pack due to QC failures!", flush=True)
            return False
        for variant in ("bal", "hdr"):
            manifest = [
                {"json": str(OUT_DIR / f"json_{variant}" / f"{it['id']}.json"), "id": it["id"], "name": it["name"], "short": it["short"]}
                for it in FLOG2_SPECS
            ]
            blob = pz.pack_zplook_bundle(manifest, version=pz.ZPLOOK_VERSION_V2)
            out_pack = REPO_ROOT / "assets" / "lut" / str(VARIANTS[variant]["pack_name"])
            out_pack.write_bytes(blob)
            print(f"PACKED {variant}: {out_pack} ({len(blob)}B)", flush=True)

    return len(all_fails) == 0


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description="富士官方 F-Log2 65Grid 两版重训与打包")
    ap.add_argument("--workers", type=int, default=6)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--pack", action="store_true")
    ap.add_argument("--report-only", action="store_true")
    args = ap.parse_args()

    for p in [CALIB_JSON, WB_JSON]:
        if not p.exists():
            raise FileNotFoundError(str(p))
    for it in FLOG2_SPECS:
        if not (FLOG2_DIR / it["cube"]).exists():
            raise FileNotFoundError(str(FLOG2_DIR / it["cube"]))

    recipes_by_variant: dict[str, dict[str, dict[str, Any]]] = {"bal": {}, "hdr": {}}
    if args.report_only:
        for v in ("bal", "hdr"):
            for it in FLOG2_SPECS:
                recipes_by_variant[v][it["id"]] = json.loads((OUT_DIR / f"json_{v}" / f"{it['id']}.json").read_text(encoding="utf-8"))
    else:
        t0 = time.perf_counter()
        tasks: list[tuple[str, dict[str, Any], bool]] = []
        for v in ("bal", "hdr"):
            for it in FLOG2_SPECS:
                tasks.append((v, it, args.force))
        done = 0
        with concurrent.futures.ProcessPoolExecutor(max_workers=max(1, args.workers)) as ex:
            futs = [ex.submit(train_one_worker, t) for t in tasks]
            for fut in concurrent.futures.as_completed(futs):
                v, lid, dt, rec = fut.result()
                recipes_by_variant[v][lid] = rec
                done += 1
                m = rec["metrics"]
                print(
                    f"[{done:02d}/{len(tasks):02d}] {v.upper():<3} {lid:<14} {dt:5.1f}s | "
                    f"dE00={m['quantized_mean_delta_e00']:.3f} p95={m['quantized_p95_delta_e00']:.3f} "
                    f"Live={m['live_vs_photo_mean_delta_e00']:.3f}",
                    flush=True,
                )
        print(f"Trained {len(tasks)} looks in {time.perf_counter() - t0:.1f}s", flush=True)

    ok = run_qc_compare_and_pack(recipes_by_variant, do_pack=args.pack)
    print(f"ALL_DONE ok={ok}", flush=True)
    return 0 if ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
