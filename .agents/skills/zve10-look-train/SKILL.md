---
name: zve10-look-train
description: >-
  Offline color filter training, 96-patch camera calibration anchoring, multi-CCT
  Stage 3 fitting, and .zplook bundle packing skill for Sony ZV-E10 (Gen 1).
  Use when a user asks to train custom camera filters from .cube/.xmp/.dcp LUTs
  or before/after image pairs, sample a 96-patch color target photo, verify
  Delta E metrics, or pack custom .zplook bundles for ZVE10-Plugin.
---

# ZVE10-Plugin 自定义滤镜训练与 `.zplook` 打包 Skill

本 Skill 指导 AI Agent 使用仓库自带的可微物理管线训练器 `tools/train_zve10_look.py` 与打包工具 `tools/pack_zplook.py`，将外部色彩配方（`.cube` / `.xmp` / `.dcp` / 成对样图）拟合为 **Sony ZV-E10 一代原生四通道硬件参数**（`Q10 Matrix -> 96-knot EC_Gamma -> 8-Coef / 24-Coef -> 5×9×9 3D LUT`），经质量门禁验收后打包为 `.zplook` 集合包并导入相机。

---

## 1. 宿主环境与依赖

- 统一优先使用 `uv run` 执行 Python 脚本（无需手工管理虚拟环境）：
  - **Windows 常见环境处理**：
    - PowerShell 中文输出：`[Console]::OutputEncoding=[Text.Encoding]::UTF8`
    - 若 `uv` 报证书错误：`$env:UV_SYSTEM_CERTS="1"`
    - 若 `uv` 报 `os error 448`（Junction 不受信任装入点）：`$env:UV_PYTHON="C:\Users\$env:USERNAME\AppData\Roaming\uv\python\cpython-3.12.16-windows-x86_64-none\python.exe"`
- 核心依赖包：`torch`、`numpy`、`pillow`（采样 96 色卡或处理 `.ARW` 锚点时额外按需追加 `opencv-python` / `rawpy`）。
- 仓库已内置经过真机 9 组标定拟合完成的硬件响应模型与多色温遥测表，**一般用户训练滤镜无需重拍标定集**：
  - 硬件响应模型：`docs/zve10_calibrated_response.json`
  - 7 点色温硬件遥测：`docs/zve10_wb_telemetry.json`

---

## 2. 选定训练路线与命令模板

`tools/train_zve10_look.py` 支持 4 种互斥输入源（`--cube` / `--xmp` / `--dcp` / `--pairs-dir`），按用户手头素材选择对应路线：

### 路线 A：从 `.cube` 3D LUT 或 Adobe `.xmp` Look Profile 训练（最常用）

1. **标准 sRGB 风格 LUT**（直接表达目标风格相对原厂 Standard 的色彩变化）：
   ```powershell
   uv run --with torch --with numpy --with pillow python tools/train_zve10_look.py `
     --cube path/to/look.cube `
     --input-space srgb `
     --name "MyFilm" `
     --out build-looks/myfilm.json `
     --preview build-looks/myfilm_preview.png
   ```
   - 若输入是 Adobe Camera Raw / Lightroom `.xmp`（含 `RGBTable`），将 `--cube` 换为 `--xmp path/to/look.xmp`。
   - 若输入 LUT 是**包含原厂基础影调的完整转换表**（例如某品牌标准仿真 LUT，容易叠加双倍 S 曲线或偏黄），务必传入同家族的 Standard 基准 LUT 提取**相对风格差异**：
     ```powershell
     uv run --with torch --with numpy --with pillow python tools/train_zve10_look.py `
       --cube path/to/classic_chrome.cube `
       --base-cube path/to/standard.cube `
       --input-space srgb `
       --name "ClassicChrome" `
       --out build-looks/cc.json `
       --preview build-looks/cc_preview.png
     ```
   - 若输入是 **S-Log3 电影 LUT**：传 `--input-space slog3`（自动启用 `--hdr-headroom-ev 1.0` 延伸高光采样，并可按需传 `--ev-shift` 补偿 CineEI 曝光）。
   - 若使用场景线性 ProPhoto(1.8) 锚点消除双 S 曲线：传 `--scene-linear-anchor path/to/anchor.cube`。

2. **进阶：启用 Stage 3 多色温 `24-Coef` 拟合（抑制暖光/冷光偏色，导出 v2 `.zplook`）**
   若同时拥有 `<= 4100K` 暖光参考 LUT，可与仓库内置的 `docs/zve10_wb_telemetry.json` 联动，自动求解 `dyn_chroma (d1, d2, ref_offset)`：
   ```powershell
   uv run --with torch --with numpy --with pillow python tools/train_zve10_look.py `
     --cube path/to/daylight.cube `
     --base-cube path/to/standard.cube `
     --warm-cube path/to/warm_3200k.cube `
     --wb-telemetry docs/zve10_wb_telemetry.json `
     --wb-reg 0.02 `
     --name "FilmMultiCCT" `
     --out build-looks/film_cct.json `
     --preview build-looks/film_cct_preview.png
   ```

### 路线 B：从 Adobe `.dcp` 相机配置文件训练（可选 96 色卡真机闭环锚定）

```powershell
uv run --with torch --with numpy --with pillow python tools/train_zve10_look.py `
  --dcp path/to/target.dcp `
  --base-dcp path/to/sony_standard.dcp `
  --name "CustomDCP" `
  --out build-looks/custom_dcp.json `
  --preview build-looks/custom_dcp_preview.png
```
- 默认对齐 target 与 base DCP 的曝光基准；如需保留原 DCP 曝光偏移加 `--dcp-raw-exposure`。
- 若希望进一步用**真机实拍 96 色卡**做闭环校准（消除仿真与机内直出微小偏差），先按第 3 节采样生成 `anchor_shot.json`，再追加：
  `--anchor-shot-json anchor_shot.json --anchor-arw path/to/DSC00001.ARW --anchor-repeat 3`。

