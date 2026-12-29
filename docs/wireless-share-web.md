# Trang chia sẻ Wi-Fi (ZV-E10 Share) — bản tuỳ biến

*English summary at the end.*

Trang web mà máy ảnh phục vụ ở `http://<IP máy ảnh>:8080` đã được viết lại:

* **Đa ngôn ngữ thật sự** — trước đây trang này là một chuỗi C viết cứng bằng tiếng Trung nên
  mọi bản dựng (`vi`, `en`, `ja`, `th`, `id`, `tw`) đều hiện tiếng Trung
  ([issue #185](https://github.com/nolan2628/ZVE10-Plugin/issues/185)). Mỗi bản dựng firmware
  chỉ nhúng **đúng một ngôn ngữ** — ngôn ngữ UI của chính nó.
* **Tải nhiều tệp bằng một tệp ZIP**: chọn nhiều ảnh/video/ARW rồi bấm “Tải về”; trang tự
  đóng gói mọi tệp đang chọn vào một tệp ZIP duy nhất trong trình duyệt, nên trình duyệt chỉ
  hỏi một lần thay vì hỏi xác nhận từng tệp.
* **Giao diện mới**: tối/sáng tự động, thanh lọc cuộn ngang gọn trên điện thoại, nhóm theo ngày
  có dính mép, 3 mức mật độ lưới, xem ảnh toàn màn hình vuốt qua lại,
  trình duyệt thẻ SD và trang cấu hình Wi-Fi/FTP gọn hơn.

---

## 1. Mã nguồn nằm ở đâu

| Tệp | Vai trò |
| :--- | :--- |
| `web/index.html` | Khung trang. Mọi chữ hiển thị đều qua `data-t` / `data-tp` / `data-tt`, không viết cứng. |
| `web/app.css` | Toàn bộ giao diện (biến CSS, chủ đề tối/sáng, safe-area cho iPhone). |
| `web/app.js` | Logic: i18n, thư viện ảnh, chọn nhiều, đóng gói ZIP, thẻ SD, cấu hình. |
| `web/i18n/<lang>.json` | Từ điển cho `zh` `tw` `en` `vi` `ja` `th` `id`. `en.json` là bản gốc chuẩn. |
| `tools/gen_share_web.py` | Sinh ra `include/zvp_share_web.h` từ các tệp trên. |
| `include/zvp_share_web.h` | **Tệp sinh tự động — đừng sửa tay.** |

Sau khi sửa bất cứ thứ gì trong `web/`:

```bash
uv run python tools/gen_share_web.py          # sinh lại header
uv run python tools/gen_share_web.py --check  # CI: báo lỗi nếu header cũ
```

## 2. Mỗi bản dựng firmware mang đúng một ngôn ngữ

Header định nghĩa một macro từ điển và một trang PIN cho mỗi ngôn ngữ; chuỗi `#if` trong
header chọn đúng một cặp theo `ZVP_LANG_*` của bản dựng. **Chỉ macro được chọn mới được
tham chiếu nên chỉ nó đi vào `.so`**; sáu ngôn ngữ còn lại không tốn byte nào.

* Mỗi bản dựng (`zh` mặc định, hoặc `-DZVP_LANG_EN/VI/JA/TH/ID/TW=ON`) nhúng **duy nhất
  từ điển của chính ngôn ngữ đó** — không có bản dự phòng tiếng Anh, không có bộ chọn ngôn
  ngữ trên giao diện và không có tùy chọn gom nhiều ngôn ngữ vào một `.so`.
* `window.ZVP_I18N` là một từ điển phẳng `{"key": "..."}` của đúng ngôn ngữ bản dựng.
* `<html lang>` được đặt sẵn lúc sinh trang (ví dụ `vi`, `zh-CN`, `en`); tham số `?lang=`
  hay `localStorage` không làm thay đổi ngôn ngữ.
* Muốn đổi ngôn ngữ trang web thì dùng bản dựng firmware tương ứng.
* **Mã PIN truy cập**: trang PIN dùng mã 6 chữ số (0-9). Mặc định mỗi lần bật chia sẻ sẽ tạo một mã
  ngẫu nhiên 6 chữ số (hiển thị trong hộp **网页快传码** trên máy ảnh; quét QR sẽ tự đăng nhập).
  Trong tab **Wi-Fi / FTP** có ô **访问 PIN (6 位数字)**: nhập 6 chữ số rồi lưu để cố định (`http_pin=`
  trong `/setting/zvc/share.ini`, giữ nguyên sau khi khởi động lại); để trống để quay lại chế độ
  ngẫu nhiên mỗi lần. Cookie `zvp_tok` được lưu 1 năm (`Max-Age=31536000`) nên cùng trình duyệt
  không phải nhập lại, và tự làm mới khi đổi PIN.

## 3. Tải nhiều tệp dưới dạng ZIP

* Chọn **một tệp** rồi bấm **“Tải về”** → trình duyệt tải trực tiếp tệp gốc
  (`/api/file?dl=1&path=...`).
* Chọn **từ hai tệp trở lên** rồi bấm **“Tải về”** → hiện hộp thoại chọn **Tải dạng ZIP**
  (đóng gói mọi tệp đang chọn vào `ZVE10_Share_YYYYMMDD_HHMMSS.zip` không nén rồi tải một lần),
  **Tải từng tệp** (tải lần lượt từng tệp như trước) hoặc **Hủy**. Mọi loại tệp đang chọn
  (JPG/ARW/MP4) đều nằm trong ZIP; trong lúc gói, màn hình hiện tiến độ `Đang đóng gói ZIP i/n…`.
* Trong khung xem ảnh lớn, nút “Tải ảnh gốc”/“Tải video” vẫn tải trực tiếp tệp đang xem.
* Toàn bộ tệp được gói trong bộ nhớ trình duyệt, nên với lô rất lớn nên chia nhỏ bớt để tránh
  quá tải bộ nhớ điện thoại.

## 4. Chạy thử trên máy tính (không cần máy ảnh)

```bash
# giao diện trong Chromium + máy ảnh giả lập (23 kiểm thử)
node --test tests/web/ui.test.mjs

# kiểm tra header sinh ra + đủ khoá dịch (chỉ cần trình biên dịch C)
uv run python tests/test_share_web_header.py

# ảnh chụp màn hình để xem nhanh
node tools/shot_share_web.mjs build-shots vi
```

Cả hai bộ trên cũng chạy trong `ctest` khi bật `-DZVP_BUILD_HOST_TESTS=ON`
(`zvp_share_web_header`, `zvp_share_web_ui`).

Trang được kiểm thử là **đúng trang mà firmware phục vụ**: `tests/web/dump_share_page.c` được
biên dịch cùng `include/zvp_share_web.h` với đúng cờ `-DZVP_LANG_*`, nên mọi lỗi của bộ sinh,
của macro i18n hay của phần escape chuỗi C đều làm test đỏ.

## 5. Ảnh hưởng tới kích thước

| | PR #190 (ngôn ngữ UI + tiếng Anh) | Bản này (một ngôn ngữ, PIN + ZIP) |
| :--- | ---: | ---: |
| Trang phục vụ (`vi`) | 72 537 B | 60 583 B (**−11 954 B, −16,5 %**) |
| Trang phục vụ (`zh`) | 71 836 B | 60 095 B (**−11 741 B, −16,3 %**) |
| Trang phục vụ (`en`) | 66 913 B | 60 024 B (**−6 889 B, −10,3 %**) |
| `g_zvp_share_index_html` trong `.so` (FULL, `zh`) | 71 837 B | 60 096 B (**−11 741 B**) |
| `.rodata` trong `libzve10plugin.so` (FULL, `zh`) | 1 025 368 B | 1 013 740 B (**−11 628 B**) |
| Tệp `libzve10plugin.so` (FULL, `zh`) | 1 960 748 B | 1 960 736 B (−12 B) * |

\* Khoảng căn chỉnh 64 KB giữa hai LOAD segment lớn hơn mức tiết kiệm nên kích thước tệp `.so`
gần như không đổi; phần `.rodata` thực sự nhỏ đi 11 628 B.

Trang chỉ nằm trong `.rodata` và được gửi một lần mỗi lần tải trang.

---

## English summary

The wireless-share page served at `http://<camera-ip>:8080` is now generated from readable
sources in `web/` instead of one hand-written Chinese C string.

* Every `-DZVP_LANG_*` build serves its own language, and `<html lang>` matches (issue #185).
  Each build embeds **only its own single dictionary** (no English fallback, no language
  picker in the header bar, no `?lang=` override, and no multi-language `ALL_LANGS` option);
  `window.ZVP_I18N` is a flat single-language dictionary.
* **Access PIN**: 6 decimal digits. Leave the PIN field empty to generate a random 6-digit
  PIN per share session (shown in the camera's QR popup); set a fixed 6-digit PIN in the
  Wi-Fi / FTP settings tab to persist `http_pin=` in `/setting/zvc/share.ini`. The auth
  cookie is persistent (`Max-Age=31536000`) and is refreshed automatically when the PIN
  changes.
* **Multi-select download choice**: selecting one item downloads the original file directly;
  selecting two or more opens a dialog to choose **Download as ZIP** (packs every selected
  JPG/ARW/MP4 into one stored-mode `ZVE10_Share_YYYYMMDD_HHMMSS.zip` and triggers a single
  download) or **Download one by one** (the previous sequential downloads), plus Cancel. The
  old Save-to-Photos assistant and saved-mark filter were removed.
* Size: the served `vi` page drops from 72,537 B to 60,583 B (−11,954 B, −16.5%), `zh` from
  71,836 B to 60,095 B (−11,741 B, −16.3%) and `en` from 66,913 B to 60,024 B (−6,889 B,
  −10.3%); `.rodata` in the ARM FULL `zh` build drops by 11,628 B (the `.so` file size is
  1,960,736 B because the 64 KB LOAD-segment alignment gap absorbs most of the saving).
* Edit `web/*`, then run `uv run python tools/gen_share_web.py`; never edit
  `include/zvp_share_web.h` by hand. Tests: `node --test tests/web/ui.test.mjs` and
  `uv run python tests/test_share_web_header.py`, both wired into `ctest`.
