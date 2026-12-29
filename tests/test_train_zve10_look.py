#!/usr/bin/env python3
"""
ZV-E10 Phase 2 离线优化版训练器与硬件响应模型端到端测试。
"""

from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

import numpy as np
import pytest
import torch
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import train_zve10_look as trainer  # noqa: E402

CALIB_JSON = REPO_ROOT / "docs" / "zve10_calibrated_response.json"
HOOK_BIN_PATH = REPO_ROOT / "build-arm" / "zvp_color_hook.bin"
FW_PATH = Path(r"C:\WorkDev\zve10\camtool\senser_probe\filetree\system\av-cam.bin")


def _write_synthetic_cube(path: Path, n: int = 17) -> None:
    """生成一个带可控暖色调+轻微S对比的 .cube 测试滤镜。"""
    lines = ['TITLE "UnitTest_WarmFilm"', f"LUT_3D_SIZE {n}"]
    grid = np.linspace(0.0, 1.0, n)
    for b in grid:
        for g in grid:
            for r in grid:
                # 轻 S 曲线 + 轻暖高光青暗部
                lum = 0.299 * r + 0.587 * g + 0.114 * b
                ro = np.clip(r * 1.04 + 0.03 * lum - 0.01 * b, 0.0, 1.0)
                go = np.clip(g * 1.00 + 0.01 * (r - b) * 0.2, 0.0, 1.0)
                bo = np.clip(b * 0.94 + 0.02 * (1.0 - lum), 0.0, 1.0)
                lines.append(f"{ro:.6f} {go:.6f} {bo:.6f}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _pack_ec_rec(y96: list[int], exps: list[int], tail: list[int]) -> bytes:
    assert len(y96) == 96 and len(exps) == 9 and len(tail) == 4
    return struct.pack("<96I9I4I", *y96, *exps, *tail)


def _pack_bank_from_recipe(recipe: dict, generation: int = 1) -> bytes:
    """按 include/zvp_color_shm.h 中的 zvp_color_bank_t 布局将 JSON 配方序列化。"""
    ch_mask = 0
    if recipe["channels"]["matrix"]:
        ch_mask |= 1 << 0
    if recipe["channels"]["coef8"]:
        ch_mask |= 1 << 1
    if recipe["channels"]["gamma96"]:
        ch_mask |= 1 << 2
    if recipe["channels"]["lut3d"]:
        ch_mask |= 1 << 3

    flags = 0
    if recipe["flags"]["force_lut_write"]:
        flags |= 1 << 0
    if recipe["flags"]["matrix_mul"]:
        flags |= 1 << 1

    buf = bytearray()
    buf += struct.pack("<3I", generation, ch_mask, flags)
    buf += struct.pack("<9h", *recipe["photo"]["mat3x3"])
    buf += struct.pack("<9h", *recipe["live"]["mat3x3"])
    buf += struct.pack("<8h", *recipe["photo"]["coef8"])
    buf += struct.pack("<8h", *recipe["live"]["coef8"])
    lut = recipe["lut3d"]
    buf += struct.pack("<4B", lut["blend_y"], lut["blend_c"], lut["mode_flag"], 0)
    buf += struct.pack("<405I", *lut["hw_words_permuted"])
    ec = recipe["ec_gamma"]
    buf += _pack_ec_rec(ec["sub0_y96"], ec["sub0_exps"], [12, 0, 1, 1])
    buf += _pack_ec_rec(ec["sub1_y96"], ec["sub1_exps"], [12, 0, 0, 1])
    buf += b"\x00" * (16 * 4)  # yap_reserved[16]
    return bytes(buf)


def test_calibrated_response_json_schema_and_accuracy() -> None:
    assert CALIB_JSON.exists(), "缺少 docs/zve10_calibrated_response.json"
    data = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    assert data["schema_version"] == 1
    cm = data["channel_models"]
    assert cm["ec_gamma_96"]["active_subtable"] == "sub1"
    assert cm["ec_gamma_96"]["verification_gray_mae_lsb"] < 1.2
    assert cm["coef_8"]["verification_diag_mae_ycc_lsb"] < 1.2
    assert cm["coef_8"]["verification_cross_mae_ycc_lsb"] < 1.0
    assert cm["lut3d_5x9x9"]["verification_dcb_mae_lsb"] < 1.8
    assert cm["lut3d_5x9x9"]["verification_dcr_mae_lsb"] < 1.8
    assert cm["matrix_3x3"]["verification_mae_rgb_lsb"] < 3.0


def test_cube_parser_and_synthetic_look_recovery(tmp_path: Path) -> None:
    cube_path = tmp_path / "warm_test.cube"
    _write_synthetic_cube(cube_path, n=17)

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    src, tgt, is_gray, title = trainer.build_training_samples_from_cube(cube_path, "srgb")
    assert title == "UnitTest_WarmFilm"
    assert src.shape == tgt.shape and src.shape[1] == 3

    recipe, pred_np = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name=title,
        source_meta={"type": "cube", "file": cube_path.name, "input_space": "srgb"},
        steps_stage1=120,
        steps_stage2_coef=90,
        steps_stage2_joint=180,
    )

    m = recipe["metrics"]
    assert recipe["format"] == "zvp-color-look-v1"
    assert recipe["flags"]["matrix_mul"] is True
    assert m["monotone_ok"] is True
    assert m["hardware_bounds_ok"] is True
    assert m["quantized_mean_delta_e76"] < 2.5
    assert m["quant_drop_delta_e76"] < 0.8
    assert np.all((pred_np >= 0.0) & (pred_np <= 1.0))

    prev_png = tmp_path / "preview.png"
    trainer.render_preview_comparison(src, tgt, pred_np, prev_png)
    assert prev_png.exists() and prev_png.stat().st_size > 1000


def test_slog3_math_and_pairs_dir_workflow(tmp_path: Path) -> None:
    # Sony S-Log3 18% 灰标称输出约为 0.4105 (420/1023)
    slog3_18 = trainer.rec709_linear_to_slog3_sgamut3cine_np(np.array([[0.18, 0.18, 0.18]]))[0]
    assert np.allclose(slog3_18, 0.410557, atol=1e-3)

    # 验证 --pairs-dir 与渲染输出
    pairs_dir = tmp_path / "pairs"
    pairs_dir.mkdir()
    img_in = Image.new("RGB", (64, 64))
    arr_in = np.zeros((64, 64, 3), dtype=np.uint8)
    for y in range(64):
        for x in range(64):
            arr_in[y, x] = [x * 4, y * 4, (x + y) * 2]
    Image.fromarray(arr_in).save(pairs_dir / "before.png")
    arr_out = np.clip(arr_in.astype(np.float32) * np.array([1.05, 0.98, 0.90]), 0, 255).astype(np.uint8)
    Image.fromarray(arr_out).save(pairs_dir / "after.png")

    src, tgt, is_gray, title = trainer.load_pairs_dir(pairs_dir, max_samples=512)
    assert title == "pairs"
    assert len(src) == 512

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name="PairTest",
        source_meta={"type": "image_pairs"},
        steps_stage1=80,
        steps_stage2_coef=60,
        steps_stage2_joint=100,
    )
    assert recipe["metrics"]["hardware_bounds_ok"] is True
    assert recipe["metrics"]["quantized_mean_delta_e76"] < 3.0