### 路线 C：从成对参考图目录（`before` / `after`）直接训练

准备目录结构：`pairs_dir/input/`（ZV-E10 原厂 Standard 直出 JPG）与 `pairs_dir/target/`（同名调色后目标图；目录名也兼容 `before/` 与 `after/`），图像尺寸需一一对应：

```powershell
uv run --with torch --with numpy --with pillow python tools/train_zve10_look.py `
  --pairs-dir path/to/pairs_dir `
  --name "MyGrade" `
  --out build-looks/my_grade.json `
  --preview build-looks/my_grade_preview.png
```

> **快速调试参数**：试跑流程时可加 `--quick` 缩短迭代步数；正式导出请去掉 `--quick` 以获得最佳拟合精度。

---

## 3. 96 色卡实拍与自动采样规范（用于闭环锚定或真机对比）

若用户需要拍摄 `tools/calibration_target_1920x1080.png` 进行真机锚定采样或屏幕/成片对照，必须先核对以下环境规范，避免数据本身失真：

1. **显示端设置（拍显示器时）**：
   - 显示器切换为 **sRGB 限幅模式**，**关闭 HDR**、广色域映射、Windows 自动色彩管理/夜览/护眼模式及自动亮度；
   - 色温固定为 **6500K**，亮度调至中等稳定档（约 120–180 nits），暗室环境避免屏幕表面反光；
   - 全屏 1:1 显示 `tools/calibration_target_1920x1080.png`（四角的双环定位标必须完整入镜）。
2. **相机端拍摄设置**：
   - 使用 **M 档手动曝光** + **固定自定义白平衡（约 6500K 或对准屏幕白块设 CWB）**；
   - 快门速度避开显示器 PWM 频闪（通常 `1/30s–1/60s`、`ISO 100`、光圈 `f/4–f/5.6`），以直方图确认**白块不溢出、黑块不死黑**；
   - **关闭 DRO / 自动 HDR / 镜头阴影补偿（暗角补偿）**，机内创意风格设为 **标准（ST, 0/0/0）**，同时记录 **RAW + JPEG**。
