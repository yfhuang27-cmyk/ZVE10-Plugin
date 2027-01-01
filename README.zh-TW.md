<div align="center">

# ZVE10-Plugin

**讓第一代 Sony ZV-E10（`ILCE-ZV-E10`）解鎖更多實用功能的輕量化相機外掛**

無需破壞原廠系統 · 極簡半透明懸浮選單 · 隨時一鍵還原

<p>
  <img src="https://img.shields.io/badge/适用机型-Sony%20ZV--E10%20(一代)-black?style=flat-square" height="20" alt="適用機型">
  <a href="LICENSE"><img src="https://img.shields.io/badge/开源协议-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-滤镜与姿势市场-2563eb?style=flat-square" height="20" alt="ZVP-Share 濾鏡與姿勢市場"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-交流群-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#贊助支援"><img src="https://img.shields.io/badge/赞助-Token%20支持-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="贊助支援"></a>
</p>

[English](README.en.md) · [简体中文](README.md) · **繁體中文** · [Tiếng Việt](README.vi.md) · [日本語](README.ja.md) · [ภาษาไทย](README.th.md) · [Bahasa Indonesia](README.id.md)

[功能一覽](#-功能一覽) · [快速開始](#-快速開始) · [常用快捷操作](#-常用快捷操作) · [文件與創作指南](#-檔案與創作指南) · [ZVP-Share 濾鏡與姿勢市場](https://nolan2628.github.io/ZVP-Share/) · [社群交流](#-社群交流) · [贊助支援](#贊助支援)

</div>

---

## ✨ 功能一覽

> [!NOTE]
> 僅適用於第一代 **Sony ZV-E10（`ILCE-ZV-E10`）**（韌體 `2.02 / 2.03` 已驗證，不支援 ZV-E10 II）。以下標 ✅ 功能均已在真機實測穩定。

| 分類 | 核心功能 | 狀態 | 一句話說明 |
| :---: | :--- | :---: | :--- |
| **浮層** | **左滑濾鏡抽屜** | ✅ | 免卡內建 V3（70 款，含 VLog 11 款與 NC+/VLV+/AST+）與 V1Fuji（11 款富士）兩套濾鏡、9 項實時微調與 SD 卡 `.zplook` 熱匯入，搭配 [ZVP-Share 濾鏡市場](https://nolan2628.github.io/ZVP-Share/) 試色打包 |
| **顯示** | **人像姿勢線稿引導** | ✅ | 零浮窗純淨取景疊加（16:9 居中避讓底欄，全程透傳快門與觸控對焦）；C1 獨立設定子頁選 `.zppose` 包、`2×3` 相簿、5 視角、映象與「開始拍攝」；支援重力感應自動旋屏、啟用態 W/T 撥杆盲切（1.2s 頂部膠囊提示）與調參自動淡出至 15%（半按 S1 即時恢復），搭配 [ZVP-Share 姿勢市場](https://nolan2628.github.io/ZVP-Share/) |
| **顯示** | **螢幕校色 / 構圖遮罩** | ✅ | 僅改善機背 LCD 觀感（不影響原片）的透明實時校色工作臺；12 檔畫幅遮罩與三分輔助線 |
| **顯示** | **監看還原 / 偽色 / 調色盤 / 對焦框** | ✅ | Log/HLG 監看還原與僅監看偽色曝光輔助（閾值支援 SD 卡 `ZVP/CONFIG/FC.TXT`）、長按 `Fn` 二維調色盤直出成片、單張照片重播自動顯示合焦框 |
| **影像** | **4.9K 超採 & OpenGate 3:2** | ✅ | 解鎖 4.9K 超採（1080p `8/10bit 422`、4K 150M）與 **3:2 OpenGate** 全片門錄製（LCD 反擠壓、雙層 3:2 比例、`10s` 熔斷），純記憶體不寫快閃記憶體（`10-bit` 為 10-bit 容器存 8-bit 內容） |
| **影像** | **RAW 外錄（HD / 3:2 · USB）** | ✅ | 支援 HD 與 3:2 全片門 `cRAW` / 無壓真 12-bit `RAW`（`30fps` 零掉幀），僅限 USB 遙控外錄（禁用 SD 卡）；配套 `ZVP-Tool.exe` 雙向同步並解包 CinemaDNG + `.WAV`（`SSD`/`4.9K 30` 暫未開放） |
| **影像** | **自訂安全快門** | ✅ | 按實時等效焦距自動維持拍照最低安全快門下限（自動隔離影片模式） |
| **影像** | **人像美顏** | ✅ | 拍前 FC 美膚預設與拍後自動修圖雙獨立開關；內建滑桿調參與修圖工作臺，硬體 JPEG 直通輸出至 `ZVP/BEAUTY/`，不覆蓋原圖 |
| **影像** | **錄影自動鎖定 (AWB/AE)** | ✅ | 4 檔開關（`关 / AWB / AE / AWB+AE`），開錄自動鎖定白平衡與曝光、停錄自動釋放，配右上角 `AWB-L` 指示與變焦撥杆手動切換 AWB 鎖定（純原廠模型介面，零寫快閃記憶體與 NVRAM） |
| **工具** | **對焦包圍 / 膠片包圍 / 雙重曝光** | ✅ | 多步進自動對焦包圍、2/3 張多濾鏡膠片模擬包圍、機內雙重曝光（半透鬼影預覽、EXIF 保留與成片放大預覽） |
| **工具** | **實況照片 (Live Photo)** | ✅ | 設 `1.5s / 2.0s / 3.0s / 5.0s` 自動停錄並切原廠 HD 規格，封裝 Motion Photo 至 `ZVP/LIVE/`；保留原影片可機內觀看，並支援靜態封面預覽 |
| **工具** | **自訂快門音 & 無線檔案共享** | ✅ | 左側內建音效 + SD 卡 `.WAV` 匯入與左上角浮窗；右側無線檔案共享（HTTP 掃碼相簿支援 `全部/JPG/ARW/MP4`、索尼原廠 `THMBNL` 影片封面縮圖、**SD 卡根目錄瀏覽器**與獨立全選隔離，HTTP/FTP 新增**雙緩衝非同步預讀**，另支援 FTP 邊拍邊推與 5GHz AP/STA） |
| **操控** | **虛擬模式撥盤 / 撥杆 / 跳 S&Q / 全觸控** | ✅ | 變焦撥杆 25 項自訂（含手動 AWB 鎖定）、虛擬模式撥盤直切 P/A/S/M 與 PP、**模式鍵跳過 S&Q（拍照↔錄影直切不中斷 Timecode）**、左右邊緣手勢開關、原廠 MENU/Fn/重播全觸控 |
| **系統** | **翻轉自適應 / 5GHz Wi-Fi / 溫度浮窗 / 復位** | ✅ | 180° 自拍屏自動轉向、中國區 5GHz Wi-Fi **按需啟用**（開啟僅待命零寫 NVRAM，啟用/呼叫 Wi-Fi 時自動啟動）、通欄溫度浮窗、雙擊一鍵安全復位 |
| — | **超級連拍** | 🚧 | 路線圖規劃開發中 |
| — | **[新UI](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | 正在開發，支援 Creator App |

---

## 🚀 快速開始

### 方式一：AI Agent 引導安裝（推薦）
不會命令列也沒關係——接好相機 USB（設為 **大容量儲存**），讓你的 AI 程式設計助手（Antigravity / Claude Code / Cursor 等）閱讀本倉庫的：
- **全域性守則與路由**：[`AGENTS.md`](AGENTS.md)
- **安裝與排錯 Skill**：[`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

Agent 會按你的語言從 **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** 自動獲取 **完整版（`full`）** 或 **精簡版（`lite`）** 多語言預編譯包（支援簡體中文 / 繁體中文 / English / Tiếng Việt / 日本語 / ภาษาไทย / Bahasa Indonesia；如需**自選功能模組**，請先 **Fork 本倉庫**，在自己倉庫的 **Actions -> Custom Plugin Build** 雲端勾選構建，**強制約束禁止普通使用者本地編譯，本地編譯僅限開發者**），並嚴格序列完成校驗、體檢、推機、啟用與日誌驗收。

### 方式二：手動 USB 安裝與自行編譯
- **Windows 首次連機須知**：下載 [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) 為大容量儲存（`054C:0D95`）與服務模式（`054C:0336`）安裝 **`libusbK`** 驅動；通訊時相機彈出 **「請檢查所連線的裝置」** 屬正常現象，**切勿拔線**。
- 完整安裝命令、解除安裝步驟、主機單測與多語言交叉編譯請見 **[安裝與開發者說明](docs/developer-guide.md)**。

### 方式三：Android 端安裝（實驗性）
- 需 **Shizuku** 或 **Root** 許可權。
- 該方式為實驗性方案，具體步驟與注意事項請參考專案：**[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)**。

### 安全與回退保障
1. **拔卡即停**：未插 SD 卡開機時外掛保持休眠，100% 原廠啟動。
2. **SD 卡開關（`ZVP_OFF` / `ZVP_UNINSTALL`）**：根目錄建空檔案 `ZVP_OFF` 臨時停用；建 `ZVP_UNINSTALL` 開機一次即可無電腦徹底解除安裝並還原原廠鍵值。
3. **機內安全復位**：在 **「系統 -> 安全復位」** 3 秒內連點兩次，全部設定一鍵回滾原廠預設。

> [!CAUTION]
> **免責宣告**：本外掛為非官方實驗專案，僅支援第一代 Sony ZV-E10（`ILCE-ZV-E10`）。使用前請妥善備份設定，使用風險由使用者自行承擔。

---

## 🎮 常用快捷操作

| 操作方式 | 對應功能 | 備註 |
| :--- | :--- | :--- |
| **按 `C1` 鍵** | 開啟 / 關閉外掛主選單 | 可在「操控」改為長按 ≥500ms 防誤觸 |
| **左邊緣向右滑** | 撥出 **濾鏡抽屜** | 不中斷快門；「操控」頁可獨立開關 |
| **右邊緣向左滑** | 開啟 / 關閉 **姿勢線稿** | 零浮窗純淨取景，16:9 居中避讓底欄；啟用態 W/T 撥杆臨時切姿；「操控」頁可獨立開關 |
| **長按 `Fn` 鍵** | 撥出 **二維調色盤 / WB 偏移** | 實時直出成片；「操控」頁可關閉 |
| **變焦撥杆 / 長按中央鍵** | 撥出 **虛擬模式撥盤** 等 25 項功能 | 在「操控」頁自由配置 W / T 兩端（含手動 AWB 鎖定） |

---

## 📚 檔案與創作指南

| 你想做什麼 | 對應檔案 / Agent Skill |
| :--- | :--- |
| 檢視各項功能的完整玩法、SD 卡目錄與引數說明 | **[使用指南（中文）](docs/user-guide.md)** · [English](docs/user-guide.en.md) |
| 手動命令列推機、解除安裝、從原始碼交叉編譯與目錄結構 | **[安裝與開發者說明（中文）](docs/developer-guide.md)** · [English](docs/developer-guide.en.md) |
| 用 `.cube` / `.xmp` / `.dcp` 或參考圖訓練自訂濾鏡並打 `.zplook` 包 | **[濾鏡訓練 Skill](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share 濾鏡市場](https://nolan2628.github.io/ZVP-Share/) |
| 用 AI 生圖、真實照片重繪或本地抽線製作 5 視角 `.zppose` 姿勢包 | **[姿勢製作與打包 Skill](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share 姿勢市場](https://nolan2628.github.io/ZVP-Share/) |
| 瞭解虛擬模式撥盤、色彩管線逆向、USB RAW 外錄架構或 640×480 UI 規範 | [虛擬模式撥盤](docs/virtual-mode-dial.md) · [色彩管道對映](docs/zve10_color_pipeline_map.md) · [USB 外錄架構](docs/zve10_usb_rec_architecture.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 社群交流

歡迎加入 Discord 社群交流使用體驗、反饋問題或討論新功能想法：

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-加入交流群-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## 贊助支援

如果本專案對你開展索尼相機韌體逆向或外掛開發研究有所幫助，歡迎透過微信或支付寶掃碼贊助支援——**希望多多贊助 token 費用**，用於持續推進 AI 輔助逆向分析、工程開發與裝置測試開銷：

| 微信支付 (WeChat Pay) | 支付寶 (Alipay) |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="微信贊助"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="支付寶贊助"> |

也可以直接贊助 **AI 訂閱（ChatGPT / Gemini）兌換碼或禮品卡**（兌換碼、啟用連結或禮品卡可直接發送至下方郵箱）：

- **收件郵箱**：📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

---

## 🙏 致謝開源專案

本專案的實現離不開以下優秀開源專案的技術啟發與參考：

| 專案 | 開源協議 | 貢獻與參考內容 |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | 索尼快門音訊編碼、示例 WAV 音效、白平衡最佳化（AWB 優先順序）及電影色彩管線與濾鏡實現研究參考 |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | ZV-E10 螢幕疊加層繪製與按鍵觸控框架基礎 |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | 一代 ZV-E10 原生 5GHz Wi-Fi 頻段與通道解鎖參考 |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | ZV-E10 原廠主選單與 Fn 選單全介面觸控 (`MTF2`)、超採 / 10-bit 4:2:2 與高位元速率 (`HdComp0` / `Cine422` / `BitrateBoost` → `zvp_hires.h/.c`) 及 Mode 10 全幅合併取樣 (`OpenGate32` → `zvp_opengate.h/.c`) 逆向研究與補丁參考 |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | ZV-E10 USB 除錯、檔案推送與重啟通道（內建為 `third_party/camtool` 子模組） |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | Sony USB MSC/Senser 握手與服務認證底層庫（內建為 `third_party/pmca` 子模組） |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | 驅動相機螢幕懸浮選單的輕量級圖形介面庫 |

---

<div align="center">
本專案原創程式碼與檔案基於 <a href="LICENSE">GNU GPLv3</a> 開源 · 引用的第三方元件遵循 <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> 與各自開源協議
</div>