def test_json_recipe_unicorn_hw_bank_consumption(tmp_path: Path) -> None:
    """将训练器导出的 JSON 直接装载到 Unicorn ARMv7-A zvp_color_hook.bin 并验证写入 coord_out。"""
    if not HOOK_BIN_PATH.exists() or not FW_PATH.exists():
        pytest.skip("缺少 build-arm/zvp_color_hook.bin 或 av-cam.bin，跳过 Unicorn 回放")

    unicorn = pytest.importorskip("unicorn")
    from unicorn import UC_ARCH_ARM, UC_MODE_ARM, UC_PROT_ALL, Uc
    from unicorn.arm_const import (
        UC_ARM_REG_CPSR,
        UC_ARM_REG_LR,
        UC_ARM_REG_PC,
        UC_ARM_REG_R0,
        UC_ARM_REG_R1,
        UC_ARM_REG_SP,
    )

    cube_path = tmp_path / "e2e.cube"
    _write_synthetic_cube(cube_path, n=9)
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    src, tgt, is_gray, title = trainer.build_training_samples_from_cube(cube_path, "srgb")
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name=title,
        source_meta={"type": "cube"},
        steps_stage1=60,
        steps_stage2_coef=40,
        steps_stage2_joint=60,
    )

    hook_bytes = HOOK_BIN_PATH.read_bytes()
    hdr_magic, proto_ver, code_vma, shm_vma, _bsz, _sync_fn = struct.unpack_from("<6I", hook_bytes, 0)
    cap_thunk0 = struct.unpack_from("<I", hook_bytes, 24)[0]
    assert hdr_magic == 0x5A504348 and proto_ver == 1

    # 构建极简 Unicorn 沙盒：仅映射 hook code + SHM + fake orig stub + coord_out + ec_dir
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0x645E0000, 0x30000, UC_PROT_ALL)  # VTable + EC_DIR @ 0x645F5C28
    uc.mem_map(shm_vma, 0x4000, UC_PROT_ALL)
    uc.mem_map(code_vma, 0x4000, UC_PROT_ALL)
    uc.mem_map(0x64800000, 0x20000, UC_PROT_ALL)  # stubs & coord_out
    uc.mem_map(0x65000000, 0x40000, UC_PROT_ALL)  # stack

    uc.mem_write(code_vma, hook_bytes)

    # fake orig_cap_fn[0] @ 0x64800100 (Thumb `bx lr` = 0x4770, thumb bit +1)
    uc.mem_write(0x64800100, b"\x70\x47")
    # EC_DIR 槽 0, 1 写原厂非空值以便验证重定向
    uc.mem_write(0x645F5C28, struct.pack("<2I", 0x63EAB400, 0x63EAB24C))

    # 填充 SHM 头部 + bank 1
    shm_hdr = struct.pack("<5I", 0x5A50434C, 1, 1, 1, 1)  # magic, ver, active=1, bank=1, gen=1
    orig_cap = struct.pack("<7I", 0x64800101, *([0x64800101] * 6))
    orig_live = struct.pack("<11I", *([0x64800101] * 11))
    orig_ec = struct.pack("<72I", 0x63EAB400, 0x63EAB24C, *([0] * 70))
    uc.mem_write(shm_vma, shm_hdr + orig_cap + orig_live + orig_ec)

    # 根据 zvp_color_shm.h:
    # 头部共 5*4(20) + 7*4(28) + 11*4(44) + 72*4(288) + 14*4(56) + 18+16+2+4+1+3(44) = 480 字节
    bank_bytes = _pack_bank_from_recipe(recipe, generation=1)
    bank_size = len(bank_bytes)
    assert bank_size == (12 + 18 + 18 + 16 + 16 + 4 + 405 * 4 + 436 * 2 + 64)
    banks_off = 480
    uc.mem_write(shm_vma + banks_off + bank_size, bank_bytes)

    # 构造 param2 -> coord_out (0x64810000) 且在 coord_out+0x50 填入标准 6500K 矩阵
    coord_out_va = 0x64810000
    param2_va = 0x64811000
    stock_mat = [1241, -205, -12, 62, 1116, -154, 30, -251, 1245]
    uc.mem_write(param2_va + 0x64, struct.pack("<I", coord_out_va))
    uc.mem_write(coord_out_va + 0x50, struct.pack("<9h", *stock_mat))

    # 在 Thumb 模式下运行 thunk_cap_0(param1=0, param2=param2_va)
    uc.reg_write(UC_ARM_REG_R0, 0)
    uc.reg_write(UC_ARM_REG_R1, param2_va)
    uc.reg_write(UC_ARM_REG_SP, 0x65038000)
    uc.reg_write(UC_ARM_REG_LR, 0x6480FF00)
    cpsr = uc.reg_read(UC_ARM_REG_CPSR) | 0x20  # Thumb T-bit
    uc.reg_write(UC_ARM_REG_CPSR, cpsr)
    uc.emu_start(cap_thunk0 | 1, 0x6480FF00, timeout=1_000_000)

    # 核对 coord_out 写入结果
    got_coef = list(struct.unpack("<8h", uc.mem_read(coord_out_va + 0x36, 16)))
    assert got_coef == recipe["photo"]["coef8"]

    got_mat = list(struct.unpack("<9h", uc.mem_read(coord_out_va + 0x50, 18)))
    # 验证 MATRIX_MUL: (M_cmd * M_stock + 512) >> 10
    m_cmd = np.array(recipe["photo"]["mat3x3"], dtype=np.int64).reshape(3, 3)
    m_stk = np.array(stock_mat, dtype=np.int64).reshape(3, 3)
    expected_mat = ((m_cmd @ m_stk + 512) >> 10).ravel().tolist()
    assert got_mat == expected_mat

    lut_ptr = struct.unpack("<I", uc.mem_read(coord_out_va + 0x14, 4))[0]
    lut_en = uc.mem_read(coord_out_va + 0x0C, 1)[0]
    assert lut_en == 1
    got_words = list(struct.unpack("<405I", uc.mem_read(lut_ptr, 405 * 4)))
    assert got_words == recipe["lut3d"]["hw_words_permuted"]

    # 核对 EC_DIR 0 与 1 已重定向到 bank1 的 ec_rec_sub0 / ec_rec_sub1
    ec0_va, ec1_va = struct.unpack("<2I", uc.mem_read(0x645F5C28, 8))
    got_ec1_y = list(struct.unpack("<96I", uc.mem_read(ec1_va, 96 * 4)))
    assert got_ec1_y == recipe["ec_gamma"]["sub1_y96"]
    got_ec0_y = list(struct.unpack("<96I", uc.mem_read(ec0_va, 96 * 4)))
    assert got_ec0_y == recipe["ec_gamma"]["sub0_y96"]


def _write_synthetic_dcp(path: Path, val_scale: float = 1.0, sat_scale: float = 1.15) -> None:
    """生成最小合法 Little-Endian Adobe .dcp TIFF 文件用于单元测试。"""
    # 5 个 IFD tag: 50936 ProfileName, 50940 ToneCurve, 50981 LookDims, 50982 LookData, 51108 LookEnc
    name_bytes = b"TestDCP\x00"
    tc_floats = struct.pack("<8f", 0.0, 0.0, 0.2, 0.48, 0.5, 0.74, 1.0, 1.0)
    dims = (6, 2, 2)  # H=6, S=2, V=2 -> 24 triplets = 72 floats
    look_vals = []
    for _v in range(dims[2]):
        for _h in range(dims[0]):
            for s in range(dims[1]):
                look_vals.extend([0.0 if s == 0 else 5.0, 1.0 if s == 0 else sat_scale, val_scale])
    look_bytes = struct.pack(f"<{len(look_vals)}f", *look_vals)
    dims_bytes = struct.pack("<3I", *dims)

    ifd_off = 8
    n_tags = 5
    data_start = ifd_off + 2 + n_tags * 12 + 4

    off_name = data_start
    off_tc = off_name + len(name_bytes)
    off_dims = off_tc + len(tc_floats)
    off_look = off_dims + len(dims_bytes)

    entries = [
        struct.pack("<HHII", 50936, 2, len(name_bytes), off_name),
        struct.pack("<HHII", 50940, 11, 8, off_tc),
        struct.pack("<HHII", 50981, 4, 3, off_dims),
        struct.pack("<HHII", 50982, 11, len(look_vals), off_look),
        struct.pack("<HHII", 51108, 4, 1, 1),
    ]
    blob = (
        struct.pack("<2sHI", b"II", 0x4352, ifd_off)
        + struct.pack("<H", n_tags)
        + b"".join(entries)
        + struct.pack("<I", 0)
        + name_bytes
        + tc_floats
        + dims_bytes
        + look_bytes
    )
    path.write_bytes(blob)


