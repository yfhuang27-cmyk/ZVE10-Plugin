# ZVE10-Plugin User Guide

[Back to README](../README.en.md) · [简体中文](user-guide.md) · [Developer & Manual Install Guide](developer-guide.en.md)

---

## 1. Menu Layout & Shortcuts

- **Toggle Main Menu**: Press the top **C1 button** to open or hide the 5-tab Bento main menu (`Display / Image / Tools / Control / System`).
- **Avoid Accidental C1 Presses**: Under **Control -> C1 Hotkey**, switch C1 to **Hold 1s (>=500ms)** so short taps keep your stock shortcut while holding opens the plugin.
- **Dual Edge-Swipe Shortcuts** (active in live view without interrupting S1/S2 shutter, auto-mirrored on 180° flip, independently toggleable under **Control**):
  - **Swipe right from the left edge**: Open the lightweight **Filter Drawer** (tap the right live-view area or swipe left to close).
  - **Swipe left from the right edge**: Toggle the **Portrait Pose Line-Art Overlay**.
- **Transparent Live Workbenches**: Opening **Display Cal** or **Aspect Mask** under **Display** hides the menu into a transparent live-view workbench with wheel-ruler sliders and `Drag-to-Peek` preview.
- **Input Methods**: Full touch support (with 180° flip adaptation) alongside D-pad, control dials, and `OK` button navigation.

---

## 2. Film Color Filters & 2D Color Pad

