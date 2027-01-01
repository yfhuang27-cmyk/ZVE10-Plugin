<div align="center">

# ZVE10-Plugin

**让第一代 Sony ZV-E10（`ILCE-ZV-E10`）解锁更多实用功能的轻量化相机插件**

无需破坏原厂系统 · 极简半透明悬浮菜单 · 随时一键还原

<p>
  <img src="https://img.shields.io/badge/适用机型-Sony%20ZV--E10%20(一代)-black?style=flat-square" height="20" alt="适用机型">
  <a href="LICENSE"><img src="https://img.shields.io/badge/开源协议-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-滤镜与姿势市场-2563eb?style=flat-square" height="20" alt="ZVP-Share 滤镜与姿势市场"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-交流群-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#赞助支持"><img src="https://img.shields.io/badge/赞助-Token%20支持-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="赞助支持"></a>
</p>

[English](README.en.md) · **简体中文** · [繁體中文](README.zh-TW.md) · [Tiếng Việt](README.vi.md) · [日本語](README.ja.md) · [ภาษาไทย](README.th.md) · [Bahasa Indonesia](README.id.md)

[功能一览](#-功能一览) · [快速开始](#-快速开始) · [常用快捷操作](#-常用快捷操作) · [文档与创作指南](#-文档与创作指南) · [ZVP-Share 滤镜与姿势市场](https://nolan2628.github.io/ZVP-Share/) · [社区交流](#-社区交流) · [赞助支持](#赞助支持)

</div>

---

## ✨ 功能一览

> [!NOTE]
> 仅适用于第一代 **Sony ZV-E10（`ILCE-ZV-E10`）**（固件 `2.02 / 2.03` 已验证，不支持 ZV-E10 II）。以下标 ✅ 功能均已在真机实测稳定。

| 分类 | 核心功能 | 状态 | 一句话说明 |
| :---: | :--- | :---: | :--- |
| **浮层** | **左滑滤镜抽屉** | ✅ | 免卡内置 V3（70 款，含 VLog 11 款与 NC+/VLV+/AST+）与 V1Fuji（11 款富士）两套滤镜、9 项实时微调与 SD 卡 `.zplook` 热导入，搭配 [ZVP-Share 滤镜市场](https://nolan2628.github.io/ZVP-Share/) 试色打包 |
| **显示** | **人像姿势线稿引导** | ✅ | 零浮窗纯净取景叠加（16:9 居中避让底栏，全程透传快门与触控对焦）；C1 独立设置子页选 `.zppose` 包、`2×3` 图库、5 视角、镜像与「开始拍摄」；支持重力感应自动旋屏、启用态 W/T 拨杆盲切（1.2s 顶部胶囊提示）与调参自动淡出至 15%（半按 S1 即时恢复），搭配 [ZVP-Share 姿势市场](https://nolan2628.github.io/ZVP-Share/) |
| **显示** | **屏幕校色 / 构图遮罩** | ✅ | 仅改善机背 LCD 观感（不影响原片）的透明实时校色工作台；12 档画幅遮罩与三分辅助线 |
| **显示** | **监看还原 / 伪色 / 调色盘 / 对焦框** | ✅ | Log/HLG 监看还原与仅监看伪色曝光辅助（阈值支持 SD 卡 `ZVP/CONFIG/FC.TXT`）、长按 `Fn` 二维调色盘直出成片、单张照片回放自动显示合焦框 |
| **影像** | **4.9K 超采 & OpenGate 3:2** | ✅ | 解锁 4.9K 超采（1080p `8/10bit 422`、4K 150M）与 **3:2 OpenGate** 全片门录制（LCD 反挤压、双层 3:2 比例、`10s` 熔断），纯内存不写闪存（`10-bit` 为 10-bit 容器存 8-bit 内容） |
| **影像** | **RAW 外录（HD / 3:2 · USB）** | ✅ | 支持 HD 与 3:2 全片门 `cRAW` / 无压真 12-bit `RAW`（`30fps` 零丢帧），仅限 USB 遥控外录（禁用 SD 卡）；配套 `ZVP-Tool.exe` 双向同步并解包 CinemaDNG + `.WAV`（`SSD`/`4.9K 30` 暂未开放） |
| **影像** | **自定义安全快门** | ✅ | 按实时等效焦距自动维持拍照最低安全快门下限（自动隔离视频模式） |
| **影像** | **人像美颜** | ✅ | 拍前 FC 美肤预设与拍后自动修图双独立开关；内置滑块调参与修图工作台，硬件 JPEG 直通输出至 `ZVP/BEAUTY/`，不覆盖原图 |
| **影像** | **录像自动锁定 (AWB/AE)** | ✅ | 4 档开关（`关 / AWB / AE / AWB+AE`），开录自动锁定白平衡与曝光、停录自动释放，配右上角 `AWB-L` 指示与变焦拨杆手动切换 AWB 锁定（纯原厂模型接口，零写闪存与 NVRAM） |
| **工具** | **对焦包围 / 胶片包围 / 双重曝光** | ✅ | 多步进自动对焦包围、2/3 张多滤镜胶片模拟包围、机内双重曝光（半透鬼影预览、EXIF 保留与成片放大预览） |
| **工具** | **实况照片 (Live Photo)** | ✅ | 设 `1.5s / 2.0s / 3.0s / 5.0s` 自动停录并切原厂 HD 规格，封装 Motion Photo 至 `ZVP/LIVE/`；保留原视频可机内观看，并支持静态封面预览 |
| **工具** | **自定义快门音 & 无线文件共享** | ✅ | 左侧内置音效 + SD 卡 `.WAV` 导入与左上角浮窗；右侧无线文件共享（HTTP 扫码相册支持 `全部/JPG/ARW/MP4`、索尼原厂 `THMBNL` 视频封面缩略图、**SD 卡根目录浏览器**与独立全选隔离，HTTP/FTP 新增**双缓冲异步预读**，另支持 FTP 边拍边推与 5GHz AP/STA） |
| **操控** | **虚拟模式拨盘 / 拨杆 / 跳 S&Q / 全触控** | ✅ | 变焦拨杆 25 项自定义（含手动 AWB 锁定）、虚拟模式拨盘直切 P/A/S/M 与 PP、**模式键跳过 S&Q（拍照↔录像直切不中断 Timecode）**、左右边缘手势开关、原厂 MENU/Fn/回放全触控 |
| **系统** | **翻转自适应 / 5GHz Wi-Fi / 温度浮窗 / 复位** | ✅ | 180° 自拍屏自动转向、中国区 5GHz Wi-Fi **按需激活**（开启仅待命零写 NVRAM，启用/调用 Wi-Fi 时自动启动）、通栏温度浮窗、双击一键安全复位 |
| — | **超级连拍** | 🚧 | 路线图规划开发中 |
| — | **[新UI](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | 正在开发，支持 Creator App |

---

## 🚀 快速开始

### 方式一：AI Agent 引导安装（推荐）
不会命令行也没关系——接好相机 USB（设为 **大容量存储**），让你的 AI 编程助手（Antigravity / Claude Code / Cursor 等）阅读本仓库的：
- **全局守则与路由**：[`AGENTS.md`](AGENTS.md)
- **安装与排错 Skill**：[`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

Agent 会按你的语言从 **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** 自动获取 **完整版（`full`）** 或 **精简版（`lite`）** 多语言预编译包（支持简体中文 / 繁體中文 / English / Tiếng Việt / 日本語 / ภาษาไทย / Bahasa Indonesia；如需**自选功能模块**，请先 **Fork 本仓库**，在自己仓库的 **Actions -> Custom Plugin Build** 云端勾选构建，**强制约束禁止普通用户本地编译，本地编译仅限开发者**），并严格串行完成校验、体检、推机、启用与日志验收。

### 方式二：手动 USB 安装与自行编译
- **Windows 首次连机须知**：下载 [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) 为大容量存储（`054C:0D95`）与服务模式（`054C:0336`）安装 **`libusbK`** 驱动；通信时相机弹出 **「请检查所连接的设备」** 属正常现象，**切勿拔线**。
- 完整安装命令、卸载步骤、主机单测与多语言交叉编译请见 **[安装与开发者说明](docs/developer-guide.md)**。

### 方式三：Android 端安装（实验性）
- 需 **Shizuku** 或 **Root** 权限。
- 该方式为实验性方案，具体步骤与注意事项请参考项目：**[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)**。

### 安全与回退保障
1. **拔卡即停**：未插 SD 卡开机时插件保持休眠，100% 原厂启动。
2. **SD 卡开关（`ZVP_OFF` / `ZVP_UNINSTALL`）**：根目录建空文件 `ZVP_OFF` 临时停用；建 `ZVP_UNINSTALL` 开机一次即可无电脑彻底卸载并还原原厂键值。
3. **机内安全复位**：在 **「系统 -> 安全复位」** 3 秒内连点两次，全部设置一键回滚原厂默认。

> [!CAUTION]
> **免责声明**：本插件为非官方实验项目，仅支持第一代 Sony ZV-E10（`ILCE-ZV-E10`）。使用前请妥善备份设置，使用风险由使用者自行承担。

---

## 🎮 常用快捷操作

| 操作方式 | 对应功能 | 备注 |
| :--- | :--- | :--- |
| **按 `C1` 键** | 打开 / 关闭插件主菜单 | 可在「操控」改为长按 ≥500ms 防误触 |
| **左边缘向右滑** | 呼出 **滤镜抽屉** | 不中断快门；「操控」页可独立开关 |
| **右边缘向左滑** | 开启 / 关闭 **姿势线稿** | 零浮窗纯净取景，16:9 居中避让底栏；启用态 W/T 拨杆临时切姿；「操控」页可独立开关 |
| **长按 `Fn` 键** | 呼出 **二维调色盘 / WB 偏移** | 实时直出成片；「操控」页可关闭 |
| **变焦拨杆 / 长按中央键** | 呼出 **虚拟模式拨盘** 等 25 项功能 | 在「操控」页自由配置 W / T 两端（含手动 AWB 锁定） |

---

## 📁 SD 卡 `ZVP/` 目录规范

所有 SD 卡资源与配置均按 **FAT32 8.3 短名**分类存放（不再兼容旧根目录路径）：

```text
SD:/ZVP/
├── LUTS/           # 自定义滤镜包 (.zplook)
├── CONFIG/
│   ├── FC.TXT      # 伪色阈值配置
│   └── WIFI.CNF    # Wi-Fi STA 配置
├── LOGS/
│   └── FLOG.CSV    # 拍照滤镜记录 CSV
├── POSES/          # 人像姿势线稿包 (.zppose / PNG / JPG)
├── DOUBLE/         # 双重曝光合成成片
├── BEAUTY/         # 人像美颜输出成片
└── LIVE/           # 实况照片 Motion Photo 输出
```

---

## 📚 文档与创作指南

| 你想做什么 | 对应文档 / Agent Skill |
| :--- | :--- |
| 查看各项功能的完整玩法、SD 卡目录与参数说明 | **[使用指南（中文）](docs/user-guide.md)** · [English](docs/user-guide.en.md) |
| 手动命令行推机、卸载、从源码交叉编译与目录结构 | **[安装与开发者说明（中文）](docs/developer-guide.md)** · [English](docs/developer-guide.en.md) |
| 用 `.cube` / `.xmp` / `.dcp` 或参考图训练自定义滤镜并打 `.zplook` 包 | **[滤镜训练 Skill](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share 滤镜市场](https://nolan2628.github.io/ZVP-Share/) |
| 用 AI 生图、真实照片重绘或本地抽线制作 5 视角 `.zppose` 姿势包 | **[姿势制作与打包 Skill](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share 姿势市场](https://nolan2628.github.io/ZVP-Share/) |
| 了解虚拟模式拨盘、色彩管线逆向、USB RAW 外录架构或 640×480 UI 规范 | [虚拟模式拨盘](docs/virtual-mode-dial.md) · [色彩管道映射](docs/zve10_color_pipeline_map.md) · [USB 外录架构](docs/zve10_usb_rec_architecture.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 社区交流

欢迎加入 Discord 社区交流使用体验、反馈问题或讨论新功能想法：

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-加入交流群-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## 赞助支持

如果本项目对你开展索尼相机固件逆向或插件开发研究有所帮助，欢迎通过微信或支付宝扫码赞助支持——**希望多多赞助 token 费用**，用于持续推进 AI 辅助逆向分析、工程开发与设备测试开销：

| 微信支付 (WeChat Pay) | 支付宝 (Alipay) |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="微信赞助"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="支付宝赞助"> |

也可以直接赞助 **AI 订阅（ChatGPT / Gemini）兑换码或礼品卡**（兑换码、激活链接或礼品卡可直接发送至下方收货邮箱）：

- **收货邮箱**：📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

---

## 🙏 致谢开源项目

本项目的实现离不开以下优秀开源项目的技术启发与参考：

| 项目 | 开源协议 | 贡献与参考内容 |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | 索尼快门音频编码、示例 WAV 音效、白平衡优化（AWB 优先级）及电影色彩管线与滤镜实现研究参考 |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | ZV-E10 屏幕叠加层绘制与按键触控框架基础 |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | 一代 ZV-E10 原生 5GHz Wi-Fi 频段与信道解锁参考 |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | ZV-E10 原厂主菜单与 Fn 菜单全界面触控 (`MTF2`)、超采 / 10-bit 4:2:2 与高码率 (`HdComp0` / `Cine422` / `BitrateBoost` → `zvp_hires.h/.c`) 及 Mode 10 全幅合并采样 (`OpenGate32` → `zvp_opengate.h/.c`) 逆向研究与补丁参考 |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | ZV-E10 USB 调试、文件推送与重启通道（内置为 `third_party/camtool` 子模块） |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | Sony USB MSC/Senser 握手与服务认证底层库（内置为 `third_party/pmca` 子模块） |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | 驱动相机屏幕悬浮菜单的轻量级图形界面库 |

---

<div align="center">
本项目原创代码与文档基于 <a href="LICENSE">GNU GPLv3</a> 开源 · 引用的第三方组件遵循 <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> 与各自开源协议
</div>
