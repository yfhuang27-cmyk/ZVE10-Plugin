#!/usr/bin/env python3
"""pack_zplook.py 单元测试：校验 .bank (2640B) 与 ZPLOOK01 (.zplook) 打包、校验和边界保护。"""

from __future__ import annotations

import json
import struct
import sys
import zlib
from pathlib import Path

import pytest

ROOT_DIR = Path(__file__).resolve().parents[1]
TOOLS_DIR = ROOT_DIR / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pack_zplook as pz  # noqa: E402


def _make_valid_recipe(name: str = "TestLook") -> dict:
    sub0_y = [min(65500, i * 680) for i in range(96)]
    sub1_y = [min(65500, i * 690) for i in range(96)]
    exps = [2, 2, 3, 4, 4, 4, 4, 3, 3]
    assert sum(1 << e for e in exps) == 96
    return {
        "format": "zvp-color-look-v1",
        "name": name,
        "channels": {"matrix": True, "coef8": True, "gamma96": True, "lut3d": True},
        "flags": {"matrix_mul": True, "force_lut_write": False},
        "photo": {
            "mat3x3": [1024, 12, -8, -5, 1030, 4, 2, -6, 1018],
            "coef8": [-30, -45, -107, 11, 95, 90, 141, 89],
        },
        "live": {
            "mat3x3": [1020, 10, -6, -4, 1028, 3, 1, -5, 1016],
            "coef8": [-28, -42, -100, 10, 92, 88, 138, 87],
        },
        "lut3d": {
            "blend_y": 32,
            "blend_c": 28,
            "mode_flag": 1,
            "bypass_hi": 0,
            "hw_words_permuted": [0x00010203 for _ in range(405)],
        },
        "ec_gamma": {
            "sub0_y96": sub0_y,
            "sub1_y96": sub1_y,
            "sub0_exps": exps,
            "sub1_exps": [2, 2, 3, 4, 4, 4, 3, 3, 4],
        },
    }


def test_pack_bank_round_trip() -> None:
    recipe = _make_valid_recipe()
    bank = pz.pack_bank_bytes(recipe, generation=7)
    assert len(bank) == pz.ZVP_BANK_SIZE == 2640

    gen, ch_mask, flags = struct.unpack_from("<III", bank, 0)
    assert gen == 7
    assert ch_mask == (pz.CH_MATRIX | pz.CH_COEF8 | pz.CH_GAMMA96 | pz.CH_LUT3D)
    assert flags == pz.FLAG_MATRIX_MUL

    p_mat = list(struct.unpack_from("<9h", bank, 12))
    l_mat = list(struct.unpack_from("<9h", bank, 30))
    p_coef = list(struct.unpack_from("<8h", bank, 48))
    l_coef = list(struct.unpack_from("<8h", bank, 64))
    by, bc, mf, bh = struct.unpack_from("<4B", bank, 80)
    lut_words = list(struct.unpack_from("<405I", bank, 84))
    sub0_y = list(struct.unpack_from("<96I", bank, 1704))
    sub0_meta = struct.unpack_from("<9I4I", bank, 1704 + 384)
    sub1_y = list(struct.unpack_from("<96I", bank, 2140))
    sub1_meta = struct.unpack_from("<9I4I", bank, 2140 + 384)

    assert p_mat == recipe["photo"]["mat3x3"]
    assert l_mat == recipe["live"]["mat3x3"]
    assert p_coef == recipe["photo"]["coef8"]
    assert l_coef == recipe["live"]["coef8"]
    assert (by, bc, mf, bh) == (32, 28, 1, 0)
    assert lut_words == recipe["lut3d"]["hw_words_permuted"]
    assert sub0_y == recipe["ec_gamma"]["sub0_y96"]
    assert list(sub0_meta[:9]) == recipe["ec_gamma"]["sub0_exps"]
    assert sub0_meta[9:] == (12, 0, 1, 1)
    assert sub1_y == recipe["ec_gamma"]["sub1_y96"]
    assert list(sub1_meta[:9]) == recipe["ec_gamma"]["sub1_exps"]
    assert sub1_meta[9:] == (12, 0, 0, 1)


def test_pack_zplook_bundle_and_crc(tmp_path: Path) -> None:
    r1_path = tmp_path / "r1.json"
    r2_path = tmp_path / "r2.json"
    r1_path.write_text(json.dumps(_make_valid_recipe("R1")), encoding="utf-8")
    r2_path.write_text(json.dumps(_make_valid_recipe("R2")), encoding="utf-8")

    spec = [
        {"json": str(r1_path), "id": "look-one", "name": "LookOne", "short": "L1", "adjust": [1, -2, 0, 3, 1, 8]},
        {"json": str(r2_path), "id": "look-two", "name": "LookTwo", "short": "L2"},
    ]
    blob = pz.pack_zplook_bundle(spec)
    assert len(blob) == 24 + 2 * 2604 + 4

    magic, ver, count, entry_sz, flags = struct.unpack_from("<8sIIII", blob, 0)
    assert magic == b"ZPLOOK01"
    assert ver == 1 and count == 2 and entry_sz == 2604 and flags == 0
    assert struct.unpack_from("<I", blob, len(blob) - 4)[0] == (zlib.crc32(blob[:-4]) & 0xFFFFFFFF)

    for idx in range(count):
        e = blob[24 + idx * 2604 : 24 + (idx + 1) * 2604]
        assert struct.unpack_from("<I", e, 2600)[0] == (zlib.crc32(e[:2600]) & 0xFFFFFFFF)