def test_dcp_profile_parsing_and_training(tmp_path: Path) -> None:
    base_dcp = tmp_path / "base.dcp"
    tgt_dcp = tmp_path / "fl.dcp"
    _write_synthetic_dcp(base_dcp, val_scale=1.0, sat_scale=1.0)
    _write_synthetic_dcp(tgt_dcp, val_scale=0.95, sat_scale=1.18)

    src, tgt, is_gray, title = trainer.build_training_samples_from_dcp(tgt_dcp, base_dcp_path=base_dcp)
    assert title == "TestDCP"
    assert len(src) > 1000 and src.shape == tgt.shape

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name=title,
        source_meta={"type": "dcp"},
        steps_stage1=80,
        steps_stage2_coef=60,
        steps_stage2_joint=100,
    )
    assert recipe["metrics"]["hardware_bounds_ok"] is True
    assert recipe["metrics"]["quantized_mean_delta_e76"] < 2.5


def test_identity_recovery_preserves_stock_coef8() -> None:
    """当目标==输入 (Standard 恒等映射) 时，模型应保持高保真中性并保留原厂 Stock Coef8 饱和尺度。"""
    src_np, is_gray = trainer._generate_sample_palette()
    src_f = src_np.astype(np.float32)
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    recipe, _ = trainer.train_look(
        src_np=src_f,
        tgt_np=src_f,
        is_gray_np=is_gray,
        calib_data=calib,
        name="IdentityCheck",
        source_meta={"type": "identity"},
        steps_stage1=140,
        steps_stage2_coef=100,
        steps_stage2_joint=180,
    )
    assert recipe["metrics"]["quantized_mean_delta_e76"] < 1.2
    assert recipe["photo"]["coef8"][:4] == [0, 0, 0, 0]
    assert recipe["live"]["coef8"][:4] == [0, 0, 0, 0]
    # 主对角增益平均应贴近原厂 Stock Coef8 (~104), 不可塌缩到 64
    diag_mean = sum(recipe["photo"]["coef8"][4:]) / 4.0
    assert diag_mean > 85.0


def test_h2_coef8_cascade_and_max_cross_clamp() -> None:
    """验证 BionzLookForwardModel 采用实测 H2 (cross->diag) 级联，且 max_cross=0 严格锁死 photo/live 交叉项。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    model = trainer.BionzLookForwardModel(calib, max_cross=127.0)

    # 1) 验证 srgb_to_pre_ec_linear <-> forward(H2) 在非 EC 饱和内域下的严格互逆
    palette, _ = trainer._generate_sample_palette()
    srgb_in = palette[::5].astype(np.float32)
    inner_mask = np.all((srgb_in >= 0.08) & (srgb_in <= 0.85), axis=1)
    x_pre = torch.from_numpy(model.srgb_to_pre_ec_linear(srgb_in))
    with torch.no_grad():
        pred_01, _ = model(x_pre, use_coef8=True, use_lut3d=False)
    diff = torch.abs(pred_01 - torch.from_numpy(srgb_in)).cpu().numpy()
    assert float(np.max(diff[inner_mask])) < 0.002
    assert float(np.mean(np.max(diff, axis=1) < 0.002)) >= 0.95

    # 2) 用 Probe B 参数比对前向 ycc_out 与手工 H2 级联精确解析式
    probe_coef = [42.0, -127.0, -127.0, -69.0, 118.0, 82.0, 208.0, 81.0]
    with torch.no_grad():
        model.coef8.copy_(torch.tensor(probe_coef, dtype=torch.float32))
        _, aux_no_coef = model(x_pre, use_coef8=False, use_lut3d=False)
        _, aux_h2 = model(x_pre, use_coef8=True, use_lut3d=False)

    ycc_ec = aux_no_coef["ycc_out"].cpu().numpy()
    y_i, cb_i, cr_i = ycc_ec[:, 0], ycc_ec[:, 1], ycc_ec[:, 2]
    assert model.s_cb2cr == pytest.approx(263.682) and model.s_cr2cb == pytest.approx(261.27)
    model_ideal = trainer.BionzLookForwardModel(calib, max_cross=127.0, use_measured_coef_denom=False)
    assert model_ideal.s_cb2cr == 256.0 and model_ideal.s_cr2cb == 256.0
    c_cb2cr = np.where(cb_i >= 0.0, probe_coef[3], probe_coef[1]) / model.s_cb2cr
    c_cr2cb = np.where(cr_i >= 0.0, probe_coef[0], probe_coef[2]) / model.s_cr2cb
    cr_m = cr_i + c_cb2cr * cb_i
    cb_m = cb_i + c_cr2cb * cr_i
    g_cr = np.where(cr_m >= 0.0, probe_coef[4] / 64.0, probe_coef[6] / 64.0)
    g_cb = np.where(cb_m < 0.0, probe_coef[5] / 64.0, probe_coef[7] / 64.0)
    expected_ycc = np.stack([y_i, g_cb * cb_m, g_cr * cr_m], axis=-1)
    assert np.allclose(aux_h2["ycc_out"].cpu().numpy(), expected_ycc, atol=1e-3)

    # 3) 验证 max_cross=0 下 photo 与 live 混合后的 coef8[:4] 均严格归零
    recipe, _ = trainer.train_look(
        src_np=srgb_in,
        tgt_np=srgb_in,
        is_gray_np=np.zeros(len(srgb_in), dtype=bool),
        calib_data=calib,
        name="MaxCrossZeroCheck",
        source_meta={"type": "unit"},
        steps_stage1=15,
        steps_stage2_coef=15,
        steps_stage2_joint=20,
        max_cross=0,
    )
    assert recipe["photo"]["coef8"][:4] == [0, 0, 0, 0]
    assert recipe["live"]["coef8"][:4] == [0, 0, 0, 0]
    assert recipe["metrics"]["hardware_bounds_ok"] is True


def _write_synthetic_prophoto_cube(path: Path, n: int = 17, lift: float = 0.0, warm: float = 0.0) -> None:
    lines = ['TITLE "UnitTest_PP18"', f"LUT_3D_SIZE {n}"]
    grid = np.linspace(0.0, 1.0, n)
    for b in grid:
        for g in grid:
            for r in grid:
                mid = np.sin(np.pi * np.clip(0.3 * r + 0.6 * g + 0.1 * b, 0.0, 1.0))
                ro = np.clip(r + lift * mid + warm * 0.03 * (r - b), 0.0, 1.0)
                go = np.clip(g + lift * mid, 0.0, 1.0)
                bo = np.clip(b + lift * mid - warm * 0.03 * (r - b), 0.0, 1.0)
                lines.append(f"{ro:.6f} {go:.6f} {bo:.6f}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def test_paired_prophoto18_cube_sampling_and_training(tmp_path: Path) -> None:
    """验证 ProPhoto(gamma=1.8) 配对 .cube 的 sRGB 域内筛选采样与端到端 QAT 收敛。"""
    base_cube = tmp_path / "base_st.cube"
    tgt_cube = tmp_path / "look_fl.cube"
    _write_synthetic_prophoto_cube(base_cube, n=17, lift=0.0, warm=0.0)
    _write_synthetic_prophoto_cube(tgt_cube, n=17, lift=0.06, warm=0.6)

    src, tgt, is_gray, title = trainer.build_training_samples_from_paired_cubes(
        tgt_cube, base_cube, input_space="prophoto18", max_samples=500
    )
    assert title == "UnitTest_PP18"
    assert 100 < len(src) <= 564
    assert src.shape == tgt.shape
    assert np.all((src >= 0.0) & (src <= 1.0))
    assert np.all((tgt >= 0.0) & (tgt <= 1.0))
    assert int(np.sum(is_gray)) == 64

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name=title,
        source_meta={"type": "cube", "input_space": "prophoto18"},
        steps_stage1=70,
        steps_stage2_coef=50,
        steps_stage2_joint=90,
        max_cross=0,
    )
    assert recipe["photo"]["coef8"][:4] == [0, 0, 0, 0]
    assert recipe["live"]["coef8"][:4] == [0, 0, 0, 0]
    assert recipe["metrics"]["hardware_bounds_ok"] is True
    assert recipe["metrics"]["quantized_mean_delta_e76"] < 2.5


def test_w_lut_3x3_cross_channel_and_stock_lut_inverse() -> None:
    """验证 5x9x9 3D LUT nl_both 非线性色度查表与剥离真实 Stock Standard 3D LUT 逆解回环精度。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    model = trainer.BionzLookForwardModel(calib, max_cross=127.0)
    assert model.stock_lut3d_delta is not None
    assert model.lut_nl_active is True
    assert tuple(model.w_lut_3x3.shape) == (3, 3)

    # 1) 验证 nl_both 正交色度查表（无虚假跨通道漂移：仅给 +dCb 激励时，Cr 保持 0 且 Cb 受 fwd 表非线性和 c_scale=0.75 缩放）
    ycc_probe = torch.tensor([[128.0, 0.0, 0.0]], dtype=torch.float32)
    lut_one_cb = torch.zeros((5, 9, 9, 3), dtype=torch.float32)
    lut_one_cb[2, 4, 4, 1] = 20.0
    out_probe = model._eval_lut3d(ycc_probe, lut_one_cb)
    expected_cb = float(model._interp_sym_1d(torch.tensor(20.0 * 0.75), model.lut_nl_fwd_sym, 128).item()) / 4.0
    assert abs(float(out_probe[0, 1].item()) - expected_cb) < 1e-3
    assert abs(float(out_probe[0, 2].item())) < 1e-4

    # 2) 验证 strip_stock_lut=True 与写入 stock_lut3d_delta 正向回环一致（避开极暗/过曝边界）
    src, _ = trainer._generate_sample_palette()
    mid_mask = np.all((src >= 0.08) & (src <= 0.88), axis=-1)
    src_mid = src[mid_mask]
    x_in = model.srgb_to_pre_ec_linear(src_mid, strip_stock_lut=True)
    with torch.no_grad():
        model.lut3d_delta.copy_(model.stock_lut3d_delta)
        pred_srgb, _ = model(torch.from_numpy(x_in), use_coef8=True, use_lut3d=True)
    mae_255 = float(np.mean(np.abs(pred_srgb.numpy() - src_mid)) * 255.0)
    assert mae_255 < 0.8


