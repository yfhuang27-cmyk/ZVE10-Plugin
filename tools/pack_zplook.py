#!/usr/bin/env python3
"""
ZV-E10 净室自主双格式色彩滤镜打包工具 (GPL-3.0)。

支持格式：
  1. 单滤镜硬件参数块 (.bank, 2640 bytes, 严格对齐 zvp_color_bank_t)
  2. 集合包 (.zplook, ZPLOOK01, 24B header + N * 2604B entries + 4B CRC32, N <= 24)
  3. 嵌入式 C 内置集合包头文件 (include/zvp_zplook_builtins.h)
"""

from __future__ import annotations

import argparse
import json
import struct
import zlib
from pathlib import Path
from typing import Any

ZPLOOK_MAGIC = b"ZPLOOK01"
ZPLOOK_VERSION = 1
ZPLOOK_VERSION_V2 = 2
ZPLOOK_MAX_LOOKS = 72
ZPLOOK_HEADER_SIZE = 24
ZPLOOK_ENTRY_SIZE = 2604
ZPLOOK_ENTRY_SIZE_V2 = 2656
ZPLOOK_ENTRY_EXT_DYN_CHROMA = 1 << 0
ZVP_BANK_SIZE = 2640

FLAG_FORCE_LUT_WRITE = 1 << 0
FLAG_MATRIX_MUL = 1 << 1

CH_MATRIX = 1 << 0
CH_COEF8 = 1 << 1
CH_GAMMA96 = 1 << 2
CH_LUT3D = 1 << 3


def _pack_fixed_utf8(text: str, size: int, field_name: str) -> bytes:
    raw = text.encode("utf-8")
    if len(raw) == 0:
        raise ValueError(f"{field_name} 不能为空")
    if len(raw) >= size:
        raise ValueError(f"{field_name} UTF-8 字节长度超出上限 ({len(raw)} >= {size}): {text!r}")
    return raw + b"\x00" * (size - len(raw))


def validate_recipe(recipe: dict[str, Any]) -> None:
    if recipe.get("format") != "zvp-color-look-v1":
        raise ValueError(f"不支持的滤镜 JSON 格式: {recipe.get('format')!r}")

    for side in ("photo", "live"):
        mat = recipe[side]["mat3x3"]
        coef = recipe[side]["coef8"]
        if len(mat) != 9 or any(int(v) < -4096 or int(v) > 4096 for v in mat):
            raise ValueError(f"{side}.mat3x3 越界: {mat}")
        if len(coef) != 8:
            raise ValueError(f"{side}.coef8 长度必须为 8")
        if any(int(v) < -255 or int(v) > 255 for v in coef[:4]):
            raise ValueError(f"{side}.coef8[:4] 越界 [-255..255]: {coef[:4]}")
        if any(int(v) < 0 or int(v) > 255 for v in coef[4:]):
            raise ValueError(f"{side}.coef8[4:] 越界 [0..255]: {coef[4:]}")

    ec = recipe["ec_gamma"]
    for sub_k, exps_k in (("sub0_y96", "sub0_exps"), ("sub1_y96", "sub1_exps")):
        y = ec[sub_k]
        exps = ec[exps_k]
        if len(y) != 96 or any(int(v) < 0 or int(v) > 65500 for v in y):
            raise ValueError(f"ec_gamma.{sub_k} 越界 [0..65500]")
        if any(int(y[i]) < int(y[i - 1]) for i in range(1, 96)):
            raise ValueError(f"ec_gamma.{sub_k} 非单调递增")
        if len(exps) != 9 or sum(1 << int(e) for e in exps) != 96:
            raise ValueError(f"ec_gamma.{exps_k} 非法: {exps}")

    lut = recipe["lut3d"]
    words = lut["hw_words_permuted"]
    if len(words) != 405 or any((int(w) & ~0x007F7F7F) != 0 for w in words):
        raise ValueError("lut3d.hw_words_permuted 格式非法")

    dyn_chroma = recipe.get("dyn_chroma")
    if dyn_chroma is not None:
        if not isinstance(dyn_chroma, dict):
            raise ValueError("dyn_chroma 必须为对象")
        for key, lo, hi in (("d1", -128, 127), ("d2", -128, 127), ("ref_offset", -2048, 2048)):
            vals = dyn_chroma.get(key)
            if not isinstance(vals, list) or len(vals) != 8 or any(int(v) < lo or int(v) > hi for v in vals):
                raise ValueError(f"dyn_chroma.{key} 非法或越界 [{lo}..{hi}]: {vals}")


