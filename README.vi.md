<div align="center">

# ZVE10-Plugin

**Plugin gọn nhẹ mở khóa thêm nhiều tính năng hữu ích cho Sony ZV-E10 đời đầu (`ILCE-ZV-E10`)**

Không phá hủy hệ thống gốc · Menu nổi bán trong suốt tối giản · Khôi phục gốc tức thì

<p>
  <img src="https://img.shields.io/badge/Máy%20ảnh-Sony%20ZV--E10%20(Đời%201)-black?style=flat-square" height="20" alt="Máy ảnh hỗ trợ">
  <a href="LICENSE"><img src="https://img.shields.io/badge/Giấy%20phép-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-Chợ%20LUT%20%26%20Dáng%20mẫu-2563eb?style=flat-square" height="20" alt="ZVP-Share Hub"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Cộng%20đồng-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#tài-trợ"><img src="https://img.shields.io/badge/Tài%20trợ-Hỗ%20trợ%20Token-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="Tài trợ"></a>
</p>

[English](README.en.md) · [简体中文](README.md) · [繁體中文](README.zh-TW.md) · **Tiếng Việt** · [日本語](README.ja.md) · [ภาษาไทย](README.th.md) · [Bahasa Indonesia](README.id.md)

[Tính năng](#-tính-năng) · [Bắt đầu nhanh](#-bắt-đầu-nhanh) · [Thao tác nhanh](#-thao-tác-nhanh) · [Tài liệu & Hướng dẫn](#-tài-liệu--hướng-dẫn) · [ZVP-Share Hub](https://nolan2628.github.io/ZVP-Share/) · [Cộng đồng](#-cộng-đồng) · [Tài trợ](#tài-trợ)

</div>

---

## ✨ Tính năng

> [!NOTE]
> Chỉ dành cho **Sony ZV-E10 đời đầu (`ILCE-ZV-E10`)** (đã xác minh trên FW `2.02 / 2.03`; không hỗ trợ ZV-E10 II). Các mục ✅ đều đã kiểm chứng thực tế trên máy.

| Nhóm | Tính năng | Trạng thái | Tóm tắt |
| :---: | :--- | :---: | :--- |
| **Lớp phủ** | **Ngăn kéo Bộ lọc vuốt cạnh trái** | ✅ | Tích hợp sẵn 2 gói: V3 (70 mẫu, gồm VLog 11 & NC+/VLV+/AST+) và V1Fuji (11 mẫu Fuji), 9 thanh tinh chỉnh trực tiếp, nhập nóng `.zplook` từ thẻ SD và [ZVP-Share Hub](https://nolan2628.github.io/ZVP-Share/) |
| **Hiển thị** | **Hướng dẫn dáng chụp chân dung** | ✅ | Lớp phủ nét vẽ sạch không thanh nổi trên màn hình ngắm (căn giữa 16:9 tránh thanh dưới, xuyên suốt nút chụp & chạm lấy nét); trang cài đặt C1 chọn gói `.zppose`, lưới `2×3`, 5 góc chụp, lật gương & nút Bắt đầu; tự xoay theo trọng lực, đổi dáng tạm bằng cần W/T (thông báo đỉnh 1.2s), tự mờ 15% khi chỉnh thông số (rõ lại ngay khi nhấn nửa nút S1) cùng [ZVP-Share Poses](https://nolan2628.github.io/ZVP-Share/) |
| **Hiển thị** | **Cân chỉnh LCD / Khung tỷ lệ** | ✅ | Bàn cân chỉnh màu LCD trong suốt (không ảnh hưởng ảnh/video gốc); 12 khung tỷ lệ & lưới quy tắc 1/3 |
| **Hiển thị** | **LUT Xem / False Color / Bảng màu / Khung AF** | ✅ | Khôi phục LUT Xem Log/HLG, hỗ trợ phơi sáng False Color (tùy chỉnh ngưỡng qua `ZVP/CONFIG/FC.TXT`), nhấn giữ `Fn` mở bảng màu 2D ghi thẳng vào ảnh, hiển thị khung AF khi xem lại ảnh đơn |
| **Ảnh** | **Lấy mẫu 4.9K & OpenGate 3:2** | ✅ | 4.9K oversampling (1080p `8/10-bit 4:2:2`, 4K 150M) & **3:2 OpenGate** (giải nén LCD, tỷ lệ hai lớp, cầu chì `10s`), chỉ RAM (`10-bit` chứa 8-bit) |
| **Ảnh** | **Ghi RAW ngoài (HD / 3:2 · USB)** | ✅ | HD & 3:2 `cRAW` / `RAW` 12-bit không nén (`30fps` không rớt khung), chỉ USB PC Remote (khóa SD); `ZVP-Tool.exe` đồng bộ hai chiều & xuất CinemaDNG + `.WAV` (`SSD`/`4.9K 30` WIP) |
| **Ảnh** | **Tốc độ an toàn** | ✅ | Tự duy trì ngưỡng tốc độ màn trập tối thiểu khi chụp ảnh theo tiêu cự tương đương thực tế (tách biệt với chế độ quay) |
| **Ảnh** | **Làm đẹp chân dung** | ✅ | Công tắc độc lập cho làm mịn da FC trước khi chụp & chỉnh sửa tự động sau chụp; thanh trượt tinh chỉnh & xuất JPEG phần cứng vào `ZVP/BEAUTY/` (giữ nguyên ảnh gốc) |
| **Ảnh** | **Tự khóa khi quay (AWB/AE)** | ✅ | Công tắc 4 mức (`Tắt / AWB / AE / AWB+AE`), tự khóa AWB & AE khi quay và tự nhả khi dừng, nhãn `AWB-L` góc trên phải & gán cần zoom khóa AWB thủ công (giao diện gốc, không ghi NVRAM) |
| **Công cụ** | **Chụp chồng nét / Dải màu / Phơi sáng kép** | ✅ | Chụp chồng nét tự động đa bước, chụp dải màu 2/3 tấm trên RAM, phơi sáng kép ngay trên máy (xem trước bóng mờ, giữ EXIF & xem lại thành phẩm) |
| **Công cụ** | **Ảnh động (Live Photo)** | ✅ | Tự dừng ở `1.5s / 2.0s / 3.0s / 5.0s` và chuyển sang HD gốc để đóng gói Motion Photo vào `ZVP/LIVE/`; giữ video gốc để xem lại trên máy kèm xem trước ảnh bìa tĩnh |
| **Công cụ** | **Âm màn trập & Chia sẻ tệp không dây** | ✅ | Trái: âm dựng sẵn + nhập `.WAV` từ SD & widget góc trên trái; Phải: Chia sẻ tệp không dây (album HTTP lọc `Tất cả/JPG/ARW/MP4`, ảnh bìa MP4 từ `THMBNL` gốc, **duyệt thư mục gốc thẻ SD**, tách riêng lựa chọn, **đọc trước bất đồng bộ bộ đệm kép** cho HTTP/FTP, kèm FTP đẩy tự động & 5GHz AP/STA) |
| **Điều khiển** | **Vòng chế độ ảo / Cần zoom / Bỏ qua S&Q / Cảm ứng** | ✅ | 25 chức năng cho cần zoom W/T (gồm khóa AWB thủ công), Vòng chế độ ảo (P/A/S/M & PP), **bỏ qua chế độ S&Q (chuyển nhanh Chụp↔Quay không ngắt Timecode)**, bật/tắt vuốt cạnh & cảm ứng đầy đủ MENU/Fn/Xem lại gốc |
| **Hệ thống** | **Tự xoay 180° / Wi-Fi 5GHz / Nhiệt độ / Khôi phục** | ✅ | Tự xoay màn hình lật 180°, mở khóa Wi-Fi 5GHz (CN) **theo nhu cầu** (chỉ kích hoạt khi bật/dùng Wi-Fi, không ghi NVRAM khi rảnh), thanh nhiệt độ toàn chiều rộng & nhấn đúp khôi phục gốc an toàn |
| — | **Siêu chụp liên thanh** | 🚧 | Đang lên kế hoạch phát triển |
| — | **[Giao diện mới](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | Đang phát triển, hỗ trợ Creator App |

---

## 🚀 Bắt đầu nhanh

### Cách 1: Cài đặt có AI Agent hướng dẫn (Khuyến nghị)
Kết nối ZV-E10 qua USB (chế độ **Lưu trữ lớn / Mass Storage**) và yêu cầu trợ lý AI (Antigravity / Claude Code / Cursor...) đọc:
- **Quy tắc chung & điều phối**: [`AGENTS.md`](AGENTS.md)
- **Skill cài đặt & xử lý lỗi**: [`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

Agent sẽ tự tải đúng bản **`full`** hoặc **`lite`** (`zh` / `tw` / `en` / `vi` / `ja` / `th` / `id`) từ **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** (nếu muốn **tự chọn mô-đun tính năng**, hãy **Fork repo này** và dựng trên đám mây qua **Actions -> Custom Plugin Build** — **nghiêm cấm người dùng phổ thông biên dịch cục bộ; biên dịch cục bộ chỉ dành cho nhà phát triển**), sau đó kiểm tra SHA256/ABI, khám sức khỏe máy, chuyển tệp, bật preload và kiểm chứng log từng bước.

### Cách 2: Cài đặt USB thủ công & Biên dịch từ mã nguồn
- **Lưu ý driver Windows lần đầu**: Tải [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) và cài driver **`libusbK`** cho cả Mass Storage (`054C:0D95`) và Service Mode (`054C:0336`). Thông báo **"Check the connected device"** trên LCD khi giao tiếp USB là bình thường — **tuyệt đối không rút cáp**.
- Lệnh CLI đầy đủ, gỡ cài đặt, kiểm thử máy chủ và hướng dẫn biên dịch chéo ARM xem tại **[Hướng dẫn cài đặt & nhà phát triển](docs/developer-guide.en.md)**.

### Cách 3: Cài đặt trên Android (Thử nghiệm)
- Yêu cầu quyền **Shizuku** hoặc **Root**.
- Đây là phương thức thử nghiệm. Xem chi tiết và lưu ý tại **[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)**.

### An toàn & Khôi phục nguyên bản tức thì
1. **Rút thẻ là tắt**: Khởi động không có thẻ SD sẽ chạy 100% nguyên bản Sony.
2. **Công tắc thẻ SD (`ZVP_OFF` / `ZVP_UNINSTALL`)**: Tạo tệp rỗng `ZVP_OFF` ở thư mục gốc SD để tạm tắt khi khởi động; tạo `ZVP_UNINSTALL` để gỡ cài đặt hoàn toàn và hoàn tác khóa NVRAM mà không cần máy tính.
3. **Khôi phục an toàn trên máy**: Chạm **Hệ thống -> Khôi phục gốc** hai lần trong vòng 3 giây để đưa toàn bộ cài đặt về mặc định.

> [!CAUTION]
> **Miễn trừ trách nhiệm**: Plugin thử nghiệm không chính thức, chỉ dành cho Sony ZV-E10 đời đầu (`ILCE-ZV-E10`). Vui lòng sao lưu cài đặt trước khi sử dụng; người dùng tự chịu mọi rủi ro.

---

## 🎮 Thao tác nhanh

| Thao tác / Phím | Tính năng | Ghi chú |
| :--- | :--- | :--- |
| **Nhấn `C1`** | Mở / đóng menu chính plugin | Có thể đổi sang nhấn giữ ≥500ms trong **Điều khiển** |
| **Vuốt phải từ cạnh trái** | Mở **Ngăn kéo Bộ lọc** | Không ngắt nút chụp; bật/tắt trong **Điều khiển** |
| **Vuốt trái từ cạnh phải** | Bật / tắt **Dáng mẫu** | Lớp phủ sạch không thanh nổi; đổi dáng bằng cần W/T khi bật |
| **Nhấn giữ `Fn` (≥500ms)** | Mở **Bảng màu / WB 2D** | Ghi thẳng vào ảnh chụp; bật/tắt trong **Điều khiển** |
| **Cần zoom / Giữ nút giữa** | **Vòng chế độ ảo** & 25 chức năng | Gán riêng cho W / T trong **Điều khiển** (gồm khóa AWB thủ công) |

---

## 📚 Tài liệu & Hướng dẫn

| Bạn muốn làm gì | Tài liệu / Agent Skill |
| :--- | :--- |
| Xem chi tiết mọi tính năng, thư mục thẻ SD & thông số | **[Hướng dẫn sử dụng (English)](docs/user-guide.en.md)** · [简体中文](docs/user-guide.md) |
| Cài USB thủ công, gỡ cài đặt, biên dịch mã nguồn & cấu trúc repo | **[Hướng dẫn nhà phát triển (English)](docs/developer-guide.en.md)** · [简体中文](docs/developer-guide.md) |
| Huấn luyện bộ lọc `.zplook` từ `.cube` / `.xmp` / `.dcp` hoặc cặp ảnh | **[Skill huấn luyện bộ lọc](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share Looks](https://nolan2628.github.io/ZVP-Share/) |
| Tạo gói dáng 5 góc `.zppose` bằng AI, vẽ lại từ ảnh hoặc `--from-photo` | **[Skill tạo gói dáng](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share Poses](https://nolan2628.github.io/ZVP-Share/) |
| Tìm hiểu sâu: Vòng chế độ ảo, ống kính/màu, ghi RAW USB & chuẩn UI 640×480 | [Virtual Mode Dial](docs/virtual-mode-dial.md) · [Color Pipeline Map](docs/zve10_color_pipeline_map.md) · [USB ExtRec Architecture](docs/zve10_usb_rec_architecture.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 Cộng đồng

Tham gia cộng đồng Discord để chia sẻ trải nghiệm, báo lỗi hoặc thảo luận tính năng mới:

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Tham%20gia%20cộng%20đồng-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## Tài trợ

Nếu dự án này hữu ích cho việc nghiên cứu kỹ thuật đảo ngược firmware Sony hoặc phát triển plugin của bạn, bạn có thể ủng hộ chi phí phần cứng và **AI token** qua WeChat Pay hoặc Alipay:

| WeChat Pay | Alipay |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="WeChat Sponsor"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="Alipay Sponsor"> |

Bạn cũng có thể tài trợ trực tiếp **mã đổi thưởng (redemption code) hoặc thẻ quà tặng (gift card) AI Subscription (ChatGPT / Gemini)** (gửi mã, liên kết kích hoạt hoặc thẻ quà tặng tới email bên dưới):

- **Email nhận**: 📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

---

## 🙏 Cảm ơn các dự án mã nguồn mở

| Dự án | Giấy phép | Đóng góp & tham khảo |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | Mã hóa âm màn trập Sony, WAV mẫu, tối ưu cân bằng trắng (AWB) và nghiên cứu ống kính màu phim |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | Nền tảng vẽ lớp phủ màn hình và khung phím/cảm ứng cho ZV-E10 |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | Tham khảo mở khóa băng tần & kênh Wi-Fi 5GHz gốc trên ZV-E10 đời đầu |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | Cảm ứng MENU/Fn gốc (`MTF2`), oversampling / 10-bit 4:2:2 & tăng bitrate (`HdComp0` / `Cine422` / `BitrateBoost` -> `zvp_hires.h/.c`), và Mode 10 Full-FOV Binning (`OpenGate32` -> `zvp_opengate.h/.c`) |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | Kênh gỡ lỗi USB, chuyển tệp và khởi động lại cho ZV-E10 (`third_party/camtool`) |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | Thư viện nền bắt tay USB MSC/Senser và xác thực dịch vụ Sony (`third_party/pmca`) |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | Thư viện đồ họa gọn nhẹ vận hành menu nổi trên màn hình máy ảnh |

---

<div align="center">
Mã nguồn & tài liệu gốc được phát hành theo <a href="LICENSE">GNU GPLv3</a> · Các thành phần bên thứ ba tuân thủ <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> và giấy phép tương ứng
</div>
