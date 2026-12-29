#!/usr/bin/env python3
"""
将 shenmintao/V-Log-Alchemy (Apache-2.0) 中 11 款 ZV-E10 缺位经典风格
转换训练为索尼 BIONZ X 硬件参数包 (.json -> .zplook)。

上游来源声明:
  https://github.com/shenmintao/V-Log-Alchemy (Apache License 2.0)
  详见 build-looks/vlog_alchemy/LICENSE

用法:
  uv run --with torch --with numpy --with scipy --with pillow python tools/train_vlog_alchemy.py
  uv run --with numpy python tools/train_vlog_alchemy.py --pack-only
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "tools"
VLOG_DIR = REPO_ROOT / "build-looks" / "vlog_alchemy"
JSON_OUT_DIR = VLOG_DIR / "json"
DEFAULT_V2_JSON_DIR = REPO_ROOT / "build-looks" / "retrain_v2_fixed"
CALIB_JSON = REPO_ROOT / "docs" / "zve10_calibrated_response.json"
WB_TELEMETRY_JSON = REPO_ROOT / "docs" / "zve10_wb_telemetry.json"

sys.path.insert(0, str(TOOLS_DIR))
sys.path.insert(0, str(REPO_ROOT / "build-looks"))

import pack_zplook as pz  # noqa: E402

MONO_IDS = {"red-achromic", "fuji-acros"}

VLOG_ALCHEMY_SPECS: list[dict[str, str]] = [
    {
        "id": "leica-classic",
        "name": "Leica_Classic",
        "short": "L-Cls",
        "cube": "Luts/Leica/L-Log_to_Classic_VLog.cube",
    },
    {
        "id": "leica-natural",
        "name": "Leica_Natural",
        "short": "L-Nat",
        "cube": "Luts/Leica/L-Log_to_Natural_VLog.cube",
    },
    {
        "id": "red-ipp2-soft",
        "name": "RED_IPP2Soft",
        "short": "RED-S",
        "cube": "Luts/RED/REC709_MEDIUM_CONTRAST_Soft_VLog.cube",
    },
    {
        "id": "red-filmbias",
        "name": "RED_FilmBias",
        "short": "RED-F",
        "cube": "Luts/Nikon/RED_FilmBias_Rec2020_N-Log_to_Rec709_BT1886_VLog.cube",
    },
    {
        "id": "red-bleach",
        "name": "RED_Bleach",
        "short": "RED-B",
        "cube": "Luts/Nikon/RED_FilmBiasBleachBypass_Rec2020_N-Log_to_Rec709_BT1886_VLog.cube",
    },
    {
        "id": "red-offset",
        "name": "RED_Offset",
        "short": "RED-O",
        "cube": "Luts/Nikon/RED_FilmBiasOffset_Rec2020_N-Log_to_Rec709_BT1886_VLog.cube",
    },
    {
        "id": "red-achromic",
        "name": "RED_Achromic",
        "short": "RED-BW",
        "cube": "Luts/Nikon/RED_Achromic_Rec2020_N-Log_to_Rec709_VLog.cube",
    },
    {
        "id": "cineon-2383",
        "name": "Kodak_2383",
        "short": "2383",
        "cube": "Luts/Cineon/Cineon_to_Kodak_2383_D65_VLog.cube",
    },
    {
        "id": "cineon-3513",
        "name": "Fuji_3513DI",
        "short": "3513",
        "cube": "Luts/Cineon/Cineon_to_Fuji_3513DI_D65_VLog.cube",
    },
    {
        "id": "fuji-acros",
        "name": "Acros",
        "short": "ACROS",
        "cube": "Luts/Fujifilm/FLog2C_to_ACROS_VLog.cube",
    },
    {
        "id": "nikon-nlog709",
        "name": "Nikon_NLog",
        "short": "NLog",
        "cube": "Luts/Nikon/N-Log_BT2020_to_REC709_BT1886_VLog.cube",
    },
]


def train_all(
    only_ids: set[str] | None = None,
    quick: bool = False,
    overwrite: bool = True,
) -> list[dict[str, Any]]:
    import torch  # noqa: F401
    import train_zve10_look as trainer

    JSON_OUT_DIR.mkdir(parents=True, exist_ok=True)
    calib_data = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    wb_data = json.loads(WB_TELEMETRY_JSON.read_text(encoding="utf-8"))

    results: list[dict[str, Any]] = []
    t_all = time.time()
    for idx, spec in enumerate(VLOG_ALCHEMY_SPECS, start=1):
        lid = spec["id"]
        if only_ids and lid not in only_ids:
            continue
        out_json = JSON_OUT_DIR / f"{lid}.json"
        if out_json.exists() and not overwrite:
            print(f"[{idx:02d}/11] SKIP existing {lid}")
            continue

        cube_path = VLOG_DIR / spec["cube"]
        if not cube_path.exists():
            raise FileNotFoundError(f"缺少源 .cube 文件: {cube_path}")

        t0 = time.time()
        src_np, tgt_np, gray_np, cube_title = trainer.build_training_samples_from_cube(
            cube_path,
            input_space="vlog",
            ev_shift=0.0,
            hdr_headroom_ev=1.0,
        )
        is_mono = lid in MONO_IDS
        source_meta = {
            "type": "cube",
            "repo": "shenmintao/V-Log-Alchemy",
            "license": "Apache-2.0",
            "file": spec["cube"],
            "title": cube_title,
            "input_space": "vlog",
            "ev_shift": 0.0,
            "hdr_headroom_ev": 1.0,
        }
        kwargs: dict[str, Any] = dict(
            src_np=src_np,
            tgt_np=tgt_np,
            is_gray_np=gray_np,
            calib_data=calib_data,
            name=spec["name"],
            source_meta=source_meta,
            preserve_gray=0.08,
            max_cross=0 if is_mono else -1,
            skin_weight=2.0,
            lut_lap_w=0.008,
            lut_norm_w=0.025,
            hdr_headroom_ev=1.0,
            wb_telemetry=wb_data,
            wb_reg=0.02,
        )
        if quick:
            kwargs.update(
                steps_stage1=120,
                steps_stage2_coef=100,
                steps_stage2_joint=200,
                steps_stage2_live=30,
                steps_stage3_wb=60,
            )

        recipe, _ = trainer.train_look(**kwargs)
        out_json.write_text(json.dumps(recipe, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

        m = recipe["metrics"]
        wb_m = m.get("wb_de00_by_point") or {}
        pm = recipe["photo"]["mat3x3"]
        row_diff = max(
            abs(pm[c] - pm[3 + c]) for c in range(3)
        )
        row_diff = max(
            row_diff,
            max(abs(pm[c] - pm[6 + c]) for c in range(3)),
            max(abs(pm[3 + c] - pm[6 + c]) for c in range(3)),
        )
        dt = time.time() - t0
        s3_str = (
            f"S3={'Y' if wb_m.get('accepted') else 'P1'}(mp1={wb_m.get('max_drift_vs_p1_lsb', '-')})"
            if wb_m
            else "MONO"
        )
        print(
            f"[{idx:02d}/11] {lid:15s} ({dt:4.1f}s) | "
            f"dE00={m['quantized_mean_delta_e00']:.3f} p95={m['quantized_p95_delta_e00']:.3f} "
            f"Live={m['live_vs_photo_mean_delta_e00']:.3f} mat_diff={row_diff} | {s3_str} | "
            f"mono={m['monotone_ok']} bounds={m['hardware_bounds_ok']}"
        )
        results.append(recipe)

    print(f"All requested looks finished in {time.time() - t_all:.1f}s")
    return results


def run_qc_report() -> tuple[bool, list[dict[str, Any]]]:
    import train_zve10_look as trainer

    wb_data = json.loads(WB_TELEMETRY_JSON.read_text(encoding="utf-8"))
    wb_weights = {s["name"]: s["sampled_chroma_weights"] for s in wb_data["samples"]}
    w_6500 = wb_weights["6500K"]
    w_3200 = wb_weights["3200K"]

    all_ok = True
    rows: list[dict[str, Any]] = []
    md = [
        "# V-Log-Alchemy 11 款扩充滤镜训练与 Stage 3 QC 报告",
        "",
        "| # | ID | 名称 | 短名 | D65 ΔE00 / p95 | Live ΔE00 | 3200K c[5] | mp1(LSB) | mat_diff | Stage 3 | 状态 |",
        "|---|---|---|---|---|---|---|---|---|---|---|",
    ]

    for idx, spec in enumerate(VLOG_ALCHEMY_SPECS, start=1):
        lid = spec["id"]
        jp = JSON_OUT_DIR / f"{lid}.json"
        if not jp.exists():
            all_ok = False
            md.append(f"| {idx:02d} | `{lid}` | `{spec['name']}` | `{spec['short']}` | MISSING | - | - | - | - | - | FAIL |")
            continue

        r = json.loads(jp.read_text(encoding="utf-8"))
        m = r["metrics"]
        d65 = float(m["quantized_mean_delta_e00"])
        p95 = float(m["quantized_p95_delta_e00"])
        lv = float(m["live_vs_photo_mean_delta_e00"])
        pm = r["photo"]["mat3x3"]
        pc = r["photo"]["coef8"]
        mat_diff = max(
            max(abs(pm[c] - pm[3 + c]), abs(pm[c] - pm[6 + c]), abs(pm[3 + c] - pm[6 + c]))
            for c in range(3)
        )
        ok = bool(m["monotone_ok"]) and bool(m["hardware_bounds_ok"])
        notes: list[str] = []
        if not m["monotone_ok"]:
            notes.append("monotone=false")
        if not m["hardware_bounds_ok"]:
            notes.append("bounds=false")
        if lv >= 1.2:
            ok = False
            notes.append(f"live={lv:.2f}")
        if lid in MONO_IDS and mat_diff > 48:
            ok = False
            notes.append(f"mono_mat_diff={mat_diff}")

        dyn = r.get("dyn_chroma")
        wb_m = m.get("wb_de00_by_point") or {}
        if lid in MONO_IDS:
            c32_5_s, mp1_s, s3_s = "-", "-", "MONO"
        else:
            p1_d1, p1_d2, p1_ref, _ = trainer.compute_p1_dyn_chroma_params(pc)
            if dyn is not None:
                d1, d2, ref = dyn["d1"], dyn["d2"], dyn["ref_offset"]
            else:
                d1, d2, ref = p1_d1, p1_d2, p1_ref
            c65 = trainer.eval_dyn_coef8_int(pc, trainer.K_ST_CORR_6500K, w_6500, d1, d2, ref)
            c65_p1 = trainer.eval_dyn_coef8_int(pc, trainer.K_ST_CORR_6500K, w_6500, p1_d1, p1_d2, p1_ref)
            c32 = trainer.eval_dyn_coef8_int(pc, trainer.K_ST_CORR_6500K, w_3200, d1, d2, ref)
            mp1 = 0
            for s in wb_data["samples"]:
                wt = s["sampled_chroma_weights"]
                ck = trainer.eval_dyn_coef8_int(pc, trainer.K_ST_CORR_6500K, wt, d1, d2, ref)
                ck_p1 = trainer.eval_dyn_coef8_int(pc, trainer.K_ST_CORR_6500K, wt, p1_d1, p1_d2, p1_ref)
                for ch in range(4, 8):
                    mp1 = max(mp1, abs((ck[ch] - c65[ch]) - (ck_p1[ch] - c65_p1[ch])))
            c32_5_s, mp1_s = str(c32[5]), str(mp1)
            if mp1 > 20:
                ok = False
                notes.append(f"mp1={mp1}")
            s3_s = "S3" if wb_m.get("accepted") else "P1"

        if not ok:
            all_ok = False
        status = "PASS" if ok else f"FAIL ({','.join(notes)})"
        md.append(
            f"| {idx:02d} | `{lid}` | `{spec['name']}` | `{spec['short']}` | "
            f"{d65:.3f} / {p95:.3f} | {lv:.3f} | {c32_5_s} | {mp1_s} | {mat_diff} | {s3_s} | {status} |"
        )
        rows.append(
            {
                "id": lid,
                "name": spec["name"],
                "short": spec["short"],
                "dE00": round(d65, 3),
                "p95": round(p95, 3),
                "live": round(lv, 3),
                "mp1": mp1_s,
                "mat_diff": mat_diff,
                "stage3": s3_s,
                "ok": ok,
            }
        )

    report_path = VLOG_DIR / "qc_report.md"
    report_path.write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"QC report written: {report_path} (all_ok={all_ok})")
    return all_ok, rows


def pack_bundles() -> None:
    """V-Log-Alchemy 11 款已并入 V3 主包（assets/lut/zvp_default.zplook），不再生成独立包。
    将 build-looks/vlog_alchemy 下的 11 个 JSON 同步到 build-looks/v3/json，便于 V3 重新打包。"""
    dst = REPO_ROOT / "build-looks" / "v3" / "json"
    dst.mkdir(parents=True, exist_ok=True)
    for spec in VLOG_ALCHEMY_SPECS:
        src = JSON_OUT_DIR / f"{spec['id']}.json"
        if not src.exists():
            raise FileNotFoundError(f"缺少 V-Log-Alchemy JSON: {src}")
        shutil.copy2(src, dst / f"{spec['id']}.json")
    print(
        f"Synced {len(VLOG_ALCHEMY_SPECS)} V-Log-Alchemy looks -> {dst} "
        "(已并入 V3 主包，不再生成独立 zvp_vlog_alchemy_11.zplook；请通过 tools/retrain_v3_all.py 刷新 V3 资产)"
    )


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    parser = argparse.ArgumentParser(description="训练并打包 V-Log-Alchemy 11 款扩充滤镜")
    parser.add_argument("--only", nargs="*", default=None, help="仅训练指定 look_id")
    parser.add_argument("--quick", action="store_true", help="快速模式")
    parser.add_argument("--no-overwrite", action="store_true", help="跳过已有 JSON")
    parser.add_argument("--pack-only", action="store_true", help="仅做 QC 与打包，跳过训练")
    args = parser.parse_args()

    if not args.pack_only:
        train_all(
            only_ids=set(args.only) if args.only else None,
            quick=args.quick,
            overwrite=not args.no_overwrite,
        )

    ok, _ = run_qc_report()
    if not ok:
        print("[WARN] 部分滤镜未通过 QC 门禁，暂不自动覆写 V2 内置包；请先检查 qc_report.md！")
        return 2

    pack_bundles()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