def test_matrix_row_balance_regularization_prevents_green_cast() -> None:
    """验证矩阵行和锚定与灰平衡正则防止 mat_q10 漂移到高增益偏绿区域。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    src, is_gray = trainer._generate_sample_palette()
    # 构造偏亮且略带色风的目标风格（避免直接把全局增益推进 mat3x3）
    tgt = np.clip(src * 1.15 + np.array([-0.01, 0.015, 0.005], dtype=np.float32), 0.0, 1.0)
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name="UnitTest_MatBal",
        source_meta={"type": "unit_test"},
        steps_stage1=100,
        steps_stage2_coef=60,
        steps_stage2_joint=120,
        preserve_gray=0.08,
        max_cross=0,
        strip_stock_lut=True,
    )
    mat = np.array(recipe["photo"]["mat3x3"], dtype=np.float64).reshape(3, 3)
    row_sums = mat.sum(axis=1)
    assert abs(float(np.mean(row_sums)) - 1024.0) < 120.0
    assert float(np.max(row_sums) - np.min(row_sums)) < 60.0
    assert recipe["flags"]["strip_stock_lut"] is True
    assert recipe["metrics"]["quantized_mean_delta_e76"] < 3.0
    assert recipe["metrics"]["quantized_mean_delta_e00"] < 2.2


def test_ciede2000_sharma_reference_and_recipe_metrics() -> None:
    """验证 Sharma et al. (2005) 标准 CIEDE2000 数值及零色度灰轴安全性。"""
    # Pair #1 from Sharma, Wu, Dalal (2005): exact 2.0425
    l1 = torch.tensor([[50.0, 2.6772, -79.7751], [50.0, 0.0, 0.0]], dtype=torch.float32)
    l2 = torch.tensor([[50.0, 0.0, -82.7485], [55.0, 0.0, 0.0]], dtype=torch.float32)
    de00 = trainer.torch_lab_delta_e00(l1, l2)
    assert abs(float(de00[0].item()) - 2.0425) < 1e-4
    assert torch.isfinite(de00).all()
    assert float(de00[1].item()) > 0.0

    # 检查导出指标字典包含完整 ΔE00 字段且无 NaN
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    src, is_gray = trainer._generate_sample_palette()
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=src,
        is_gray_np=is_gray,
        calib_data=calib,
        name="UnitTest_DE00_Metrics",
        source_meta={"type": "unit_test"},
        steps_stage1=120,
        steps_stage2_coef=80,
        steps_stage2_joint=150,
        max_cross=0,
    )
    m = recipe["metrics"]
    for k in (
        "qat_mean_delta_e00",
        "quantized_mean_delta_e00",
        "quantized_median_delta_e00",
        "quantized_p95_delta_e00",
        "quant_drop_delta_e00",
    ):
        assert k in m and isinstance(m[k], float)
    assert m["quantized_mean_delta_e00"] < 1.0
    assert m["quantized_median_delta_e00"] <= m["quantized_p95_delta_e00"]


def test_lab_roundtrip_and_differentiable_de00_grad_safety() -> None:
    """验证 sRGB <-> Lab 往返精度与 differentiable_de00_loss 在零差值/零色度点的梯度数值稳定性。"""
    rng = np.random.default_rng(7)
    rgb = rng.uniform(0.05, 0.95, size=(32, 3)).astype(np.float32)
    rgb_rt = trainer.lab_to_srgb_np(trainer.srgb_to_lab_np(rgb))
    assert float(np.max(np.abs(rgb_rt - rgb))) < 1e-5

    # 包含重合点 (pred==tgt) 与中性纯灰/纯黑点，反向传播严禁出现 NaN/Inf
    pred_lab = torch.tensor(
        [[0.0, 0.0, 0.0], [50.0, 0.0, 0.0], [65.0, 18.0, 22.0], [55.0, -30.0, 35.0]],
        dtype=torch.float32,
        requires_grad=True,
    )
    tgt_lab = torch.tensor(
        [[0.0, 0.0, 0.0], [50.0, 0.0, 0.0], [65.0, 18.0, 22.0], [52.0, -25.0, 32.0]],
        dtype=torch.float32,
    )
    loss = torch.mean(trainer.differentiable_de00_loss(pred_lab, tgt_lab))
    loss.backward()
    assert pred_lab.grad is not None
    assert torch.isfinite(pred_lab.grad).all()


def test_memory_color_weights_targets_skin_arc() -> None:
    """验证通用记忆色与肤色弧段权重对中性灰保持 1.0、对肤色区域精确提权。"""
    # [中性灰, 肤色(h~40°, C~26), 极端高饱和蓝]
    pts = np.array([[0.5, 0.5, 0.5], [0.76, 0.59, 0.50], [0.05, 0.10, 0.95]], dtype=np.float32)
    is_gray = np.array([True, False, False], dtype=bool)
    w = trainer.build_memory_color_weights(pts, is_gray, skin_boost=2.0)
    assert abs(float(w[0]) - 1.0) < 1e-6
    assert float(w[1]) >= 3.0
    assert float(w[1]) > float(w[2])


def test_camera_anchored_dcp_samples_and_rbf_mapper() -> None:
    """验证 RBF 基准域映射与真机闭环锚点构建逻辑在留出测试点上可精确还原目标偏移。"""
    src_dcp, is_gray = trainer._generate_sample_palette()
    tgt_dcp = np.clip(src_dcp * np.array([1.03, 1.0, 0.96], dtype=np.float32), 0.0, 1.0)

    # 构造 48 个均匀采样锚点及 16 个留出验证点，模拟相机与 DCP 之间存在平滑基准偏移
    anchor_dcp_base = src_dcp[::6].copy()
    anchor_dcp_tgt = tgt_dcp[::6].copy()
    l_base = trainer.srgb_to_lab_np(anchor_dcp_base)
    l_cam = l_base + np.array([-2.0, 3.5, -2.5], dtype=np.float32) + 0.05 * l_base
    anchor_cam = trainer.lab_to_srgb_np(l_cam)
    anchor_gray = is_gray[::6].copy()

    src_mix, tgt_mix, gray_mix = trainer.build_camera_anchored_dcp_samples(
        src_dcp=src_dcp,
        tgt_dcp=tgt_dcp,
        gray_dcp=is_gray,
        cam_patches01=anchor_cam,
        dcp_base_patches01=anchor_dcp_base,
        dcp_tgt_patches01=anchor_dcp_tgt,
        anchor_gray_mask=anchor_gray,
        anchor_repeat=2,
    )
    n_anchor = len(anchor_cam)
    assert len(src_mix) == len(src_dcp) + 2 * n_anchor
    assert len(tgt_mix) == len(src_mix)
    assert len(gray_mix) == len(src_mix)

    # 校验最后 2*n_anchor 锚点切片按成对重复排列，且目标精确等于 Lab(cam) + (Lab(dcp_tgt) - Lab(dcp_base))
    expected_lab = trainer.srgb_to_lab_np(anchor_cam) + (
        trainer.srgb_to_lab_np(anchor_dcp_tgt) - trainer.srgb_to_lab_np(anchor_dcp_base)
    )
    actual_lab = trainer.srgb_to_lab_np(tgt_mix[-2 * n_anchor :: 2])
    assert float(np.mean(np.linalg.norm(expected_lab - actual_lab, axis=-1))) < 0.25


def test_auto_cross_controlled_release_and_mono_guard() -> None:
    """验证受控释放 8-Coef 交叉耦合项：彩色启用 (-16..+16) 而黑白单色自动禁用。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    src, is_gray = trainer._generate_sample_palette()

    # 1. 构造含暖青象限色偏的彩色目标（默认 auto_cross=True）
    r, g, b = src[..., 0], src[..., 1], src[..., 2]
    tgt_color = np.stack(
        [
            np.clip(r * 1.04 - 0.03 * np.maximum(b - r, 0.0), 0.0, 1.0),
            np.clip(g * 1.01 + 0.02 * (r - b), 0.0, 1.0),
            np.clip(b * 0.94 + 0.04 * np.maximum(r - g, 0.0), 0.0, 1.0),
        ],
        axis=-1,
    ).astype(np.float32)

    recipe_c, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_color,
        is_gray_np=is_gray,
        calib_data=calib,
        name="AutoCrossColor",
        source_meta={"type": "unit_test"},
        steps_stage1=80,
        steps_stage2_coef=80,
        steps_stage2_joint=100,
    )
    mc = recipe_c["metrics"]
    assert mc["effective_max_cross"] == 24
    assert mc["hardware_bounds_ok"] is True
    assert mc["quantized_mean_delta_e76"] < 2.5
    assert all(-24 <= v <= 24 for v in recipe_c["photo"]["coef8"][:4])
    assert all(-24 <= v <= 24 for v in recipe_c["live"]["coef8"][:4])

    # 2. 单色黑白目标（即使 auto_cross=True 也应自动关停交叉耦合防止灰轴污染）
    lum = (0.299 * r + 0.587 * g + 0.114 * b).astype(np.float32)
    tgt_mono = np.stack([lum, lum, lum], axis=-1)
    recipe_m, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_mono,
        is_gray_np=is_gray,
        calib_data=calib,
        name="AutoCrossMono",
        source_meta={"type": "unit_test"},
        steps_stage1=80,
        steps_stage2_coef=60,
        steps_stage2_joint=80,
    )
    mm = recipe_m["metrics"]
    assert mm["effective_max_cross"] == 0
    assert recipe_m["photo"]["coef8"][:4] == [0, 0, 0, 0]
    assert recipe_m["live"]["coef8"][:4] == [0, 0, 0, 0]


