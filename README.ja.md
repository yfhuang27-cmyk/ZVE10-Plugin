<div align="center">

# ZVE10-Plugin

**初代 Sony ZV-E10（`ILCE-ZV-E10`）の隠れた実用機能を引き出す軽量カメラプラグイン**

純正システム非破壊 · ミニマルな半透明オーバーレイメニュー · いつでも安全に原状復帰

<p>
  <img src="https://img.shields.io/badge/Camera-Sony%20ZV--E10%20(Gen%201)-black?style=flat-square" height="20" alt="対応機種">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-Looks%20%26%20Poses%20Hub-2563eb?style=flat-square" height="20" alt="ZVP-Share フィルタ＆ポーズ市場"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Community-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#スポンサー支援"><img src="https://img.shields.io/badge/Sponsor-Token%20Support-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="スポンサー支援"></a>
</p>

[English](README.en.md) · [简体中文](README.md) · [繁體中文](README.zh-TW.md) · [Tiếng Việt](README.vi.md) · **日本語** · [ภาษาไทย](README.th.md) · [Bahasa Indonesia](README.id.md)

[機能一覧](#-機能一覧) · [クイックスタート](#-クイックスタート) · [よく使う操作](#-よく使う操作) · [ドキュメントと作成ガイド](#-ドキュメントと作成ガイド) · [ZVP-Share フィルタ＆ポーズ市場](https://nolan2628.github.io/ZVP-Share/) · [コミュニティ](#-コミュニティ) · [スポンサー支援](#スポンサー支援)

</div>

---

## ✨ 機能一覧

> [!NOTE]
> **初代 Sony ZV-E10（`ILCE-ZV-E10`）専用**です（ファームウェア `2.02 / 2.03` で実機検証済み。ZV-E10 II には非対応）。以下の ✅ 機能はすべて実機で安定動作を確認しています。

| 分類 | 主な機能 | 状態 | 概要 |
| :---: | :--- | :---: | :--- |
| **オーバーレイ** | **左スワイプ・フィルタドロワー** | ✅ | SD不要の内蔵フィルタパック（V3 70種・VLog 11種／NC+・VLV+・AST+ を含む、V1Fuji 11種の2系統）、9軸リアルタイム微調整、SDカード `.zplook` ホットインポート、[ZVP-Share フィルタ市場](https://nolan2628.github.io/ZVP-Share/) 連携 |
| **表示** | **ポーズガイド（線画オーバーレイ）** | ✅ | 浮遊バー無しのクリーンなライブビュー表示（下部バー回避 16:9 中央、シャッター/タッチ完全透過）。C1 専用設定画面で `.zppose`、`2×3` 一覧、5視点、反転、「撮影開始」を設定可。重力自動回転、表示中の W/T ズームレバー一時切替（1.2秒上部ピル通知）、設定変更時の 15% 自動薄表示（S1半押し即復帰）対応。[ZVP-Share ポーズ市場](https://nolan2628.github.io/ZVP-Share/) 連携 |
| **表示** | **液晶キャリブ / アスペクト枠** | ✅ | 背面液晶の見え方のみを改善する透過リアルタイム色調整（記録ファイルへ影響なし）。12種のアスペクト比マスク＆三分割ガイド |
| **表示** | **モニタLUT / カラーパッド / 再生AF枠** | ✅ | Log/HLG モニタLUT還元、`Fn` 長押しで撮って出しに反映する2次元カラー/WBパッド、単写再生時の合焦点AF枠表示 |
| **画質** | **4.9K超解像 & OpenGate 3:2** | ✅ | 4.9K超解像（1080p `8/10bit 4:2:2`、4K 150M）と **3:2 OpenGate**（液晶デスクイーズ・二層3:2・`10s`試用保護）。RAMのみ（`10-bit`は8-bit内容を格納） |
| **画質** | **RAW外部収録（HD / 3:2 · USB）** | ✅ | HD・3:2全画素 `cRAW` / 非圧縮12-bit `RAW`（`30fps`ドロップゼロ）、USB PCリモート専用（SD禁止）。`ZVP-Tool.exe`で双方向同期＆CinemaDNG + `.WAV`展開（`SSD`/`4.9K 30`未対応） |
| **画質** | **安全シャッター速度** | ✅ | リアルタイム換算焦点距離に応じて静止画の下限シャッター速度を自動維持（動画モードとは自動分離） |
| **画質** | **美顔（ポートレート補正）** | ✅ | 撮影前 FC 美肌プリセットと撮影後自動レタッチを独立ON/OFF。スライダー調整・編集画面を備え、ハードウェアJPEGで `ZVP/BEAUTY/` に別保存（元画像保持） |
| **画質** | **録画ロック (AWB / AE)** | ✅ | 4モード（`切 / AWB / AE / AWB+AE`）で録画中のAWB・AEを自動固定＆停止時自動解除。右上の `AWB-L` 表示とズームレバー手動AWBロック対応（純正モデルAPI使用・NVRAM非書込） |
| **ツール** | **フォーカス / フィルム連写・多重露光** | ✅ | 自動ステップ・フォーカスブラケット、2/3枚フィルムシミュレーションブラケット、半透明ガイド付きカメラ内多重露光（EXIF保持・拡大プレビュー） |
| **ツール** | **ライブ写真 (Live Photo)** | ✅ | `1.5s / 2.0s / 3.0s / 5.0s` で自動停止＆純正HDへ切替えて Motion Photo を `ZVP/LIVE/` に生成。元動画は保持し再生可、静止画カバープレビュー対応 |
| **ツール** | **カスタムシャッター音 & ワイヤレス共有** | ✅ | 左: 内蔵音源 + SD `.WAV` インポート＆左上ミニ切替；右: ワイヤレス共有（`全部/JPG/ARW/MP4`・純正 `THMBNL` MP4サムネイル・**SDルートブラウザ**・選択状態分離、HTTP/FTP **ダブルバッファ非同期先読み**、FTP自動送信・5GHz AP/STA対応） |
| **操作** | **仮想モードダイヤル / レバー / S&Qスキップ / 全タッチ** | ✅ | ズームレバー25機能割当（手動AWBロック含む）、仮想モードダイヤル（P/A/S/M・PP直切替）、**モード切替でS&Qスキップ（タイムコードを途切れさせず静止画↔動画直切替）**、左右端スワイプ設定、純正MENU/Fn/再生の全タッチ操作 |
| **システム** | **180°反転追従 / 5GHz Wi-Fi / 温度表示 / 安全リセット** | ✅ | 自撮り180°反転自動追従、中国向け5GHz Wi-Fi **オンデマンド有効化**（待機中はNVRAM非書込、Wi-Fi起動時に自動適用）、全幅温度表示、2回タップ安全リセット |
| — | **スーパー連写** | 🚧 | ロードマップにて開発計画中 |
| — | **[新UI](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | 開発中（Creator App 対応予定） |

---

## 🚀 クイックスタート

### 方法 1：AI Agent ガイドインストール（推奨）
コマンドラインが苦手でも問題ありません。カメラを USB（**マスストレージ**モード）で PC に接続し、お使いの AI アシスタント（Antigravity / Claude Code / Cursor など）に以下の2ファイルを読ませてください：
- **全体ルールとルーティング**：[`AGENTS.md`](AGENTS.md)
- **インストール＆トラブルシュート Skill**：[`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

Agent が **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** から **フル版（`full`）** または **ライト版（`lite`）** の日本語ビルド（`libzve10plugin-full-ja.so` / `libzve10plugin-lite-ja.so`、7言語 `zh / tw / en / vi / ja / th / id` 対応。**機能を選んでカスタマイズする場合は本リポジトリを Fork し、ご自身の Actions -> Custom Plugin Build でクラウドビルド**してください。**一般ユーザーのローカルビルドは厳禁・開発者限定**）を自動取得し、SHA256・ABI検証、機体チェック、転送、有効化、ログ確認まで順に安全実行します。

### 方法 2：手動 USB インストール＆ソースからビルド
- **Windows 初回接続の注意**：[`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) を入手し、マスストレージ（`054C:0D95`）と Sony サービスモード（`054C:0336`）の両方に **`libusbK`** ドライバをインストールしてください。通信中にカメラ画面へ **「接続された機器を確認してください」** と表示されても正常動作のため、**絶対にケーブルを抜かないでください**。
- Linux / WSL2 で日本語版を直接クロスコンパイルする場合：
  ```bash
  cmake -S . -B build-arm-ja -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_JA=ON
  cmake --build build-arm-ja -j
  ```
- 完全な USB 導入手順、アンインストール方法、ホスト単体テスト、カスタムビルドの詳細は **[インストール＆開発者ガイド（英語）](docs/developer-guide.en.md)** / **[中国語](docs/developer-guide.md)** をご覧ください。

### 方法 3：Android インストール（実験的）
- **Shizuku** または **Root** 権限が必要です。
- 実験的な導入方法のため、手順と注意事項は **[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)** を参照してください。

### 安全設計と即時原状復帰
1. **SDカードを抜けば完全純正起動**：SDカード未挿入で起動するとプラグインは休止し、100% 純正状態で動作します。
2. **SDカードスイッチ（`ZVP_OFF` / `ZVP_UNINSTALL`）**：SDルートに空ファイル `ZVP_OFF` を置くと一時無効化、`ZVP_UNINSTALL` を置いて1回起動すると PC 不要で完全アンインストール＆NVRAM復元できます。
3. **カメラ内安全リセット**：**「システム -> 安全リセット」** を3秒以内に2回タップするだけで全設定を出荷時へ戻せます。

> [!CAUTION]
> **免責事項**：本プラグインは初代 Sony ZV-E10（`ILCE-ZV-E10`）専用の非公式実験プロジェクトです。使用前に設定をバックアップのうえ、すべて自己責任でご利用ください。

---

## 🎮 よく使う操作

| 操作 | 機能 | 備考 |
| :--- | :--- | :--- |
| **`C1` ボタン押し** | プラグイン主メニュー開閉 | 「操作」タブで誤操作防止の `>=500ms` 長押しへ変更可能 |
| **左端から右へスワイプ** | **フィルタドロワー** を開く | シャッターを妨げません。「操作」タブで個別オン/オフ可 |
| **右端から左へスワイプ** | **ポーズガイド** 表示切替 | クリーンな 16:9 中央表示。表示中は W/T レバーで一時切替。「操作」タブで個別オン/オフ可 |
| **`Fn` ボタン長押し (`>=500ms`)** | **カラーパッド / WBシフト** | 撮って出しにリアルタイム反映。「操作」タブで無効化可 |
| **ズームレバー / 中央長押し** | **仮想モードダイヤル** 等25機能 | 「操作」タブで W / T 両端を自由に割当可能（手動AWBロック含む） |

---

## 📚 ドキュメントと作成ガイド

| やりたいこと | ドキュメント / Agent Skill |
| :--- | :--- |
| 各機能の詳しい使い方・SDカード配置・仕様を確認する | **[ユーザーガイド（英語）](docs/user-guide.en.md)** · [中国語](docs/user-guide.md) |
| 手動USB導入・完全アンインストール・ビルド手順・構成を見る | **[開発者ガイド（英語）](docs/developer-guide.en.md)** · [中国語](docs/developer-guide.md) |
| `.cube` / `.xmp` / `.dcp` や参照写真から `.zplook` フィルタを作成する | **[フィルタ学習 Skill](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share フィルタ市場](https://nolan2628.github.io/ZVP-Share/) |
| AI生成・写真トレース・ローカル抽出で5視点 `.zppose` パックを作る | **[ポーズ作成＆パック Skill](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share ポーズ市場](https://nolan2628.github.io/ZVP-Share/) |
| 仮想モードダイヤル・カラーパイプライン解析・USB RAW外部収録アーキテクチャ・UI設計仕様を読む | [仮想モードダイヤル](docs/virtual-mode-dial.md) · [カラーパイプライン解析](docs/zve10_color_pipeline_map.md) · [USB外部収録設計](docs/zve10_usb_rec_architecture.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 コミュニティ

使用感の共有、不具合報告、機能アイデアの相談は Discord コミュニティへどうぞ：

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## スポンサー支援

本プロジェクトが Sony カメラのファームウェア解析やプラグイン開発の参考になりましたら、WeChat Pay / Alipay によるご支援を歓迎します（AI解析のトークン費用・検証機材維持に充当されます）：

| WeChat Pay | Alipay |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="WeChat Sponsor"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="Alipay Sponsor"> |

**AI サブスクリプション（ChatGPT / Gemini）の引換コードやギフトカード**による直接ご支援も可能です（コード、アクティベーションリンク、ギフトカードは以下のメールアドレスまでお送りください）：

- **受け取り用メール**：📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

---

## 🙏 謝辞（オープンソースプロジェクト）

本プロジェクトは以下のオープンソース研究・実装から多大な知見を得ています：

| プロジェクト | ライセンス | 参考・活用内容 |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | Sony シャッター音声エンコード、サンプル WAV、ホワイトバランス最適化（AWB 優先度）、カラーパイプラインとフィルタ実装参考 |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | ZV-E10 オーバーレイ描画およびキー・タッチ入力基盤 |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | 初代 ZV-E10 純正 5GHz Wi-Fi 帯域・チャネル解放の参考 |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | 純正 MENU/Fn タッチ操作（`MTF2`）、超解像 / 10bit 4:2:2 / 高ビットレート化（`HdComp0` / `Cine422` / `BitrateBoost`）、Mode 10 全幅ビニング（`OpenGate32`）の解析とパッチ参考 |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | ZV-E10 USB デバッグ・ファイル転送・再起動ツール（`third_party/camtool` サブモジュール） |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | Sony USB MSC/Senser 認証・通信ライブラリ（`third_party/pmca` サブモジュール） |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | オーバーレイメニューを駆動する軽量組み込み GUI ライブラリ |

---

<div align="center">
本リポジトリのオリジナルコードおよびドキュメントは <a href="LICENSE">GNU GPLv3</a> の下で公開されています · サードパーティ製コンポーネントは <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> および各ライセンスに従います
</div>
