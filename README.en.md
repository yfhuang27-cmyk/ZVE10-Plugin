<div align="center">

# ZVE10-Plugin

**A lightweight on-camera plugin that unlocks extra features for the Sony ZV-E10 (Gen 1, `ILCE-ZV-E10`)**

Non-destructive · Clean semi-transparent menu · Instant safe rollback

<p>
  <img src="https://img.shields.io/badge/Camera-Sony%20ZV--E10%20(Gen%201)-black?style=flat-square" height="20" alt="Target Camera">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-Looks%20%26%20Poses%20Hub-2563eb?style=flat-square" height="20" alt="ZVP-Share Hub"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#sponsor"><img src="https://img.shields.io/badge/Sponsor-Token%20Support-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="Sponsor"></a>
</p>

**English** · [简体中文](README.md) · [繁體中文](README.zh-TW.md) · [Tiếng Việt](README.vi.md) · [日本語](README.ja.md) · [ภาษาไทย](README.th.md) · [Bahasa Indonesia](README.id.md)

[Features](#-features) · [Quick Start](#-quick-start) · [Quick Controls](#-quick-controls) · [Docs & Creator Guides](#-docs--creator-guides) · [ZVP-Share Hub](https://nolan2628.github.io/ZVP-Share/) · [Community](#-community) · [Sponsor](#sponsor)

</div>

---

## ✨ Features

> [!NOTE]
> Exclusively for the **first-generation Sony ZV-E10 (`ILCE-ZV-E10`)** (verified on FW `2.02 / 2.03`; ZV-E10 II is not supported). All ✅ features are hardware-verified.

| Area | Feature | Status | Summary |
| :---: | :--- | :---: | :--- |
| **Overlay** | **Swipe-Right Filter Drawer** | ✅ | Dual card-free built-in packs: V3 (70 looks incl. VLog 11 & NC+/VLV+/AST+) & V1Fuji (11 Fuji looks), 9-axis live tuning, SD `.zplook` hot-import & [ZVP-Share Hub](https://nolan2628.github.io/ZVP-Share/) |
| **Display** | **Portrait Pose Line-Art Guide** | ✅ | Zero-overlay clean live-view guide (centered in 16:9 above the stock bar, full shutter/touch pass-through); dedicated C1 setup page with `.zppose` packs, `2×3` gallery, 5 angles, mirror & Start button; supports auto gravity rotation, temporary W/T rocker cycling (1.2s top pill toast) & 15% auto-fade while adjusting params (instant restore on S1 half-press), plus [ZVP-Share Poses](https://nolan2628.github.io/ZVP-Share/) |
| **Display** | **LCD Calibration / Aspect Mask** | ✅ | Rear-LCD-only transparent calibration workbench (zero effect on recorded files); 12 aspect masks & rule-of-thirds guides |
| **Display** | **Monitor LUT / Color Pad / AF Box** | ✅ | Log/HLG Monitor LUT restore, long-press `Fn` 2D Color/WB pad baked SOOC, and single-photo playback focus box |
| **Image** | **4.9K Oversampling & OpenGate 3:2** | ✅ | 4.9K oversampling (1080p `8/10-bit 4:2:2`, 4K 150M) & **3:2 OpenGate** (LCD desqueeze, dual-layer DAR, `10s` fuse), RAM-only (`10-bit` uses 8-bit content in a 10-bit container) |
| **Image** | **RAW External Rec (HD / 3:2 · USB)** | ✅ | HD & 3:2 OpenGate `cRAW` / uncompressed 12-bit `RAW` at `30fps` zero-drop, USB PC Remote only (SD disabled); `ZVP-Tool.exe` syncs bidirectionally & unpacks CinemaDNG + `.WAV` (`SSD`/`4.9K 30` WIP) |
| **Image** | **Safety Shutter** | ✅ | Automatic minimum still shutter speed floor scaled by real-time equivalent focal length (isolated from movie mode) |
| **Image** | **Portrait Beauty** | ✅ | Independent toggles for pre-shot FC skin-softening presets & post-shot auto retouch; slider tuning and retouch workbench with hardware JPEG output to `ZVP/BEAUTY/` (originals kept) |
| **Image** | **Recording Auto-Lock (AWB/AE)** | ✅ | 4-mode toggle (`Off / AWB / AE / AWB+AE`) locking AWB & AE while recording with auto-release on stop, top-right `AWB-L` indicator, and manual zoom-lever AWB Lock toggle (native model API, zero NVRAM writes) |
| **Tools** | **Focus / Film Bracket & Double Exposure** | ✅ | Automated multi-step focus bracketing, 2/3-shot RAM film bracketing, and in-camera Double Exposure with ghost preview, EXIF & result gallery |
| **Tools** | **Live Photo (Motion Photo)** | ✅ | Auto-stops at `1.5s / 2.0s / 3.0s / 5.0s` and switches to stock HD to pack Motion Photos into `ZVP/LIVE/`; keeps source clips playable in-camera with static cover preview |
| **Tools** | **Custom Shutter Sound & File Share** | ✅ | Left: built-in sounds + SD `.WAV` import & top-left switcher widget; Right: wireless File Share (HTTP album with `All/JPG/ARW/MP4`, native Sony `THMBNL` MP4 cover thumbnails, **SD card root browser**, isolated selection, **dual-buffer async read-ahead** for HTTP/FTP, plus FTP auto-push & 5GHz AP/STA) |
| **Control** | **Mode Dial / Lever / Skip S&Q / Touch** | ✅ | 25 zoom-lever actions (incl. manual AWB Lock), Virtual Mode Dial (P/A/S/M & PP), **Skip S&Q Mode (direct Still/Movie toggle without stopping Timecode)**, edge-swipe toggles, and native MENU/Fn/Playback touch |
| **System** | **Auto Flip / 5GHz Wi-Fi / Temp Overlay / Reset** | ✅ | 180° flip-screen adaptation, on-demand China-standard 5GHz Wi-Fi (armed without NVRAM writes until Wi-Fi starts), full-width temp overlay, and two-tap Safe Reset |
| — | **Super Burst (`超级连拍`)** | 🚧 | Planned on the roadmap |
| — | **[New UI](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | In development with Creator App support |

---

## 🚀 Quick Start

### Option 1: AI Agent Guided Install (Recommended)
Connect your ZV-E10 over USB (**Mass Storage** mode) and ask your AI coding assistant (Antigravity, Claude Code, Cursor, etc.) to follow:
- **Global routing & guardrails**: [`AGENTS.md`](AGENTS.md)
- **Install & troubleshooting Skill**: [`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

The Agent automatically fetches the matching **`full`** or **`lite`** release binary (`zh` / `tw` / `en` / `vi` / `ja` / `th` / `id`) from **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** (for **custom feature selection**, **Fork this repository** and build in the cloud via **Actions -> Custom Plugin Build** — **local compilation is strictly prohibited for regular users and restricted to developers only**), then runs serialized SHA256/ABI checks, camera health checks, staging, preload setup, and log verification step by step.

### Option 2: Manual USB Install & Building from Source
- **Windows First-Time Driver Note**: Download [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) and install **`libusbK`** for both Mass Storage (`054C:0D95`) and Service Mode (`054C:0336`). Seeing **"Check the connected device"** on the LCD during USB communication is normal — **do NOT unplug the cable**.
- Full CLI commands, uninstall steps, host tests, and ARM cross-build instructions: **[Installation & Developer Guide](docs/developer-guide.en.md)**.

### Option 3: Android Install (Experimental)
- Requires **Shizuku** or **Root** permissions.
- This is an experimental installation method. See **[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)** for details and usage instructions.

### Safety & Instant Stock Recovery
1. **No Card, No Plugin**: Booting without an SD card keeps the camera 100% stock.
2. **SD Card Switches (`ZVP_OFF` / `ZVP_UNINSTALL`)**: Create an empty `ZVP_OFF` file in the SD root to bypass on boot, or `ZVP_UNINSTALL` to fully uninstall and revert NVRAM keys on the next boot without a PC.
3. **In-Camera Safe Reset**: Tap **System -> Safe Reset** twice within 3 seconds to restore all settings to stock defaults.

> [!CAUTION]
> **Disclaimer**: Unofficial experimental plugin exclusively for the Gen 1 Sony ZV-E10 (`ILCE-ZV-E10`). Back up your camera settings before use; you assume all risks.

---

## 🎮 Quick Controls

| Gesture / Button | Action | Notes |
| :--- | :--- | :--- |
| **Press `C1`** | Toggle plugin main menu | Switchable to Hold >=500ms under **Control** |
| **Swipe right from left edge** | Open **Filter Drawer** | Non-blocking shutter; toggleable under **Control** |
| **Swipe left from right edge** | Toggle **Pose Guide Overlay** | Clean zero-HUD live-view overlay; temporary W/T rocker cycling when active; toggleable under **Control** |
| **Hold `Fn` (>=500ms)** | Toggle **2D Color / WB Pad** | Baked into SOOC shots; toggleable under **Control** |
| **Zoom Lever / Hold Center** | **Virtual Mode Dial** & 25 actions | Independently mappable to W / T under **Control** (incl. manual AWB Lock) |

---

## 📚 Docs & Creator Guides

| What You Want to Do | Guide / Agent Skill |
| :--- | :--- |
| Detailed feature walkthrough, SD card folders & specs | **[User Guide (English)](docs/user-guide.en.md)** · [简体中文](docs/user-guide.md) |
| Manual USB install, full uninstall, source build & repo layout | **[Developer Guide (English)](docs/developer-guide.en.md)** · [简体中文](docs/developer-guide.md) |
| Train custom `.zplook` filters from `.cube` / `.xmp` / `.dcp` or photo pairs | **[Filter Training Skill](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share Looks](https://nolan2628.github.io/ZVP-Share/) |
| Create 5-angle `.zppose` pose packs via AI generation, photo redraw, or `--from-photo` | **[Pose Creation & Packing Skill](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share Poses](https://nolan2628.github.io/ZVP-Share/) |
| Deep dives: Virtual Mode Dial, color pipeline RE, USB RAW ExtRec architecture, or 640×480 UI spec | [Virtual Mode Dial](docs/virtual-mode-dial.md) · [Color Pipeline Map](docs/zve10_color_pipeline_map.md) · [USB ExtRec Architecture](docs/zve10_usb_rec_architecture.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 Community

Have feedback, feature ideas, or questions? Come chat with us on Discord:

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## Sponsor

If this project helps your research in Sony camera reverse engineering or cross-generation firmware porting, feel free to support ongoing R&D, hardware wear, and **AI token costs** via WeChat Pay or Alipay:

| WeChat Pay | Alipay |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="WeChat Sponsor"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="Alipay Sponsor"> |

You can also directly sponsor an **AI Subscription (ChatGPT / Gemini) redemption code or gift card** (send codes, activation links, or gift cards to the email below):

- **Receiving Email**: 📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

---

## 🙏 Acknowledgments

This project builds on the research and open-source contributions of:

| Project | License | Reference |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | Sony audio encoding, sample WAV sounds, AWB priority optimization, and film color pipeline & filter implementation reference |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | ZV-E10 on-screen overlay rendering and input foundation |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | Gen 1 ZV-E10 native 5GHz Wi-Fi & channel unlock reference |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | ZV-E10 native MENU & Fn touch integration (`MTF2`), oversampling / 10-bit 4:2:2 & bitrate boost (`HdComp0` / `Cine422` / `BitrateBoost` -> `zvp_hires.h/.c`), and Mode 10 Full-FOV Binning (`OpenGate32` -> `zvp_opengate.h/.c`) RE and patch reference |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | ZV-E10 USB service-mode debugger, file staging, and reboot toolkit (`third_party/camtool` submodule) |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | Sony USB MSC/Senser authentication & transport library (`third_party/pmca` submodule) |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | Lightweight embedded UI library powering the overlay menu |

---

<div align="center">
Original code and docs are licensed under the <a href="LICENSE">GNU GPLv3</a> · Third-party components retain <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> and their respective licenses
</div>