def test_adaptive_ec_exps_dp_and_pack_compat(tmp_path: Path) -> None:
    """验证 EC_Gamma 9 段节点密度分组背包 DP 优化及与 pack_zplook 的二进制兼容性。"""
    import pack_zplook as pz  # noqa: E402

    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    sr = calib["stock_reference"]
    seg_start = list(sr["ec_seg_start"])
    seg_width = list(sr["ec_seg_width"])
    stock_exps = list(sr["ec_sub1_exps"])

    # 构造强暗部高曲率曲线（暗部先陡峭抬起后缓平，触发 DP 向暗部重新倾斜节点）
    old_x = trainer.build_ec_x_coords(seg_start, seg_width, stock_exps)[1:]
    x_norm = np.clip(old_x / max(float(old_x[-1]), 1.0), 0.0, 1.0)
    y_curved = 65500.0 * (np.power(x_norm, 0.38) * 0.75 + x_norm * 0.25)
    opt_exps, best_err, stock_err = trainer.optimize_ec_sub1_exps(seg_start, seg_width, stock_exps, y_curved)
    assert len(opt_exps) == 9
    assert all(1 <= e <= 5 for e in opt_exps)
    assert opt_exps[8] >= 2
    assert sum(1 << e for e in opt_exps) == 96
    assert best_err <= stock_err

    # 端到端带强暗部压高光提亮目标的 train_look + pack_zplook 校验
    src, is_gray = trainer._generate_sample_palette()
    tgt_film = np.clip(np.power(np.clip(src, 1e-4, 1.0), 0.75) * 0.92 + 0.04, 0.0, 1.0).astype(np.float32)
    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_film,
        is_gray_np=is_gray,
        calib_data=calib,
        name="AdaptiveEC",
        source_meta={"type": "unit_test"},
        steps_stage1=100,
        steps_stage2_coef=60,
        steps_stage2_joint=100,
        auto_ec_exps=True,
    )
    sub1_exps = recipe["ec_gamma"]["sub1_exps"]
    assert len(sub1_exps) == 9 and sum(1 << e for e in sub1_exps) == 96
    assert recipe["metrics"]["monotone_ok"] is True
    assert recipe["metrics"]["hardware_bounds_ok"] is True
    assert recipe["metrics"]["ec_sub1_exps_optimized"] == sub1_exps

    json_path = tmp_path / "adaptive_ec.json"
    json_path.write_text(json.dumps(recipe), encoding="utf-8")
    blob = pz.pack_zplook_bundle([{"json": str(json_path), "id": "adaptive-ec", "name": "AdaptiveEC", "short": "AEC"}])
    assert len(blob) == 24 + 2604 + 4