def _extract_hw_fields(recipe: dict[str, Any]) -> dict[str, Any]:
    validate_recipe(recipe)
    ch = recipe.get("channels", {})
    ch_mask = (
        (CH_MATRIX if ch.get("matrix", True) else 0)
        | (CH_COEF8 if ch.get("coef8", True) else 0)
        | (CH_GAMMA96 if ch.get("gamma96", True) else 0)
        | (CH_LUT3D if ch.get("lut3d", True) else 0)
    )
    fl = recipe.get("flags", {})
    flags = (FLAG_MATRIX_MUL if fl.get("matrix_mul", True) else 0) | (
        FLAG_FORCE_LUT_WRITE if fl.get("force_lut_write", False) else 0
    )
    lut = recipe["lut3d"]
    ec = recipe["ec_gamma"]
    return {
        "ch_mask": ch_mask,
        "flags": flags,
        "photo_mat": [int(v) for v in recipe["photo"]["mat3x3"]],
        "live_mat": [int(v) for v in recipe["live"]["mat3x3"]],
        "photo_coef": [int(v) for v in recipe["photo"]["coef8"]],
        "live_coef": [int(v) for v in recipe["live"]["coef8"]],
        "lut_blend_y": int(lut.get("blend_y", 32)),
        "lut_blend_c": int(lut.get("blend_c", 32)),
        "lut_mode_flag": int(lut.get("mode_flag", 1)),
        "lut_bypass_hi": int(lut.get("bypass_hi", 0)),
        "lut_words": [int(w) for w in lut["hw_words_permuted"]],
        "sub0_y96": [int(v) for v in ec["sub0_y96"]],
        "sub1_y96": [int(v) for v in ec["sub1_y96"]],
        "sub0_exps": [int(v) for v in ec["sub0_exps"]],
        "sub1_exps": [int(v) for v in ec["sub1_exps"]],
        "dyn_chroma": (
            {
                "d1": [int(v) for v in recipe["dyn_chroma"]["d1"]],
                "d2": [int(v) for v in recipe["dyn_chroma"]["d2"]],
                "ref_offset": [int(v) for v in recipe["dyn_chroma"]["ref_offset"]],
            }
            if recipe.get("dyn_chroma") is not None
            else None
        ),
    }


def pack_bank_bytes(recipe: dict[str, Any], generation: int = 1) -> bytes:
    """将单滤镜 JSON 打包为 2640 字节 zvp_color_bank_t 二进制。"""
    f = _extract_hw_fields(recipe)
    buf = bytearray(ZVP_BANK_SIZE)
    struct.pack_into("<III", buf, 0, generation, f["ch_mask"], f["flags"])
    struct.pack_into("<9h", buf, 12, *f["photo_mat"])
    struct.pack_into("<9h", buf, 30, *f["live_mat"])
    struct.pack_into("<8h", buf, 48, *f["photo_coef"])
    struct.pack_into("<8h", buf, 64, *f["live_coef"])
    struct.pack_into("<4B", buf, 80, f["lut_blend_y"], f["lut_blend_c"], f["lut_mode_flag"], f["lut_bypass_hi"])
    struct.pack_into("<405I", buf, 84, *f["lut_words"])

    # ec_rec_sub0 @ offset 1704 (96*4 + 9*4 + 4*4 = 436 bytes)
    struct.pack_into("<96I", buf, 1704, *f["sub0_y96"])
    struct.pack_into("<9I", buf, 1704 + 384, *f["sub0_exps"])
    struct.pack_into("<4I", buf, 1704 + 420, 12, 0, 1, 1)

    # ec_rec_sub1 @ offset 2140
    struct.pack_into("<96I", buf, 2140, *f["sub1_y96"])
    struct.pack_into("<9I", buf, 2140 + 384, *f["sub1_exps"])
    struct.pack_into("<4I", buf, 2140 + 420, 12, 0, 0, 1)

    assert len(buf) == ZVP_BANK_SIZE
    return bytes(buf)