def test_builtin_zplook_assets_valid() -> None:
    def_path = ROOT_DIR / "assets/lut/zvp_default.zplook"
    assert def_path.exists(), f"缺少内置资源: {def_path}"
    blob = def_path.read_bytes()
    magic, ver, cnt, entry_sz, _ = struct.unpack_from("<8sIIII", blob, 0)
    assert magic == b"ZPLOOK01"
    assert ver == 2
    assert cnt == 70
    assert entry_sz == 2656
    assert len(blob) == 24 + 70 * 2656 + 4
    assert struct.unpack_from("<I", blob, len(blob) - 4)[0] == (zlib.crc32(blob[:-4]) & 0xFFFFFFFF)
    def_ids = []
    for i in range(cnt):
        e = blob[24 + i * 2656 : 24 + (i + 1) * 2656]
        ext_flags = struct.unpack_from("<I", e, 2600)[0]
        assert ext_flags in (0, 1)
        assert struct.unpack_from("<I", e, 2652)[0] == (zlib.crc32(e[:2652]) & 0xFFFFFFFF)
        def_ids.append(e[:32].split(b"\x00", 1)[0].decode("utf-8"))

    # 新增的 rawfuji 来源富士滤镜：NC+ / VLV+ / AST+（位于富士组末尾）
    for idx, expected in ((23, ("fuji-nc-plus", "NC+", "NC+")), (24, ("fuji-velvia-plus", "VLV+", "VLV+")), (25, ("fuji-astia-plus", "AST+", "AST+"))):
        e = blob[24 + idx * 2656 : 24 + (idx + 1) * 2656]
        assert e[:32].split(b"\x00", 1)[0].decode("utf-8") == expected[0]
        assert e[32:96].split(b"\x00", 1)[0].decode("utf-8") == expected[1]
        assert e[96:104].split(b"\x00", 1)[0].decode("utf-8") == expected[2]

    # V-Log-Alchemy 11 款已并入 V3，不再作为独立包存在
    vlog_ids = [
        "leica-classic", "leica-natural", "red-ipp2-soft", "red-filmbias", "red-bleach",
        "red-offset", "red-achromic", "cineon-2383", "cineon-3513", "fuji-acros", "nikon-nlog709",
    ]
    assert def_ids[-11:] == vlog_ids
    assert not (ROOT_DIR / "assets/lut/zvp_vlog_alchemy_11.zplook").exists()

    # V1 已精简为仅含 11 款富士滤镜的 V1Fuji 包
    assert not (ROOT_DIR / "assets/lut/zvp_v1.zplook").exists()
    v1_path = ROOT_DIR / "assets/lut/zvp_v1fuji.zplook"
    assert v1_path.exists(), f"缺少 V1Fuji 内置资源: {v1_path}"
    v1_blob = v1_path.read_bytes()
    v1_magic, v1_ver, v1_cnt, v1_esz, _ = struct.unpack_from("<8sIIII", v1_blob, 0)
    assert v1_magic == b"ZPLOOK01"
    assert v1_ver == 1
    assert v1_cnt == 11
    assert v1_esz == 2604
    assert len(v1_blob) == 24 + 11 * 2604 + 4
    assert struct.unpack_from("<I", v1_blob, len(v1_blob) - 4)[0] == (zlib.crc32(v1_blob[:-4]) & 0xFFFFFFFF)
    for i in range(v1_cnt):
        e = v1_blob[24 + i * 2604 : 24 + (i + 1) * 2604]
        assert e[:32].split(b"\x00", 1)[0].decode("utf-8").startswith("fuji-")
        assert struct.unpack_from("<I", e, 2600)[0] == (zlib.crc32(e[:2600]) & 0xFFFFFFFF)

    # 内置头文件只包含 V3(default) 与 V1Fuji(legacy_v1 槽位)，不再包含 V2 / SLog3 独立 blob
    h_text = (ROOT_DIR / "include/zvp_zplook_builtins.h").read_text(encoding="utf-8")
    assert f"#define G_ZVP_ZPLOOK_DEFAULT_BLOB_SIZE {len(blob)}u" in h_text
    assert f"#define G_ZVP_ZPLOOK_LEGACY_V1_BLOB_SIZE {len(v1_blob)}u" in h_text
    assert "g_zvp_zplook_legacy_v2_blob" not in h_text
    assert "g_zvp_zplook_fuji_slog3_blob" not in h_text