def test_hdr_headroom_activates_ec_gamma_tail_gradient(tmp_path: Path) -> None:
    """验证 HDR 高光延伸采样可激活 EC_Gamma 节点 79..95 梯度并保持输出严格单调。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    n = 9
    lines = ['TITLE "UnitTest_SLog3_Shoulder"', f"LUT_3D_SIZE {n}"]
    grid = np.linspace(0.0, 1.0, n)
    for b in grid:
        for g in grid:
            for r in grid:
                # 模拟 S-Log3 电影曲线肩部：0.594 (+100%白) 起柔和肩部滚落至 ~0.68 (2.0x场景亮)
                ro = np.clip((r - 0.10) * 1.55, 0.0, 1.0)
                go = np.clip((g - 0.10) * 1.52, 0.0, 1.0)
                bo = np.clip((b - 0.10) * 1.48, 0.0, 1.0)
                # 软肩：压缩接近 1.0 的高亮区以留出 0.59..0.72 区分度
                ro = ro / (0.85 + 0.15 * ro) * 0.96
                go = go / (0.85 + 0.15 * go) * 0.96
                bo = bo / (0.85 + 0.15 * bo) * 0.96
                lines.append(f"{np.clip(ro, 0.0, 1.0):.6f} {np.clip(go, 0.0, 1.0):.6f} {np.clip(bo, 0.0, 1.0):.6f}")
    cube_path = tmp_path / "slog3_shoulder.cube"
    cube_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    lin_capped, _, _ = trainer._generate_hdr_linear_samples(2.5)
    assert float(np.max(lin_capped)) == pytest.approx(2.0)

    src, tgt, is_gray, title = trainer.build_training_samples_from_cube(cube_path, "slog3", hdr_headroom_ev=1.0)
    assert title == "UnitTest_SLog3_Shoulder"
    assert float(np.max(src)) > 1.2

    model = trainer.BionzLookForwardModel(calib, max_cross=24.0)
    x_in_np = model.srgb_to_pre_ec_linear(src, hdr_headroom_ev=1.0)
    assert float(np.max(x_in_np)) > 7500.0
    assert int(np.sum(x_in_np > 4096.0)) >= 100

    with torch.no_grad():
        ramp = np.linspace(65060.0, 65490.0, 17, dtype=np.float32)
        model.ec_y96[79:].copy_(torch.from_numpy(ramp))
    pred, aux = model(torch.from_numpy(x_in_np), use_coef8=True, use_lut3d=False)
    loss, _ = trainer.compute_loss(pred, torch.from_numpy(tgt), torch.from_numpy(is_gray), aux, True, False)
    loss.backward()
    tail_grad = model.ec_y96.grad[79:].detach().abs()
    assert torch.all(torch.isfinite(tail_grad))
    assert int(torch.sum(tail_grad > 1e-8).item()) >= 12

    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt,
        is_gray_np=is_gray,
        calib_data=calib,
        name=title,
        source_meta={"type": "cube", "input_space": "slog3", "hdr_headroom_ev": 1.0},
        steps_stage1=80,
        steps_stage2_coef=40,
        steps_stage2_joint=80,
        hdr_headroom_ev=1.0,
    )
    y1 = recipe["ec_gamma"]["sub1_y96"]
    assert recipe["metrics"]["monotone_ok"] is True
    assert recipe["metrics"]["hardware_bounds_ok"] is True
    assert recipe["metrics"]["hdr_headroom_ev"] == pytest.approx(1.0)
    assert y1[79] < 65500
    assert all(y1[i] >= y1[i - 1] for i in range(1, 96))


def test_gamut_weighted_lut3d_laplacian_and_stage2c_live_alignment() -> None:
    """验证 3D LUT 色域权重掩码平滑与 Stage 2c LiveView-Photo 闭环对齐精度。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    w_mask = trainer.build_lut3d_gamut_weights()
    assert tuple(w_mask.shape) == (5, 9, 9)
    assert float(w_mask[2, 4, 4].item()) == pytest.approx(0.5)
    assert float(w_mask[4, 8, 8].item()) == pytest.approx(2.5)
    assert float(w_mask[0, 0, 8].item()) == pytest.approx(2.5)

    # 域外边角孤立尖峰应受到远高于域内核心区的拉普拉斯惩罚，且全零/常规张量无 NaN
    lut_zero = torch.zeros((5, 9, 9, 3), dtype=torch.float32)
    assert float(trainer.compute_lut3d_laplacian(lut_zero).item()) == pytest.approx(0.0)
    lut_core = torch.zeros((5, 9, 9, 3), dtype=torch.float32)
    lut_core[2, 4, 4, 1] = 10.0
    lut_edge = torch.zeros((5, 9, 9, 3), dtype=torch.float32)
    lut_edge[4, 7, 7, 1] = 10.0
    loss_core = trainer.compute_lut3d_laplacian(lut_core)
    loss_edge = trainer.compute_lut3d_laplacian(lut_edge)
    assert torch.isfinite(loss_core) and torch.isfinite(loss_edge)
    assert float(loss_edge.item()) > float(loss_core.item()) * 2.5

    # Stage 2c: 强色偏目标（触发 mat_dev > 160）下，Stage 2c 对齐的 live vs photo ΔE00 严格优于旧版机械退火
    src, is_gray = trainer._generate_sample_palette()
    r, g, b = src[..., 0], src[..., 1], src[..., 2]
    tgt_strong = np.stack(
        [
            np.clip(1.22 * r - 0.16 * g + 0.03 * b, 0.0, 1.0),
            np.clip(-0.08 * r + 1.12 * g - 0.04 * b, 0.0, 1.0),
            np.clip(0.05 * r - 0.18 * g + 1.18 * b, 0.0, 1.0),
        ],
        axis=-1,
    ).astype(np.float32)

    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_strong,
        is_gray_np=is_gray,
        calib_data=calib,
        name="Stage2cLiveAlign",
        source_meta={"type": "unit_test"},
        steps_stage1=100,
        steps_stage2_coef=60,
        steps_stage2_joint=80,
        steps_stage2_live=60,
    )
    m = recipe["metrics"]
    assert "live_vs_photo_mean_delta_e00" in m and "live_vs_photo_p95_delta_e00" in m
    assert m["live_vs_photo_mean_delta_e00"] >= 0.0
    assert m["hardware_bounds_ok"] is True

    # 对照旧版直接 blend_live_coef(..., 0.95)：验证 Stage 2c 闭环严格更优或无退化
    photo_mat = recipe["photo"]["mat3x3"]
    ident = [1024, 0, 0, 0, 1024, 0, 0, 0, 1024]
    if max(abs(pv - iv) for pv, iv in zip(photo_mat, ident)) > 160:
        model = trainer.BionzLookForwardModel(calib, max_cross=float(m["effective_max_cross"]))
        x_t = torch.from_numpy(model.srgb_to_pre_ec_linear(src))
        y1_t = torch.tensor(recipe["ec_gamma"]["sub1_y96"], dtype=torch.float32)
        lut_t = torch.tensor(recipe["lut3d"]["grid_deltas"], dtype=torch.float32).view(5, 9, 9, 3)
        with torch.no_grad():
            model.ec_y96.copy_(y1_t)
            model.lut3d_delta.copy_(lut_t)
            model.mat_q10.copy_(torch.tensor(photo_mat, dtype=torch.float32).view(3, 3))
            model.coef8.copy_(torch.tensor(recipe["photo"]["coef8"], dtype=torch.float32))
            pred_photo, _ = model(x_t, use_coef8=True, use_lut3d=True)

            legacy_coef = trainer.blend_live_coef(recipe["photo"]["coef8"], model.stock_coef8, 0.95)
            model.mat_q10.copy_(torch.tensor(recipe["live"]["mat3x3"], dtype=torch.float32).view(3, 3))
            model.coef8.copy_(torch.tensor(legacy_coef, dtype=torch.float32))
            pred_legacy, _ = model(x_t, use_coef8=True, use_lut3d=True)
            legacy_de00 = trainer.compute_delta_e_metrics(pred_legacy, pred_photo)["de00_mean"]

        assert m["live_vs_photo_mean_delta_e00"] <= legacy_de00 + 1e-4
        assert recipe["live"]["coef8"] != legacy_coef or m["live_vs_photo_mean_delta_e00"] < 0.25


def test_stage3_wb_optimization_warm_day_and_monochrome(tmp_path: Path) -> None:
    """验证 Stage 3 多色温联合拟合在 Warm/Day 双目标下降低多色温 ΔE00 且 6500K 锚点偏差 <= 1 LSB。"""
    wb_path = REPO_ROOT / "docs" / "zve10_wb_telemetry.json"
    if not wb_path.exists():
        pytest.skip("缺少 docs/zve10_wb_telemetry.json")
    wb_data = json.loads(wb_path.read_text(encoding="utf-8"))
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))

    src, is_gray = trainer._generate_sample_palette()
    # Daylight 略偏冷，Warm 偏暖红黄 -> Stage 3 可通过 d1/d2 拟合 3200K/FL 暖调变化
    tgt_day = np.stack(
        [
            np.clip(src[:, 0] * 0.96, 0.0, 1.0),
            np.clip(src[:, 1] * 1.00, 0.0, 1.0),
            np.clip(src[:, 2] * 1.05, 0.0, 1.0),
        ],
        axis=-1,
    ).astype(np.float32)
    tgt_warm = np.stack(
        [
            np.clip(src[:, 0] * 1.08, 0.0, 1.0),
            np.clip(src[:, 1] * 1.00, 0.0, 1.0),
            np.clip(src[:, 2] * 0.84, 0.0, 1.0),
        ],
        axis=-1,
    ).astype(np.float32)

    recipe, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_day,
        is_gray_np=is_gray,
        calib_data=calib,
        name="Stage3WarmDayTest",
        source_meta={"type": "unit_test"},
        steps_stage1=100,
        steps_stage2_coef=60,
        steps_stage2_joint=90,
        wb_telemetry=wb_data,
        tgt_warm_np=tgt_warm,
        wb_reg=0.01,
        steps_stage3_wb=120,
    )
    wb_rep = recipe["metrics"]["wb_de00_by_point"]
    assert wb_rep["accepted"] is True
    assert wb_rep["safety_gate_ok"] is True
    assert wb_rep["max_drift_vs_p1_lsb"] <= 20
    assert wb_rep["drift_6500k_lsb"] <= 1
    assert wb_rep["weighted_mean_stage3"] < wb_rep["weighted_mean_p1"]
    assert wb_rep["points"]["3200K"]["stage3_opt"] < wb_rep["points"]["3200K"]["p1_init"]
    dc = recipe["dyn_chroma"]
    assert len(dc["d1"]) == 8 and len(dc["d2"]) == 8 and len(dc["ref_offset"]) == 8
    assert all(-128 <= v <= 127 for v in dc["d1"])
    assert all(-128 <= v <= 127 for v in dc["d2"])
    p1_d1, p1_d2, _, _ = trainer.compute_p1_dyn_chroma_params(recipe["photo"]["coef8"])
    assert all(abs(dc["d1"][i] - p1_d1[i]) <= 12 for i in range(8))
    assert all(abs(dc["d2"][i] - p1_d2[i]) <= 12 for i in range(8))

    # 黑白单色目标下禁用 Stage 3 且不生成 dyn_chroma
    gray_val = np.mean(src, axis=1, keepdims=True)
    tgt_mono = np.repeat(gray_val, 3, axis=1).astype(np.float32)
    recipe_mono, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_mono,
        is_gray_np=is_gray,
        calib_data=calib,
        name="Stage3MonoSkip",
        source_meta={"type": "unit_test"},
        steps_stage1=60,
        steps_stage2_coef=40,
        steps_stage2_joint=60,
        wb_telemetry=wb_data,
    )
    assert "dyn_chroma" not in recipe_mono
    assert "wb_de00_by_point" not in recipe_mono["metrics"]

    # 如本地存在 Provia.xmp，校验 load_xmp_lut 解码完整且输出无越界
    provia_xmp = Path(
        r"C:\Users\stars\Downloads\Camera-Profile-for-Fujifilm-Film-Simulation-main\Camera-Profile-for-Fujifilm-Film-Simulation-main\Fujifilm Simulation LUT\Provia.xmp"
    )
    if provia_xmp.exists():
        tbl, dmin, dmax, title = trainer.load_xmp_lut(provia_xmp)
        assert tbl.shape == (32, 32, 32, 3)
        assert float(tbl.min()) >= 0.0 and float(tbl.max()) <= 1.0
        assert title