3. **自动透视矫正与 96 色块采样**：
   ```powershell
   uv run --with numpy --with pillow --with opencv-python python tools/color_calibration_target.py sample `
     path/to/DSC00001.JPG `
     --json build-looks/anchor_shot.json `
     --debug-img build-looks/anchor_debug.png
   ```
   务必检查 `anchor_debug.png` 确认 96 个采样框精准落在每个色块中央、无偏移与边缘眩光污染。

---

## 4. 训练结果自动验收门禁与偏色排查

训练完成后，AI Agent 必须读取输出日志与配方 JSON 中的 `metrics` 字段，逐项核对以下门禁后方可进入打包：

| 检查项 | 合格判据 | 异常原因与调参建议 |
| :--- | :--- | :--- |
| `monotone_ok` & `hardware_bounds_ok` | **必须均为 `True`** | 若为 `False` 禁止打包，检查输入 LUT 是否存在反转/非单调区域或极端曝光偏移。 |
| `quantized_mean_delta_e00` / `P95` | 一般风格平均 **`<= 1.5–2.5`**（高对比/强烈移色可放宽至 `<= 3.5`） | 若远高于 `4.0`：检查 `--input-space` 是否选错（如 S-Log3 误用 `srgb`）、是否缺少 `--base-cube` 导致双倍 S 曲线，或去掉 `--quick` 全量训练。 |
| `quant_drop_delta_e76`（量化落差） | 应接近 `0`（通常 **`< 0.35`**） | 落差大说明参数贴近硬件整型钳位边界，可适当提高 `--lut-norm-w`（如 `0.04`）或限制 `--max-cross`。 |
| `live_vs_photo_mean_delta_e00` | 通常 **`<= 1.0`** | 保证取景实时预览与实拍成片一致；过高说明 `live/photo` 映射分歧，检查标定模型路径。 |
| `gray_max_chroma_diff` | 偏中性风格应低（黑白/中性灰接近 `0`）；复古偏色风格按目标设计评估 | 灰轴意外偏色时提高 `--preserve-gray`（默认 `0.08`，可升至 `0.15–0.25`）。 |
| 肤色/渐变断层检查 | 检查 `--preview` 对比图无色带、肤色自然 | 出现色块/噪点时提高 `--lut-lap-w`（默认 `0.008` -> `0.015`）或 `--skin-weight`（默认 `2.0` -> `3.0`）。 |
| Stage 3 多色温（若启用） | `accepted=True` 且 `6500K_drift` 极小（`<= 2 LSB`） | 若被拒绝（`accepted=False`），工具会自动回退安全 P1 缩放，不破坏 6500K 基准；也可调大 `--wb-reg`。 |

> **黑白色调/单色滤镜提示**：`--auto-cross` 默认开启，会自动识别单色滤镜并将 8-Coef 交叉项锁为 `0`，防止暗部冒彩噪；如需手动强制关闭交叉耦合可传 `--max-cross 0`。

---

## 5. 打包 `.zplook` 集合包并导入相机

1. **编写清单文件 `manifest.json`**（每个 `.zplook` 包最多 **64 款**滤镜）：
   ```json
   [
     {
       "id": "my_classic_chrome",
       "name": "Classic Chrome",
       "short": "CC",
       "json": "build-looks/cc.json",
       "adjust": {
         "contrast": 0,
         "saturation": 0,
         "highlights": 0,
         "shadows": 0,
         "fade": 0,
         "strength10": 10
       }
     }
   ]
   ```
   - **字段字节硬约束**（UTF-8，含末尾 `\0` 必须严格小于上限）：
     - `id`：`< 32` 字节，包内唯一；
     - `name`：`< 64` 字节；
     - `short`：`< 8` 字节（建议 2–6 个 ASCII 字符或 1–2 个汉字，显示在顶部状态胶囊中）；
     - `adjust`：可选默认值，`strength10` 范围 `0..10`（10 = 100%）。
   - 如需从现有 `.zplook` 零损迁入条目并混编新训练配方，可用 `{"migrate_from_bundle": "assets/lut/zvp_default.zplook", "id": "<look_id>"}`。

2. **执行打包（自动选择 v1/v2，含 `dyn_chroma` 时自动升 v2）**：
   ```powershell
   uv run python tools/pack_zplook.py bundle build-looks/manifest.json --out build-looks/my_pack.zplook
   ```
   确认终端输出 `OK packed zplook v... (... looks, entry=...B, total=...B)`。

3. **上机热导入与实拍复核**：
   - 将 `.zplook` 拷入 SD 卡 **`/ZVP/LUTS/`**（不再兼容旧路径）；
   - 在相机取景画面 **左边缘向右滑** 打开滤镜抽屉 → 点击顶栏类型键 → 进入 **SD 图标** 选择导入；
   - 建议在日光与室内暖光（约 3200K）下分别实拍一张灰卡/肤色样片，核对成片与取景预览一致性。