def pack_zplook_entry(
    recipe: dict[str, Any],
    look_id: str,
    name: str,
    short_name: str,
    default_adjust: tuple[int, int, int, int, int, int] = (0, 0, 0, 0, 0, 10),
    version: int = ZPLOOK_VERSION,
) -> bytes:
    """将单滤镜打包为 v1 (2604B) 或 v2 (2656B) ZPLOOK01 条目。"""
    if version not in (ZPLOOK_VERSION, ZPLOOK_VERSION_V2):
        raise ValueError(f"不支持的 ZPLOOK 条目版本: {version}")
    f = _extract_hw_fields(recipe)
    contrast, saturation, highlights, shadows, fade, strength10 = default_adjust
    if not (
        -9 <= contrast <= 9
        and -9 <= saturation <= 9
        and -9 <= highlights <= 9
        and -9 <= shadows <= 9
        and 0 <= fade <= 9
        and 1 <= strength10 <= 20
    ):
        raise ValueError(f"default_adjust 参数越界: {default_adjust}")

    entry_size = ZPLOOK_ENTRY_SIZE_V2 if version == ZPLOOK_VERSION_V2 else ZPLOOK_ENTRY_SIZE
    buf = bytearray(entry_size)
    buf[0:32] = _pack_fixed_utf8(look_id, 32, "look_id")
    buf[32:96] = _pack_fixed_utf8(name, 64, "name")
    buf[96:104] = _pack_fixed_utf8(short_name, 8, "short_name")
    struct.pack_into("<bbbbBB2B", buf, 104, contrast, saturation, highlights, shadows, fade, strength10, 0, 0)
    struct.pack_into("<II", buf, 112, f["ch_mask"], f["flags"])
    struct.pack_into("<9h", buf, 120, *f["photo_mat"])
    struct.pack_into("<9h", buf, 138, *f["live_mat"])
    struct.pack_into("<8h", buf, 156, *f["photo_coef"])
    struct.pack_into("<8h", buf, 172, *f["live_coef"])
    struct.pack_into("<4B", buf, 188, f["lut_blend_y"], f["lut_blend_c"], f["lut_mode_flag"], f["lut_bypass_hi"])
    struct.pack_into("<405I", buf, 192, *f["lut_words"])
    struct.pack_into("<96I", buf, 1812, *f["sub0_y96"])
    struct.pack_into("<96I", buf, 2196, *f["sub1_y96"])
    struct.pack_into("<9B9B2B", buf, 2580, *f["sub0_exps"], *f["sub1_exps"], 0, 0)

    if version == ZPLOOK_VERSION_V2:
        dyn = f["dyn_chroma"]
        if dyn is not None:
            struct.pack_into("<I", buf, 2600, ZPLOOK_ENTRY_EXT_DYN_CHROMA)
            struct.pack_into("<8h", buf, 2604, *dyn["d1"])
            struct.pack_into("<8h", buf, 2620, *dyn["d2"])
            struct.pack_into("<8h", buf, 2636, *dyn["ref_offset"])
        else:
            struct.pack_into("<I", buf, 2600, 0)
        entry_crc = zlib.crc32(buf[:2652]) & 0xFFFFFFFF
        struct.pack_into("<I", buf, 2652, entry_crc)
    else:
        entry_crc = zlib.crc32(buf[:2600]) & 0xFFFFFFFF
        struct.pack_into("<I", buf, 2600, entry_crc)
    return bytes(buf)


def extract_bundle_entry_bytes(bundle_path: Path, look_id: str) -> bytes:
    """从现有 v1/v2 .zplook 包中按 look_id 精确提取前 2600 字节原生载体，用于零损迁入 v2。"""
    raw = bundle_path.read_bytes()
    if len(raw) < ZPLOOK_HEADER_SIZE + 4 or raw[:8] != ZPLOOK_MAGIC:
        raise ValueError(f"非法的源 zplook 包: {bundle_path}")
    ver, count, entry_sz, _ = struct.unpack_from("<IIII", raw, 8)
    if (ver == 1 and entry_sz != ZPLOOK_ENTRY_SIZE) or (ver == 2 and entry_sz != ZPLOOK_ENTRY_SIZE_V2) or ver not in (1, 2):
        raise ValueError(f"不支持的源 zplook 版本: ver={ver}, entry_sz={entry_sz}")
    for idx in range(count):
        off = ZPLOOK_HEADER_SIZE + idx * entry_sz
        e = raw[off : off + entry_sz]
        eid = e[:32].split(b"\x00", 1)[0].decode("utf-8")
        if eid == look_id:
            if (zlib.crc32(e[:-4]) & 0xFFFFFFFF) != struct.unpack_from("<I", e, entry_sz - 4)[0]:
                raise ValueError(f"源条目 CRC 校验失败: {look_id} in {bundle_path}")
            return bytes(e[:2600])
    raise KeyError(f"源包 {bundle_path} 中未找到条目 {look_id!r}")