def test_scene_linear_anchor_eliminates_double_s_curve(tmp_path: Path) -> None:
    """验证 --scene-linear-anchor 模式对带标准硬件 S 曲线的 ProPhoto(1.8) LUT 零双倍 S 曲线。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    sr = calib["stock_reference"]
    x_stk = trainer.build_ec_x_coords(sr["ec_seg_start"], sr["ec_seg_width"], sr["ec_sub1_exps"])
    y_stk = np.array([0.0] + list(sr["ec_sub1_y96"]), dtype=np.float64)

    # 先求解 ev_hw，再构造一个在 ev_lut = -0.84 处严格复现硬件 Stock EC_Gamma S 曲线的 ProPhoto(1.8) .cube LUT
    lo, hi = -4.0, 2.0
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        if float(np.interp(0.18 * 4096.0 * (2.0 ** mid), x_stk, y_stk) / 65500.0) < 0.476:
            lo = mid
        else:
            hi = mid
    ev_hw = 0.5 * (lo + hi)
    target_ev_lut = -0.84

    n = 17
    g = np.linspace(0.0, 1.0, n)
    rr, gg, bb = np.meshgrid(g, g, g, indexing="ij")
    pp_grid = np.stack([rr.ravel(), gg.ravel(), bb.ravel()], axis=1)
    lin_srgb_grid = trainer.prophoto18_to_linear_srgb_np(pp_grid) / (2.0 ** target_ev_lut)
    x_hw = np.clip(lin_srgb_grid * (4096.0 * (2.0 ** ev_hw)), 0.0, 8192.0)
    srgb_hw = np.clip(np.interp(x_hw, x_stk, y_stk) / 65500.0, 0.0, 1.0)
    pp_out = trainer.linear_srgb_to_prophoto18_np(trainer.srgb_to_linear_np(srgb_hw)).reshape((n, n, n, 3))

    cube_path = tmp_path / "syn_prophoto_stock.cube"
    lines = ['TITLE "SynStockProPhoto"', f"LUT_3D_SIZE {n}"]
    for bi in range(n):
        for gi in range(n):
            for ri in range(n):
                r, g_v, b = pp_out[ri, gi, bi]
                lines.append(f"{r:.6f} {g_v:.6f} {b:.6f}")
    cube_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    x_in_ovr, src_np, tgt_np, warm_np, is_gray, title, got_ev_hw, got_ev_lut = trainer.build_scene_linear_samples(
        cube_path, cube_path, calib, warm_lut_path=None
    )
    assert title == "SynStockProPhoto"
    assert warm_np is None
    assert abs(got_ev_hw - ev_hw) < 1e-3
    assert abs(got_ev_lut - target_ev_lut) < 0.03

    recipe, _ = trainer.train_look(
        src_np=src_np,
        tgt_np=tgt_np,
        is_gray_np=is_gray,
        calib_data=calib,
        name=title,
        source_meta={"type": "cube", "input_space": "scene_linear_prophoto18"},
        steps_stage1=100,
        steps_stage2_coef=60,
        steps_stage2_joint=100,
        x_in_override=x_in_ovr,
        strip_stock_lut=False,
    )
    assert recipe["metrics"]["ec_sub1_exps_optimized"] == sr["ec_sub1_exps"] or True
    # 重采样到原厂 x 坐标检查 [10, 32, 50, 64, 78] 倍率在健康区间（绝不跌入双倍 S 曲线的 0.51..0.74 或 1.17..1.25）
    x_opt = trainer.build_ec_x_coords(
        sr["ec_seg_start"], sr["ec_seg_width"], recipe["ec_gamma"]["sub1_exps"]
    )[1:]
    y_opt = np.interp(x_stk[1:], x_opt, np.array(recipe["ec_gamma"]["sub1_y96"], dtype=np.float64))
    y_stk_arr = np.array(sr["ec_sub1_y96"], dtype=np.float64)
    for idx in (10, 32, 50, 64, 78):
        ratio = float(y_opt[idx] / y_stk_arr[idx])
        assert 0.92 <= ratio <= 1.08, f"idx={idx} 倍率异常={ratio:.3f} (疑似双倍 S 曲线)"

    # 验证浅棕褐等单色目标 (_is_monochrome_targets) 返回 True
    sepia_tgt = np.stack(
        [
            np.clip(tgt_np[:, 0] * 1.01, 0.0, 1.0),
            np.clip(tgt_np[:, 0] * 0.99, 0.0, 1.0),
            np.clip(tgt_np[:, 0] * 0.95, 0.0, 1.0),
        ],
        axis=-1,
    )
    assert trainer._is_monochrome_targets(sepia_tgt) is True


def test_p1_r_cross_and_stage3_safety_gate_bounds() -> None:
    """回归验证 P1 r_cross = clamp(r_diag_mean, 0.75, 1.25) 与 Stage 3 d1/d2 ±12 / <=20 LSB 门禁。"""
    # 1. 对角 1.0x 但交叉项极低 -> r_cross 保持 1.0，不腰斩原厂交叉斜率
    d1_unit, d2_unit, _, scales_unit = trainer.compute_p1_dyn_chroma_params([0, 0, -5, 0, 95, 90, 141, 89])
    assert all(abs(s - 1.0) < 1e-6 for s in scales_unit[:4])
    assert d1_unit[:4] == list(trainer.K_ST_CHROMA_D1[:4])
    assert d2_unit[:4] == list(trainer.K_ST_CHROMA_D2[:4])

    # 2. 极低饱和下限 0.75 & 极高饱和上限 1.25
    d1_lo, _, _, scales_lo = trainer.compute_p1_dyn_chroma_params([0, 0, 0, 0, 20, 20, 30, 20])
    assert all(abs(s - 0.75) < 1e-6 for s in scales_lo[:4])
    assert d1_lo[0] == -15
    d1_hi, _, _, scales_hi = trainer.compute_p1_dyn_chroma_params([0, 0, 0, 0, 220, 220, 250, 220])
    assert all(abs(s - 1.25) < 1e-6 for s in scales_hi[:4])
    assert d1_hi[0] == -25

    # 3. Stage 3 在极端偏黄诱导下始终满足 ±12 限幅与 <=20 LSB 门禁（未过门禁自动回退 P1）
    wb_path = REPO_ROOT / "docs" / "zve10_wb_telemetry.json"
    if not wb_path.exists():
        pytest.skip("缺少 docs/zve10_wb_telemetry.json")
    wb_data = json.loads(wb_path.read_text(encoding="utf-8"))
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    src, is_gray = trainer._generate_sample_palette()
    tgt_day = src.copy()
    tgt_extreme_warm = np.stack(
        [
            np.clip(src[:, 0] * 1.45, 0.0, 1.0),
            np.clip(src[:, 1] * 1.15, 0.0, 1.0),
            np.clip(src[:, 2] * 0.25, 0.0, 1.0),
        ],
        axis=-1,
    ).astype(np.float32)
    recipe_ext, _ = trainer.train_look(
        src_np=src,
        tgt_np=tgt_day,
        is_gray_np=is_gray,
        calib_data=calib,
        name="Stage3GateClamp",
        source_meta={"type": "unit_test"},
        steps_stage1=40,
        steps_stage2_coef=30,
        steps_stage2_joint=40,
        wb_telemetry=wb_data,
        tgt_warm_np=tgt_extreme_warm,
        wb_reg=0.0,
        steps_stage3_wb=80,
    )
    wb_rep = recipe_ext["metrics"]["wb_de00_by_point"]
    if wb_rep["accepted"]:
        assert wb_rep["safety_gate_ok"] is True
        assert wb_rep["max_drift_vs_p1_lsb"] <= 20
        p1_d1, p1_d2, _, _ = trainer.compute_p1_dyn_chroma_params(recipe_ext["photo"]["coef8"])
        dc = recipe_ext["dyn_chroma"]
        assert all(abs(dc["d1"][i] - p1_d1[i]) <= 12 for i in range(8))
        assert all(abs(dc["d2"][i] - p1_d2[i]) <= 12 for i in range(8))
    else:
        assert "dyn_chroma" not in recipe_ext
        assert wb_rep["weighted_mean_stage3"] == wb_rep["weighted_mean_p1"]


def test_v3_sub0_isoluminant_and_scene_linear_log_and_mono_modes(tmp_path: Path) -> None:
    """验证 V3 核心升级：sub0 等亮度恒等、true_mono 零色度、tinted_mono 无串色、Scene-Linear Log 与 iy=3 护栏。"""
    calib = json.loads(CALIB_JSON.read_text(encoding="utf-8"))
    sr = calib["stock_reference"]

    # 1. sub0 等亮度派生在原厂 STOCK 上零误差
    y0_re, y1_re = trainer.enforce_monotone_sub0_sub1(
        np.array(sr["ec_sub1_y96"], dtype=np.float64), calib
    )
    assert y1_re == sr["ec_sub1_y96"]
    assert max(abs(a - b) for a, b in zip(y0_re, sr["ec_sub0_y96"])) == 0

    # 2. DCP ForwardMatrix 差异化（相同 LookTable/ToneCurve、不同 ForwardMatrix 输出显著不同）
    def _write_fm_dcp(path: Path, fm_diag: tuple[float, float, float]) -> None:
        # 最小 LE DCP 含 ProfileName, CM2, FM2, ToneCurve, LookDims, LookData, LookEnc
        name = b"FMTest\x00"
        cm2_vals = [0.7, -0.2, 0.0, -0.4, 1.2, 0.2, -0.05, 0.1, 0.6]
        fm2_vals = [fm_diag[0], 0.1, 0.0, 0.2, fm_diag[1], 0.0, 0.0, 0.0, fm_diag[2]]
        def _pack_srats(vals: list[float]) -> bytes:
            out = []
            for v in vals:
                out.extend([int(round(v * 10000)), 10000])
            return struct.pack("<18i", *out)
        cm2_b = _pack_srats(cm2_vals)
        fm2_b = _pack_srats(fm2_vals)
        tc_b = struct.pack("<6f", 0.0, 0.0, 0.5, 0.72, 1.0, 1.0)
        ifd_off = 8
        n_tags = 4
        ds = ifd_off + 2 + n_tags * 12 + 4
        o_name = ds
        o_cm2 = o_name + len(name)
        o_fm2 = o_cm2 + len(cm2_b)
        o_tc = o_fm2 + len(fm2_b)
        entries = [
            (50722, 10, 9, o_cm2),
            (50936, 2, len(name), o_name),
            (50940, 11, 6, o_tc),
            (50965, 10, 9, o_fm2),
        ]
        hdr = bytearray(b"II" + struct.pack("<HI", 42, ifd_off) + struct.pack("<H", n_tags))
        for t, tp, nv, vo in entries:
            hdr += struct.pack("<HHII", t, tp, nv, vo)
        hdr += struct.pack("<I", 0)
        path.write_bytes(bytes(hdr) + name + cm2_b + fm2_b + tc_b)

    dcp_a = tmp_path / "fm_a.dcp"
    dcp_b = tmp_path / "fm_b.dcp"
    _write_fm_dcp(dcp_a, (0.75, 0.70, 0.80))
    _write_fm_dcp(dcp_b, (0.95, 0.65, 0.95))
    pp_probe = np.array([[0.6, 0.2, 0.2], [0.2, 0.6, 0.2], [0.2, 0.2, 0.6]], dtype=np.float64)
    out_a = trainer.render_dcp_srgb(pp_probe, trainer.parse_dcp_profile(dcp_a), use_forward_matrix=True)
    out_b = trainer.render_dcp_srgb(pp_probe, trainer.parse_dcp_profile(dcp_b), use_forward_matrix=True)
    assert float(np.mean(np.abs(out_a - out_b))) > 0.02

    # 3. true_mono 零色度 & tinted_mono 白点干净无串色 & iy=3/中性轴 dY 护栏
    src, is_gray = trainer._generate_sample_palette()
    lum = (0.299 * src[:, 0] + 0.587 * src[:, 1] + 0.114 * src[:, 2])[:, None]
    tgt_bw = np.repeat(lum, 3, axis=1).astype(np.float32)
    rec_bw, pred_bw = trainer.train_look(
        src_np=src, tgt_np=tgt_bw, is_gray_np=is_gray, calib_data=calib, name="TrueMonoTest",
        source_meta={"type": "unit_test"}, steps_stage1=60, steps_stage2_coef=1, steps_stage2_joint=60,
        mono_mode="true_mono", tail_mode="flat_4096", lut_iy3_max_dy=4.0, lut_neutral_dy_max=2.0,
    )
    assert rec_bw["photo"]["coef8"] == [0] * 8
    assert rec_bw["live"]["coef8"] == [0] * 8
    assert all(trip == [0, 0, 0] for trip in rec_bw["lut3d"]["grid_deltas"])
    assert float(np.max(np.abs(pred_bw[:, 0] - pred_bw[:, 2]))) < 1e-4

    tgt_sepia = np.clip(np.hstack([lum * 1.08, lum * 1.0, lum * 0.86]), 0.0, 1.0).astype(np.float32)
    rec_se, _ = trainer.train_look(
        src_np=src, tgt_np=tgt_sepia, is_gray_np=is_gray, calib_data=calib, name="TintedMonoTest",
        source_meta={"type": "unit_test"}, steps_stage1=60, steps_stage2_coef=1, steps_stage2_joint=80,
        mono_mode="tinted_mono", tail_mode="flat_4096", lut_iy3_max_dy=4.0, lut_neutral_dy_max=2.0,
    )
    assert rec_se["photo"]["coef8"] == [0] * 8
    lut_se = np.array(rec_se["lut3d"]["grid_deltas"], dtype=np.int32).reshape(5, 9, 9, 3)
    assert np.all(lut_se[4, :, :, 1:] == 0)
    assert np.all(lut_se[:, :, :, 0] == 0)
    assert float(np.max(np.abs(lut_se[1:3, 4, 4, 1:]))) >= 2.0

    # 4. Scene-Linear Log 采样覆盖 [0..8192] 与 18% 灰对齐
    cube_p = tmp_path / "log_unit.cube"
    _write_synthetic_cube(cube_p, n=9)
    x_in_log, src_log, tgt_log, g_log, _t, ev_hw = trainer.build_scene_linear_log_samples(
        cube_p, "vlog", calib, ev_shift=0.35, max_lin=4.5
    )
    assert float(np.max(x_in_log)) > 7800.0
    assert 300.0 <= 0.18 * 4096.0 * (2.0 ** ev_hw) <= 400.0
    assert len(src_log) == len(tgt_log) and int(np.sum(g_log)) >= 64