def test_reject_invalid_recipes_and_specs(tmp_path: Path) -> None:
    bad_mono = _make_valid_recipe()
    bad_mono["ec_gamma"]["sub0_y96"][5] = bad_mono["ec_gamma"]["sub0_y96"][4] - 1
    with pytest.raises(ValueError, match="单调"):
        pz.pack_bank_bytes(bad_mono)

    bad_mat = _make_valid_recipe()
    bad_mat["photo"]["mat3x3"][0] = 5000
    with pytest.raises(ValueError, match="mat3x3"):
        pz.pack_bank_bytes(bad_mat)

    bad_coef = _make_valid_recipe()
    bad_coef["live"]["coef8"][5] = -1
    with pytest.raises(ValueError, match="coef8"):
        pz.pack_bank_bytes(bad_coef)

    bad_lut = _make_valid_recipe()
    bad_lut["lut3d"]["hw_words_permuted"][0] = 0x800000
    with pytest.raises(ValueError, match="lut3d"):
        pz.pack_bank_bytes(bad_lut)

    valid_json = tmp_path / "valid.json"
    valid_json.write_text(json.dumps(_make_valid_recipe()), encoding="utf-8")

    with pytest.raises(ValueError, match="重复"):
        pz.pack_zplook_bundle([
            {"json": str(valid_json), "id": "dup", "name": "A", "short": "A"},
            {"json": str(valid_json), "id": "dup", "name": "B", "short": "B"},
        ])

    with pytest.raises(ValueError, match="条目数量"):
        pz.pack_zplook_bundle([
            {"json": str(valid_json), "id": f"id-{i}", "name": f"N{i}", "short": f"S{i}"}
            for i in range(pz.ZPLOOK_MAX_LOOKS + 1)
        ])

    with pytest.raises(ValueError, match="default_adjust"):
        pz.pack_zplook_entry(_make_valid_recipe(), "bad-adj", "BadAdj", "BA", (0, 0, 0, 0, 0, 0))


def test_pack_zplook_v2_mixed_and_migration(tmp_path: Path) -> None:
    r_dyn = _make_valid_recipe("WithDyn")
    r_dyn["dyn_chroma"] = {
        "d1": [-12, 18, -25, 19, 3, -15, -4, -2],
        "d2": [-28, 15, -9, -12, 14, -21, 5, -7],
        "ref_offset": [-48, -8, -65, -7, 132, 108, 123, 125],
    }
    r_plain = _make_valid_recipe("PlainV1")

    dyn_p = tmp_path / "dyn.json"
    plain_p = tmp_path / "plain.json"
    dyn_p.write_text(json.dumps(r_dyn), encoding="utf-8")
    plain_p.write_text(json.dumps(r_plain), encoding="utf-8")

    # 从已有 v1 assets/lut/zvp_default.zplook 迁入一个条目
    src_bundle = ROOT_DIR / "assets" / "lut" / "zvp_default.zplook"
    migrated_id = "ricoh-gr-std"
    migrated_prefix = pz.extract_bundle_entry_bytes(src_bundle, migrated_id)
    assert len(migrated_prefix) == 2600

    blob = pz.pack_zplook_bundle([
        {"json": str(dyn_p), "id": "dyn-look", "name": "WithDyn", "short": "DYN"},
        {"json": str(plain_p), "id": "plain-look", "name": "Plain", "short": "PLN"},
        {"migrate_from_bundle": str(src_bundle), "id": migrated_id},
    ])
    assert len(blob) == 24 + 3 * 2656 + 4
    magic, ver, cnt, entry_sz, _ = struct.unpack_from("<8sIIII", blob, 0)
    assert magic == b"ZPLOOK01" and ver == 2 and cnt == 3 and entry_sz == 2656
    assert struct.unpack_from("<I", blob, len(blob) - 4)[0] == (zlib.crc32(blob[:-4]) & 0xFFFFFFFF)

    e0 = blob[24 : 24 + 2656]
    e1 = blob[24 + 2656 : 24 + 2 * 2656]
    e2 = blob[24 + 2 * 2656 : 24 + 3 * 2656]
    assert struct.unpack_from("<I", e0, 2600)[0] == pz.ZPLOOK_ENTRY_EXT_DYN_CHROMA
    assert list(struct.unpack_from("<8h", e0, 2604)) == r_dyn["dyn_chroma"]["d1"]
    assert list(struct.unpack_from("<8h", e0, 2620)) == r_dyn["dyn_chroma"]["d2"]
    assert list(struct.unpack_from("<8h", e0, 2636)) == r_dyn["dyn_chroma"]["ref_offset"]
    assert struct.unpack_from("<I", e1, 2600)[0] == 0
    assert e1[2604:2652] == b"\x00" * 48
    assert struct.unpack_from("<I", e2, 2600)[0] == 0
    assert e2[:2600] == migrated_prefix
    for e in (e0, e1, e2):
        assert struct.unpack_from("<I", e, 2652)[0] == (zlib.crc32(e[:2652]) & 0xFFFFFFFF)

    bad_dyn = _make_valid_recipe("BadDyn")
    bad_dyn["dyn_chroma"] = {"d1": [200] * 8, "d2": [0] * 8, "ref_offset": [0] * 8}
    with pytest.raises(ValueError, match="dyn_chroma.d1"):
        pz.pack_zplook_entry(bad_dyn, "bad-dyn", "BadDyn", "BD", version=2)