> [!TIP]
> **🌐 [ZVP-Share Online Looks & Poses Hub](https://nolan2628.github.io/ZVP-Share/)**: Preview looks in-browser with 4-channel hardware response simulation across 4 reference scenes or your own photos, and export custom `.zplook` bundles (up to 64 looks).

### Dual Built-In Packs & SD Hot-Import
- Ships card-free with both **Built V2 (default, 56 calibrated presets)** and **Built V1 (classic 56 presets)** covering Sony 12 / Fuji 11 / Ricoh GR 7 / Lumix G9M2 7 / Pentax 5 / Leica M8 / ARRI 10 / Hasselblad X2D & HNCS 3, switchable anytime from the drawer's **SD** list with reboot persistence.
- Copy custom `.zplook` (`ZPLOOK01` v1/v2) bundles onto your SD card in (legacy paths removed):
  ```text
  /ZVP/LUTS/
  ```
  (Bundles pushed to on-camera `/setting/zvp/bundles/` are also discovered automatically.)
- **Swipe right from the left edge** to open the Filter Drawer -> tap the top-bar category selector -> open the **SD icon** to scan, validate, and hot-load custom packs. Includes 9 real-time tuning sliders (`Drag-to-Peek`, single-axis tap zeroing, and instant reset).

### Long-Press `Fn` 2D Color Pad
- In live view, **hold `Fn` (>=500ms)** to summon the floating 2D Color/Tone & WB Shift pad baked directly into SOOC images (toggle off under **Control -> Fn Long Press**).

### Training Custom Filters
- Train native 4-channel hardware recipes from `.cube`, Adobe `.xmp`, `.dcp`, or paired `before/after` folders, with optional Stage 3 multi-CCT `24-Coef` fitting and 96-patch camera anchoring.
- See **[Custom Filter Training & `.zplook` Packing Guide](../.agents/skills/zve10-look-train/SKILL.md)** for full CLI commands, 96-patch sRGB/6500K capture rules, and ΔE acceptance gates.

---

## 3. Portrait Pose Line-Art Guides (`.zppose` / Loose Images)

> [!TIP]
> **🌐 [ZVP-Share Portrait Pose Guides](https://nolan2628.github.io/ZVP-Share/)**: Switch to the **Pose Guides** tab to preview multi-angle `.zppose` packs in a 1:1 camera viewfinder simulator (colors, opacity, mirror, rotate, and custom photo backdrop), merge multiple packs with a live `<= 512 KiB` RAM fast-cache meter, or submit your own packs.

### Creating Line Art & Packing into `.zppose` (Recommended, `< 5ms` Switching)
Pose guides can be created through 4 workflows and packed via [`tools/pack_pose_bundle.py`](../tools/pack_pose_bundle.py) into compact 2-bit RLE `.zppose` packs (~70 KB per 5-angle set; packs `<= 512 KiB` remain cached in RAM while active):
1. **AI Text-to-Image Generation**: Prompt a multimodal AI generator for pure-white (`#FFFFFF`) dual-layer 3D mannequin line art (bold black outer contours + light-gray internal 3D construction lines), then rotate the virtual camera for all 5 views.
2. **AI Photo-to-Lineart Redraw (Recommended for Reference Photos)**: Feed real portrait photos to an AI image-editing model to redraw clean white-background 3D mannequin line art (removing busy backgrounds and shadows) and synthesize the remaining angles.
3. **Local Offline Extraction (`--from-photo`)**: Run `pack_pose_bundle.py --from-photo` on clean or shallow-DOF photos (add `--with rembg --with onnxruntime` for busy backgrounds).
4. **Existing Line Art / 3D Exports**: Import dual-layer white-background PNG/JPG line art (`900×1200` 3:4 vertical with 6%–10% margin works best).

> See **[Portrait Pose Prep & `.zppose` Packing Guide](../.agents/skills/zve10-pose-pack/SKILL.md)** for ready-to-use AI prompt templates and QA verification checklists.

```powershell
# Pack a line-art folder, verify CRC32 & dump upright PNG previews
uv run --with pillow --with numpy python tools/pack_pose_bundle.py pack <pose_dir> -o poses_portrait.zppose
uv run --with pillow python tools/pack_pose_bundle.py verify poses_portrait.zppose --dump-dir verify_out --upright

# Offline extraction from portrait photos (preview with --compare first to tune --detail 0.0..1.0)
uv run --with pillow --with numpy python tools/pack_pose_bundle.py preview photo.jpg -o guide.png --from-photo --detail 0.45 --compare overlay.jpg
uv run --with pillow --with numpy python tools/pack_pose_bundle.py pack <photo_dir> -o photo_poses.zppose --from-photo --detail 0.45
```

- **Multi-Angle Grouping**: Name views of the same pose with the same prefix plus `_front`, `_diag`, `_side`, `_high`, `_low`, or `_back` suffixes to group and sort automatically.
- **Copy to SD Card**: Place themed `.zppose` packs (keep each `<= 512 KiB`, ~25–35 poses) in:
  ```text
  /ZVP/POSES/
  ```
  (Loose `.PNG` / `.JPG` files are supported too, but high-res PNG decoding takes 2–3 seconds and omits grid thumbnails; `.zppose` is strongly recommended.)

### Live Shooting Overlay Controls
- **Swipe left from the right edge** (or tap **Display -> Pose Guide**) to launch directly in live view—fitted to the **16:9 region** (`y=34..393`), keeping the bottom parameter bar clear while passing center-screen touch AF & shutter through.
- **Top bar**: `< Prev` | `Front 1/5` (cycle angle) | `Next >` | **`Grid`** (2×3 thumbnail popup with `Poses` & `Angles` tabs) | **`Close`**.
- **Bottom bar**: `<Pack Name>` (switch `.zppose` packs or `SD Imgs`) | `Mirror` | `Rotate` (`0°/90°/180°/270°`) | `Color` (Amber/White/Green/Cyan) | `Opacity` (`25%/40%/60%/85%`).
- Swipe in from the right edge again or tap **`Close`** to turn off and release all RAM buffers; auto-hides in menus, playback, or movie recording, and stays mutually exclusive with Double Exposure ghost preview.

---

## 4. Video Sampling Recording (4.9K Oversampling & Full-FOV Binning)

Open **Image -> Video Sampling & Bitrate** to switch readout and encoding pipelines in RAM (no flash writes):

| Mode | Required Camera Movie Mode | Highlights & Options | Playback Note |
| :--- | :--- | :--- | :--- |
| **4.9K Oversampling** | **XAVC S 4K 30p (29.97p)** | Non-binned 4.9K readout encoded as **1080p `8/10-bit 4:2:2` (`100/150/200M`)** or **4K `8-bit 4:2:0` (`150M`)** | `4:2:2` requires PC playback; `10-bit` stores 8-bit content in a 10-bit container |
| **Full-FOV Binning 1080p** (Mode 10 `3×3` Binning) | **XAVC S HD 24p / 25p / 30p** | 12-bit hardware `3×3` pixel binning retaining **`1.00×` full APS-C 16:9 FOV** with **significantly lower rolling shutter**; supports `8-bit 4:2:0` (`100/150/200M`) and `8/10-bit 4:2:2` (`50/100/150/200M`) | `8-bit 4:2:0` plays back in camera; `4:2:2` requires PC playback; `10-bit` stores 8-bit content in a 10-bit container |

> [!IMPORTANT]
> Automatic movie-spec sync (`movie_sync`) only writes Backup keys on NTSC cameras, and persists the original movie Backup keys to `/setting/zvp/movie_snap.bin` before writing. PAL cameras are refused (`PAL: set spec manually`); select 4K 25p / HD 25p in the camera menu instead. If a power loss/battery pull left un-restored movie Backup values, the next boot, no-SD-card boot, Safety Reset, or `ZVP_UNINSTALL` boot restores them automatically; if the plugin is already uninstalled, use **Setup -> Setting Reset -> Camera Settings Reset** in camera.

---

## 5. Custom Shutter Sounds

1. Prepare uncompressed **PCM `.wav` files** (`8/16/24/32-bit`, mono/stereo, `8000–192000 Hz`; input WAV **`<= 1 MB`** and **`<= 5s`**, effective hardware playback cap **`~2.06s` / `51,168 B` F0** due to the `51,200 B` DMM APP block—longer clips are auto-trimmed with a 15 ms fade-out to prevent stock reader hang; `0.1–1.5s` best for burst; samples in [`assets/sounds/`](../assets/sounds/)).
2. Copy into any of these SD card folders (first recommended):
   ```text
   /PRIVATE/M4ROOT/GENERAL/SOUNDS/
   /PRIVATE/SONY/PRO/SOUNDS/
   /SOUNDS/
   ```
3. Enable and preview under **Tools -> Custom Shutter Sound**; turn on **Mini** for quick top-left switching during shooting.

---

## 6. Virtual Mode Dial, Shooting Tools & Native Enhancements

- **Virtual Mode Dial** (details in [virtual-mode-dial.md](virtual-mode-dial.md)): Assign **Zoom Lever W/T** or **Hold Center** under **Control** to switch P/A/S/M/Auto/Scene/Movie/S&Q and Picture Profiles on-screen.
- **Skip S&Q Mode**: Enable **Control -> Skip S&Q Mode** so the top mode button cycles directly between **Still and Movie** without actually showing the S&Q view (preventing S&Q from stopping Free Run Timecode; if already in S&Q, pressing the mode button still returns cleanly to Still).
- **Focus Bracket / Film Bracket / Double Exposure** (under **Tools**):
  - **Focus Bracket**: Automated multi-step focus sequence with lens telemetry.
  - **Film Bracket**: Automatic 2/3-shot multi-look film bracketing in RAM (zero flash wear).
  - **Double Exposure**: 5 in-camera integer blend modes (Screen/Lighten/Average/Weighted/Multiply) with ghost preview and EXIF preservation.
- **Native MENU & Fn Touch**: Touch and swipe stock MENU tabs/rows/popups and the Fn grid whenever the plugin menu is hidden (toggle under **Control -> Menu/Fn Touch**).
- **Playback Focus Box**: Reads Sony MakerNote (`0x2027`/`0x2037`) in single-photo playback to display the focus frame with orientation tracking, RAW+JPEG protection, and auto-hide in zoom/grid/video views (toggle under **Display -> PB Focus Box**).
- **Safety Shutter**: Automatically enforces a minimum still shutter speed scaled by real-time equivalent focal length (isolated from movie paths).

---

## 7. Included Lens Test Charts & Color Calibration Targets (`tools/`)

Four ready-to-use images are bundled in [`tools/`](../tools/):
- **Lens Sharpness & Distortion Charts** ([`tools/gen_lens_test_chart.py`](../tools/gen_lens_test_chart.py)):
  - [`tools/lens_chart_3840x2160_16x9.png`](../tools/lens_chart_3840x2160_16x9.png): 16:9 4K full-screen chart for sharpness, distortion, and oversampling comparisons.
  - [`tools/lens_chart_4500x3000_3x2.png`](../tools/lens_chart_4500x3000_3x2.png): 3:2 full-frame chart.
- **96-Patch Color Calibration Targets** ([`tools/color_calibration_target.py`](../tools/color_calibration_target.py)):
  - [`tools/calibration_target_1920x1080.png`](../tools/calibration_target_1920x1080.png): 1920×1080 master target for display sampling and custom look training.
  - [`tools/DSC09999.JPG`](../tools/DSC09999.JPG): Camera-playable DCF/EXIF JPEG (`6000×3376`); copy to `/DCIM/100MSDCF/` on your SD card to compare directly in ZV-E10 playback when tuning **Display Cal**.