def pack_zplook_bundle(entries_spec: list[dict[str, Any]], version: int | None = None) -> bytes:
    """将多条 {json, id, name, short, [adjust]} 或 {migrate_from_bundle, id} 规格打包为 v1/v2 .zplook。"""
    if not (1 <= len(entries_spec) <= ZPLOOK_MAX_LOOKS):
        raise ValueError(f"条目数量必须介于 1..{ZPLOOK_MAX_LOOKS} 之间，当前={len(entries_spec)}")
    if version is not None and version not in (ZPLOOK_VERSION, ZPLOOK_VERSION_V2):
        raise ValueError(f"不支持的 ZPLOOK 包版本: {version}")

    loaded: list[tuple[dict[str, Any], dict[str, Any] | None, bytes | None]] = []
    has_dyn_chroma = False
    has_raw_migrate = False
    for item in entries_spec:
        if "migrate_from_bundle" in item:
            raw_prefix = extract_bundle_entry_bytes(Path(item["migrate_from_bundle"]), str(item["id"]))
            has_raw_migrate = True
            loaded.append((item, None, raw_prefix))
        else:
            recipe = json.loads(Path(item["json"]).read_text(encoding="utf-8"))
            if recipe.get("dyn_chroma") is not None:
                has_dyn_chroma = True
            loaded.append((item, recipe, None))

    target_ver = version if version is not None else (ZPLOOK_VERSION_V2 if (has_dyn_chroma or has_raw_migrate) else ZPLOOK_VERSION)
    target_entry_size = ZPLOOK_ENTRY_SIZE_V2 if target_ver == ZPLOOK_VERSION_V2 else ZPLOOK_ENTRY_SIZE

    seen_ids: set[str] = set()
    body = bytearray()
    header = struct.pack(
        "<8sIIII",
        ZPLOOK_MAGIC,
        target_ver,
        len(entries_spec),
        target_entry_size,
        0,
    )
    assert len(header) == ZPLOOK_HEADER_SIZE
    body.extend(header)

    for item, recipe, raw_prefix in loaded:
        lid = str(item["id"])
        if lid in seen_ids:
            raise ValueError(f"重复 look_id: {lid}")
        seen_ids.add(lid)
        if raw_prefix is not None:
            buf = bytearray(target_entry_size)
            buf[:2600] = raw_prefix
            crc_off = target_entry_size - 4
            struct.pack_into("<I", buf, crc_off, zlib.crc32(buf[:crc_off]) & 0xFFFFFFFF)
            body.extend(buf)
        else:
            assert recipe is not None
            name = str(item.get("name") or recipe.get("name") or lid)
            short_name = str(item.get("short") or name[:4])
            adj = tuple(item.get("adjust", [0, 0, 0, 0, 0, 10]))
            body.extend(pack_zplook_entry(recipe, lid, name, short_name, adj, version=target_ver))  # type: ignore[arg-type]

    bundle_crc = zlib.crc32(body) & 0xFFFFFFFF
    body.extend(struct.pack("<I", bundle_crc))
    return bytes(body)


