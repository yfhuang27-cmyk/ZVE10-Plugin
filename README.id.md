# ZVE10-Plugin (Bahasa Indonesia)

**Plugin kamera ringan yang membuka berbagai fitur tambahan untuk Sony ZV-E10 generasi pertama (`ILCE-ZV-E10`)**

Tanpa merusak sistem bawaan · Menu transparan minimalis · Bisa kembali ke bawaan kapan saja

[English](README.en.md) · [简体中文](README.md) · [繁體中文](README.zh-TW.md) · [Tiếng Việt](README.vi.md) · [日本語](README.ja.md) · [ภาษาไทย](README.th.md) · **Bahasa Indonesia**

---

## ✨ Fitur

> [!NOTE]
> Hanya untuk **Sony ZV-E10 generasi pertama (`ILCE-ZV-E10`)** (terverifikasi di firmware `2.02 / 2.03`; ZV-E10 II tidak didukung). Semua fitur bertanda ✅ sudah diuji di perangkat asli.

| Kategori | Fitur | Status | Ringkasan |
| :---: | :--- | :---: | :--- |
| **Overlay** | **Laci Filter (Geser Kiri)** | ✅ | Paket film bawaan ganda: V3 (70 look, termasuk VLog 11 & NC+/VLV+/AST+) dan V1Fuji (11 look Fuji), 9 kontrol langsung, impor panas `.zplook` dari SD & [ZVP-Share Hub](https://nolan2628.github.io/ZVP-Share/) |
| **Layar** | **Panduan Pose Potret** | ✅ | Overlay garis bersih tanpa bilah melayang (tengah 16:9, sentuh/rana tembus penuh), sub-halaman C1 dengan paket `.zppose`, galeri `2×3`, 5 sudut, cermin, rotasi gravitasi otomatis, ganti pose via tuas W/T & pudar 15% saat atur parameter |
| **Layar** | **Kalibrasi LCD / Masker Rasio** | ✅ | Kalibrasi layar LCD belakang saja (tidak mengubah file foto/video); 12 preset rasio & garis sepertiga |
| **Layar** | **LUT Monitor / Palet Warna / Kotak AF** | ✅ | Konversi LUT Log/HLG, tahan `Fn` untuk palet warna/WB 2D langsung ke hasil, dan kotak fokus saat putar ulang foto tunggal |
| **Foto** | **4.9K Oversampling & OpenGate 3:2** | ✅ | 4.9K oversampling (1080p `8/10-bit 4:2:2`, 4K 150M) & **3:2 OpenGate** (desqueeze LCD, rasio dua lapis, sekering `10s`), RAM saja (`10-bit` berisi 8-bit) |
| **Foto** | **Rekam RAW Eksternal (HD / 3:2 · USB)** | ✅ | HD & 3:2 `cRAW` / `RAW` 12-bit tanpa kompresi (`30fps` tanpa drop), khusus USB PC Remote (tanpa SD); `ZVP-Tool.exe` sinkron dua arah & ekspor CinemaDNG + `.WAV` (`SSD`/`4.9K 30` WIP) |
| **Foto** | **Rana Aman (Safety Shutter)** | ✅ | Batas bawah kecepatan rana foto otomatis berdasarkan panjang fokal ekuivalen (terisolasi dari mode video) |
| **Foto** | **Percantik Potret (Beauty)** | ✅ | Sakelar terpisah untuk preset kulit halus FC pra-jepret & retouch otomatis pasca-jepret; slider & workbench dengan output JPEG perangkat keras ke `ZVP/BEAUTY/` (tanpa menimpa file asli) |
| **Foto** | **Kunci Rekam (AWB/AE)** | ✅ | 4 mode (`Mati / AWB / AE / AWB+AE`), otomatis mengunci saat rekam & melepas saat berhenti, indikator `AWB-L` kanan atas & kunci manual lewat tuas zoom |
| **Alat** | **Bracket Fokus / Film & Eksposur Ganda** | ✅ | Bracket fokus otomatis, bracket simulasi film 2/3 foto, dan eksposur ganda di kamera dengan pratinjau bayangan & galeri hasil |
| **Alat** | **Foto Live (Motion Photo)** | ✅ | Berhenti otomatis di `1.5s / 2.0s / 3.0s / 5.0s` dan beralih ke HD bawaan untuk mengemas Motion Photo ke `ZVP/LIVE/`; video asli tetap disimpan agar bisa ditonton, lengkap dengan pratinjau sampul statis |
| **Alat** | **Suara Rana & Berbagi File Nirkabel** | ✅ | Kiri: suara bawaan + impor `.WAV`; Kanan: berbagi nirkabel (album HTTP `Semua/JPG/ARW/MP4`, thumbnail MP4 dari `THMBNL` asli, browser akar SD, **read-ahead asinkron buffer ganda** HTTP/FTP, FTP & 5GHz AP/STA) |
| **Kontrol** | **Dial Mode Virtual / Tuas / Lewati S&Q / Sentuh** | ✅ | 25 aksi tuas zoom (termasuk Kunci AWB), Dial Mode Virtual (P/A/S/M & PP), lewati mode S&Q, toggle geser tepi, dan sentuh penuh menu MENU/Fn/Playback asli |
| **Sistem** | **Putar 180° / 5GHz Wi-Fi / Suhu / Reset Aman** | ✅ | Rotasi layar selfie otomatis 180°, Wi-Fi 5GHz (CN) aktif saat dibutuhkan, info suhu penuh, dan Reset Aman 2x ketuk |

---

## 🚀 Mulai Cepat

### Cara 1: Instalasi Terpandu AI Agent (Disarankan)
Hubungkan ZV-E10 via USB (**Mass Storage**) dan minta asisten AI Anda (Antigravity / Claude Code / Cursor) mengikuti:
- **Aturan & routing**: [`AGENTS.md`](AGENTS.md)
- **Skill instalasi**: [`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

Unduh biner resmi **`full`** atau **`lite`** bahasa Indonesia (`libzve10plugin-full-id.so` / `libzve10plugin-lite-id.so`) dari **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)**. Untuk pilihan modul kustom, **Fork repositori ini** dan bangun di cloud lewat **Actions -> Custom Plugin Build**.

### Cara 2: Instalasi USB Manual & Build dari Sumber
- **Pengguna Windows pertama kali**: Unduh [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) dan pasang driver **`libusbK`** untuk Mass Storage (`054C:0D95`) serta Service Mode (`054C:0336`). Pesan **"Check the connected device"** di layar kamera adalah normal — **jangan cabut kabel USB**.
- Build bahasa Indonesia di Linux / WSL2 (menggunakan ulang font ASCII `en` tanpa tambahan ukuran):
  ```bash
  cmake -S . -B build-arm-id -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_ID=ON
  cmake --build build-arm-id -j
  ```
- Panduan lengkap perintah CLI & uninstall: **[Developer Guide (English)](docs/developer-guide.en.md)** · [中文](docs/developer-guide.md).

### Cara 3: Instalasi Android (Eksperimental)
- Membutuhkan akses **Shizuku** atau **Root**.
- Metode ini bersifat eksperimental. Lihat panduan dan catatan di **[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)**.

### Keamanan & Pemulihan Instan
1. **Tanpa kartu SD = Bawaan 100%**: Menyalakan kamera tanpa kartu SD menjaga sistem tetap asli.
2. **Sakelar Kartu SD (`ZVP_OFF` / `ZVP_UNINSTALL`)**: Buat file kosong `ZVP_OFF` di root SD untuk menonaktifkan sementara, atau `ZVP_UNINSTALL` untuk mencopot pemasangan sepenuhnya tanpa PC.
3. **Reset Aman di Kamera**: Ketuk **Sistem -> Reset Aman** dua kali dalam 3 detik untuk mengembalikan semua pengaturan.

> [!CAUTION]
> **Penafian**: Plugin eksperimental tidak resmi khusus Sony ZV-E10 Gen 1 (`ILCE-ZV-E10`). Cadangkan pengaturan sebelum digunakan; risiko ditanggung pengguna.

---

## 🎮 Kontrol Cepat

| Aksi / Tombol | Fungsi | Catatan |
| :--- | :--- | :--- |
| **Tekan `C1`** | Buka / tutup menu utama | Bisa diubah ke Tahan >=500ms di **Kontrol** |
| **Geser kanan dari tepi kiri** | Buka **Laci Filter** | Tidak memutus rana; dapat diaktifkan/nonaktifkan di **Kontrol** |
| **Geser kiri dari tepi kanan** | Toggle **Panduan Pose** | Tampilan bersih 16:9; tuas W/T mengganti pose saat aktif |
| **Tahan `Fn` (>=500ms)** | Toggle **Palet Warna / WB 2D** | Langsung tersimpan ke foto; dapat diatur di **Kontrol** |
| **Tuas Zoom / Tahan Tengah** | **Dial Mode Virtual** & 25 aksi | Dapat diatur terpisah untuk W / T di **Kontrol** |

---

## 📚 Dokumentasi

- **[Panduan Pengguna (English)](docs/user-guide.en.md)** · [中文](docs/user-guide.md)
- **[Panduan Pengembang (English)](docs/developer-guide.en.md)** · [中文](docs/developer-guide.md)
- **[DESIGN.md](DESIGN.md)** · **[Virtual Mode Dial](docs/virtual-mode-dial.md)** · **[USB ExtRec Architecture](docs/zve10_usb_rec_architecture.md)**

---

## 🤝 Komunitas

Gabung ke komunitas Discord untuk diskusi, masukan, atau laporan kendala: [Discord](https://discord.gg/wdF3y3xCYR)

---

## Sponsor

Jika proyek ini membantu riset reverse engineering firmware kamera Sony atau pengembangan plugin Anda, dukungan melalui WeChat Pay, Alipay, atau AI Token sangat kami harapkan:

| WeChat Pay | Alipay |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="WeChat Sponsor"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="Alipay Sponsor"> |

Anda juga dapat langsung mensponsori **kode penukaran (redemption code) atau kartu hadiah (gift card) AI Subscription (ChatGPT / Gemini)** (kirim kode, tautan aktivasi, atau kartu hadiah ke email di bawah ini):

- **Email Penerima**: 📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

Kode asli & dokumentasi berlisensi [GNU GPLv3](LICENSE) · Komponen pihak ketiga mengikuti [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