def format_c_array(name: str, data: bytes) -> str:
    lines = [f"#define {name.upper()}_SIZE {len(data)}u", f"static const uint8_t {name}[{len(data)}] = {{"]
    for off in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in data[off : off + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    return "\n".join(lines)


def write_builtins_header(
    default_bytes: bytes,
    fuji12_bytes: bytes | None = None,
    out_h: Path | None = None,
    arri10_bytes: bytes | None = None,
    legacy_v1_bytes: bytes | None = None,
    legacy_v2_bytes: bytes | None = None,
    fuji_slog3_bytes: bytes | None = None,
) -> None:
    if out_h is None:
        raise ValueError("out_h 不能为空")
    parts = [
        "#ifndef ZVP_ZPLOOK_BUILTINS_H",
        "#define ZVP_ZPLOOK_BUILTINS_H",
        "",
        "/* 自动生成文件 — 由 tools/pack_zplook.py 基于净室自研滤镜构建 (GPL-3.0) */",
        "#include <stdint.h>",
        "#include <stddef.h>",
        "",
        format_c_array("g_zvp_zplook_default_blob", default_bytes),
    ]
    if fuji12_bytes is not None:
        parts.extend(["", format_c_array("g_zvp_zplook_fuji12_blob", fuji12_bytes)])
    if arri10_bytes is not None:
        parts.extend(["", format_c_array("g_zvp_zplook_arri10_blob", arri10_bytes)])
    if legacy_v1_bytes is not None:
        parts.extend(["", format_c_array("g_zvp_zplook_legacy_v1_blob", legacy_v1_bytes)])
    if legacy_v2_bytes is not None:
        parts.extend(["", format_c_array("g_zvp_zplook_legacy_v2_blob", legacy_v2_bytes)])
    if fuji_slog3_bytes is not None:
        parts.extend(["", format_c_array("g_zvp_zplook_fuji_slog3_blob", fuji_slog3_bytes)])
    parts.extend(["", "#endif /* ZVP_ZPLOOK_BUILTINS_H */", ""])
    out_h.parent.mkdir(parents=True, exist_ok=True)
    out_h.write_text("\n".join(parts), encoding="utf-8", newline="\n")


def main() -> int:
    parser = argparse.ArgumentParser(description="ZV-E10 自主双格式滤镜打包工具 (.bank / .zplook)")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_bank = sub.add_parser("bank", help="将单个滤镜 JSON 打包为 2640B .bank")
    p_bank.add_argument("input_json", type=Path)
    p_bank.add_argument("--out", type=Path, required=True)
    p_bank.add_argument("--gen", type=int, default=1)

    p_bnd = sub.add_parser("bundle", help="按清单 JSON 打包 .zplook 集合包")
    p_bnd.add_argument("manifest", type=Path, help="包含 [{json, id, name, short, adjust?}] 列表的清单文件")
    p_bnd.add_argument("--out", type=Path, required=True)
    p_bnd.add_argument(
        "--version",
        choices=("auto", "1", "2"),
        default="auto",
        help="ZPLOOK 格式版本（auto=含 dyn_chroma 或迁移条目时自动用 v2）",
    )

    p_hdr = sub.add_parser("builtins-header", help="根据 V3 默认 .zplook 与 V1Fuji 生成 C 头文件（旧可选参数保留兼容，默认不再内置 V2/SLog3）")
    p_hdr.add_argument("--default", type=Path, required=True)
    p_hdr.add_argument("--fuji12", type=Path, default=None)
    p_hdr.add_argument("--arri10", type=Path, default=None)
    p_hdr.add_argument("--legacy-v1", type=Path, default=None)
    p_hdr.add_argument("--legacy-v2", type=Path, default=None)
    p_hdr.add_argument("--fuji-slog3", type=Path, default=None)
    p_hdr.add_argument("--out", type=Path, required=True)

    args = parser.parse_args()
    if args.cmd == "bank":
        recipe = json.loads(args.input_json.read_text(encoding="utf-8"))
        blob = pack_bank_bytes(recipe, generation=args.gen)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(blob)
        print(f"OK packed bank: {args.out} ({len(blob)}B)")
        return 0

    if args.cmd == "bundle":
        spec = json.loads(args.manifest.read_text(encoding="utf-8"))
        ver_arg = None if args.version == "auto" else int(args.version)
        blob = pack_zplook_bundle(spec, version=ver_arg)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(blob)
        _, ver_out, _, esz_out, _ = struct.unpack_from("<8sIIII", blob, 0)
        print(f"OK packed zplook v{ver_out}: {args.out} ({len(spec)} looks, entry={esz_out}B, total={len(blob)}B)")
        return 0

    if args.cmd == "builtins-header":
        d_bytes = args.default.read_bytes()
        f_bytes = args.fuji12.read_bytes() if args.fuji12 else None
        a_bytes = args.arri10.read_bytes() if args.arri10 else None
        v1_bytes = args.legacy_v1.read_bytes() if args.legacy_v1 else None
        v2_bytes = args.legacy_v2.read_bytes() if args.legacy_v2 else None
        fs_bytes = args.fuji_slog3.read_bytes() if args.fuji_slog3 else None
        write_builtins_header(
            d_bytes,
            f_bytes,
            out_h=args.out,
            arri10_bytes=a_bytes,
            legacy_v1_bytes=v1_bytes,
            legacy_v2_bytes=v2_bytes,
            fuji_slog3_bytes=fs_bytes,
        )
        print(
            f"OK generated C builtins header: {args.out} "
            f"(def={len(d_bytes)}B, legacy_v2={len(v2_bytes) if v2_bytes else 0}B, "
            f"legacy_v1={len(v1_bytes) if v1_bytes else 0}B, "
            f"fuji_slog3={len(fs_bytes) if fs_bytes else 0}B, "
            f"fuji12={len(f_bytes) if f_bytes else 0}B, arri10={len(a_bytes) if a_bytes else 0}B)"
        )
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
