<div align="center">

# ZVE10-Plugin

**ปลั๊กอินเสริมขนาดเบาสำหรับกล้อง Sony ZV-E10 รุ่นแรก (`ILCE-ZV-E10`) เพื่อปลดล็อกฟีเจอร์การใช้งานขั้นสูง**

ไม่ทำลายระบบเดิม · เมนูโปร่งแสงเรียบง่าย · คืนค่าโรงงานได้ทันที

<p>
  <img src="https://img.shields.io/badge/Camera-Sony%20ZV--E10%20(Gen%201)-black?style=flat-square" height="20" alt="กล้องที่รองรับ">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue?style=flat-square" height="20" alt="GPL-3.0 License"></a>
  <a href="https://nolan2628.github.io/ZVP-Share/"><img src="https://img.shields.io/badge/ZVP--Share-Looks%20%26%20Poses%20Hub-2563eb?style=flat-square" height="20" alt="ZVP-Share คลังฟิลเตอร์และท่าโพส"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/stargazers"><img src="https://img.shields.io/github/stars/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Stars"></a>
  <a href="https://github.com/nolan2628/ZVE10-Plugin/issues"><img src="https://img.shields.io/github/issues/nolan2628/ZVE10-Plugin?style=flat-square" height="20" alt="GitHub Issues"></a>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Community-5865F2?style=flat-square&logo=discord&logoColor=white" height="20" alt="Discord"></a>
  <a href="#สนับสนุนโครงการ"><img src="https://img.shields.io/badge/Sponsor-Token%20Support-ff69b4?style=flat-square&logo=githubsponsors&logoColor=white" height="20" alt="สนับสนุนโครงการ"></a>
</p>

[English](README.en.md) · [简体中文](README.md) · [繁體中文](README.zh-TW.md) · [Tiếng Việt](README.vi.md) · [日本語](README.ja.md) · **ภาษาไทย** · [Bahasa Indonesia](README.id.md)

[ฟีเจอร์ทั้งหมด](#-ฟีเจอร์ทั้งหมด) · [เริ่มต้นใช้งาน](#-เริ่มต้นใช้งาน) · [ปุ่มลัดและท่าทาง](#-ปุ่มลัดและท่าทาง) · [คู่มือและเครื่องมือสร้างคอนเทนต์](#-คู่มือและเครื่องมือสร้างคอนเทนต์) · [ZVP-Share คลังฟิลเตอร์และท่าโพส](https://nolan2628.github.io/ZVP-Share/) · [ชุมชน](#-ชุมชน) · [สนับสนุนโครงการ](#สนับสนุนโครงการ)

</div>

---

## ✨ ฟีเจอร์ทั้งหมด

> [!NOTE]
> รองรับเฉพาะ **Sony ZV-E10 รุ่นแรก (`ILCE-ZV-E10`)** เท่านั้น (ทดสอบแล้วบนเฟิร์มแวร์ `2.02 / 2.03` ไม่รองรับ ZV-E10 II) ฟีเจอร์ที่มีเครื่องหมาย ✅ ผ่านการทดสอบบนเครื่องจริงแล้วทั้งหมด

| หมวดหมู่ | ฟีเจอร์หลัก | สถานะ | คำอธิบายสั้นๆ |
| :---: | :--- | :---: | :--- |
| **หน้าต่างซ้อน** | **ลิ้นชักฟิลเตอร์ปัดซ้าย** | ✅ | ฝังแพ็กฟิล์มในตัว 2 ชุด: V3 (70 แบบ รวม VLog 11 และ NC+/VLV+/AST+) และ V1Fuji (11 แบบจากฟูจิ ไม่ต้องใช้การ์ด SD), ปรับจูนสด 9 ค่า, นำเข้า `.zplook` จากการ์ด SD และใช้งานร่วมกับ [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| **จอภาพ** | **ไกด์ท่าโพสลายเส้น (Pose Guide)** | ✅ | ซ้อนลายเส้นบนจอไลฟ์วิวแบบไร้แถบลอย (จัดกลาง 16:9 หลบแถบข้อมูลล่าง ส่งผ่านชัตเตอร์และทัชเต็มรูปแบบ) ตั้งค่าในหน้าย่อย C1 เลือกแพ็ก `.zppose` คลัง `2×3` 5 มุมกล้อง กลับด้าน และปุ่มเริ่มถ่าย รองรับหมุนอัตโนมัติตามแรงโน้มถ่วง สลับท่าชั่วคราวด้วยก้าน W/T (แจ้งเตือนบนจอ 1.2 วินาที) และจางลง 15% ขณะปรับค่า (คืนค่าทันทีเมื่อกดชัตเตอร์ครึ่งทาง) พร้อม [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| **จอภาพ** | **ปรับสีจอ LCD / กรอบสัดส่วน** | ✅ | แผงปรับสีจอโปร่งแสง (แก้สีเฉพาะจอหลัง ไม่มีผลต่อไฟล์ภาพจริง) พร้อมกรอบสัดส่วน 12 แบบและเส้นกฎสามส่วน |
| **จอภาพ** | **LUT จอ / พาเลตต์สี / กรอบ AF** | ✅ | แปลงสีมอนิเตอร์ Log/HLG, กด `Fn` ค้างเปิดพาเลตต์สี/WB 2 มิติจบหลังกล้อง และแสดงกรอบจุดโฟกัสตอนดูภาพเดี่ยว |
| **ภาพ** | **4.9K Oversampling & OpenGate 3:2** | ✅ | 4.9K Oversampling (1080p `8/10bit 4:2:2`, 4K 150M) & **3:2 OpenGate** (LCD คืนสัดส่วน, สัดส่วนสองชั้น, ฟิวส์ `10s`) ใน RAM เท่านั้น (`10-bit` บรรจุ 8-bit) |
| **ภาพ** | **บันทึก RAW ภายนอก (HD / 3:2 · USB)** | ✅ | HD & 3:2 `cRAW` / `RAW` 12-bit ไม่บีบอัด (`30fps` ไม่ตกเฟรม), เฉพาะ USB PC Remote (ปิด SD); `ZVP-Tool.exe` ซิงค์สองทางและแตก CinemaDNG + `.WAV` (`SSD`/`4.9K 30` WIP) |
| **ภาพ** | **ชัตเตอร์ปลอดภัย (Safety Shutter)** | ✅ | รักษาความเร็วชัตเตอร์ต่ำสุดของภาพนิ่งตามทางยาวโฟกัสเทียบเท่าแบบเรียลไทม์ (แยกอิสระจากโหมดวิดีโอ) |
| **ภาพ** | **ปรับหน้าสวย (Portrait Beauty)** | ✅ | สวิตช์แยกอิสระระหว่างพรีเซ็ตผิวนุ่ม FC ก่อนถ่ายและรีทัชอัตโนมัติหลังถ่าย พร้อมแถบเลื่อนปรับค่าและส่งออก JPEG ฮาร์ดแวร์ไปยัง `ZVP/BEAUTY/` โดยไม่ทับไฟล์เดิม |
| **ภาพ** | **ล็อกขณะถ่ายวิดีโอ (AWB / AE)** | ✅ | สลับ 4 โหมด (`ปิด / AWB / AE / AWB+AE`) ล็อก AWB และ AE อัตโนมัติเมื่อเริ่มบันทึกและปลดล็อกเมื่อหยุด พร้อมป้าย `AWB-L` มุมขวาบนและปุ่มล็อก AWB ด้วยตนเองบนก้านซูม (เรียกผ่าน API กล้อง ไม่เขียน NVRAM) |
| **เครื่องมือ** | **คร่อมโฟกัส / คร่อมฟิล์ม / ภาพซ้อน** | ✅ | ถ่ายคร่อมโฟกัสอัตโนมัติ, ถ่ายคร่อมฟิล์ม 2/3 ภาพใน RAM และถ่ายภาพซ้อนในกล้องพร้อมภาพเงาโปร่งแสง คงค่า EXIF และดูภาพผลลัพธ์ได้ |
| **เครื่องมือ** | **ภาพเคลื่อนไหว (Live Photo)** | ✅ | หยุดบันทึกอัตโนมัติที่ `1.5s / 2.0s / 3.0s / 5.0s` และสลับเป็น HD เดิมเพื่อรวมเป็น Motion Photo ลง `ZVP/LIVE/` คงวิดีโอต้นฉบับไว้ดูในกล้องได้ พร้อมพรีวิวภาพปกนิ่ง |
| **เครื่องมือ** | **เสียงชัตเตอร์ & แชร์ไฟล์ไร้สาย** | ✅ | ซ้าย: เสียงในตัว + นำเข้า `.WAV` และหน้าต่างสลับด่วนมุมซ้ายบน; ขวา: แชร์ไฟล์ไร้สาย (อัลบั้ม HTTP `ทั้งหมด/JPG/ARW/MP4`, ปก MP4 จาก `THMBNL` กล้อง, **ตัวเรียกดูรูทการ์ด SD**, แยกชุดเลือก, **อ่านล่วงหน้าแบบบัฟเฟอร์คู่** HTTP/FTP, FTP และ 5GHz AP/STA) |
| **ควบคุม** | **แป้นหมุนโหมดเสมือน / ก้านซูม / ข้าม S&Q / สัมผัสเต็มระบบ** | ✅ | ตั้งค่าก้านซูม W/T ได้ 25 ฟังก์ชัน (รวมล็อก AWB ด้วยตนเอง), แป้นหมุนโหมดเสมือน (สลับ P/A/S/M และ PP ทันที), **ข้ามโหมด S&Q (สลับภาพนิ่ง↔วิดีโอตรงโดยไม่ตัด Timecode)**, ปิด/เปิดท่าทางปัดขอบจอ และแตะเมนู MENU/Fn/ดูภาพเดิมได้เต็มระบบ |
| **ระบบ** | **กลับจอ 180° / 5GHz Wi-Fi / อุณหภูมิ / รีเซ็ตปลอดภัย** | ✅ | หมุนเมนูตามจอเซลฟี่ 180° อัตโนมัติ, 5GHz Wi-Fi (จีน) แบบ**เปิดเมื่อใช้ Wi-Fi** (รอพร้อมโดยไม่เขียน NVRAM จนกว่าจะเปิด Wi-Fi), แถบอุณหภูมิเต็มกว้าง และรีเซ็ตค่าโรงงานด้วยการแตะ 2 ครั้ง |
| — | **Super Burst** | 🚧 | อยู่ในแผนพัฒนา |
| — | **[UI ใหม่](https://github.com/nolan2628/ZVE10-Astra-Public)** | 🚧 | กำลังพัฒนา (รองรับ Creator App) |

---

## 🚀 เริ่มต้นใช้งาน

### วิธีที่ 1: ติดตั้งด้วยผู้ช่วย AI Agent (แนะนำ)
ไม่จำเป็นต้องคล่องบรรทัดคำสั่ง เพียงต่อกล้องผ่านสาย USB (ตั้งค่าเป็น **Mass Storage**) แล้วให้ผู้ช่วย AI ของคุณ (Antigravity / Claude Code / Cursor ฯลฯ) อ่านไฟล์ต่อไปนี้:
- **คู่มือและกฎความปลอดภัยหลัก**: [`AGENTS.md`](AGENTS.md)
- **Skill สำหรับติดตั้งและแก้ปัญหา**: [`.agents/skills/zve10-plugin-install/SKILL.md`](.agents/skills/zve10-plugin-install/SKILL.md)

AI Agent จะดาวน์โหลดไบนารีรุ่น **Full (`full`)** หรือ **Lite (`lite`)** ภาษาไทย (`libzve10plugin-full-th.so` / `libzve10plugin-lite-th.so` รองรับครบ 7 ภาษา `zh / tw / en / vi / ja / th / id` หากต้องการ**เลือกเปิด-ปิดฟีเจอร์เอง** ให้ **Fork รีโพนี้** แล้วสั่งบิลด์บนคลาวด์ผ่าน **Actions -> Custom Plugin Build** ในรีโพของคุณ **ห้ามผู้ใช้ทั่วไปคอมไพล์ในเครื่อง การคอมไพล์ในเครื่องสงวนไว้สำหรับนักพัฒนาเท่านั้น**) จาก **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** พร้อมตรวจ SHA256/ABI ตรวจสุขภาพกล้อง ส่งไฟล์ เปิดใช้งาน และเช็กล็อกทีละขั้นตอนอย่างปลอดภัย

### วิธีที่ 2: ติดตั้งผ่าน USB ด้วยตนเองหรือคอมไพล์จากซอร์สโค้ด
- **ข้อควรรู้สำหรับ Windows ครั้งแรก**: ดาวน์โหลด [`zadig-2.9.exe`](https://github.com/pbatard/libwdi/releases/download/v1.5.1/zadig-2.9.exe) และติดตั้งไดรเวอร์ **`libusbK`** ให้ทั้งโหมด Mass Storage (`054C:0D95`) และโหมดบริการ Sony (`054C:0336`) หากหน้าจอกล้องขึ้นข้อความ **"Check the connected device"** ระหว่างเชื่อมต่อถือเป็นเรื่องปกติ **ห้ามถอดสาย USB ออกเด็ดขาด**
- หากต้องการคอมไพล์เวอร์ชันภาษาไทยเองบน Linux / WSL2:
  ```bash
  cmake -S . -B build-arm-th -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_TH=ON
  cmake --build build-arm-th -j
  ```
- ดูคำสั่งติดตั้งเต็มรูปแบบ การถอนการติดตั้ง การรันยูนิตเทสต์ และการครอสคอมไพล์ได้ที่ **[คู่มือนักพัฒนา (ภาษาอังกฤษ)](docs/developer-guide.en.md)** · [ภาษาจีน](docs/developer-guide.md)

### วิธีที่ 3: ติดตั้งผ่าน Android (ทดลอง)
- ต้องใช้สิทธิ์ **Shizuku** หรือ **Root**
- เป็นวิธีการติดตั้งแบบทดลอง โปรดดูรายละเอียดและข้อควรระวังที่ **[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)**

### ความปลอดภัยและการคืนค่าเดิมทันที
1. **ถอดการ์ด = กล้องเดิม 100%**: หากเปิดกล้องโดยไม่มีการ์ด SD ปลั๊กอินจะไม่ทำงานและบูตระบบเดิมทั้งหมด
2. **สวิตช์ไฟล์บนการ์ด SD (`ZVP_OFF` / `ZVP_UNINSTALL`)**: สร้างไฟล์เปล่าชื่อ `ZVP_OFF` ที่รูทการ์ดเพื่อปิดปลั๊กอินชั่วคราว หรือสร้าง `ZVP_UNINSTALL` แล้วเปิดกล้องหนึ่งครั้งเพื่อถอนการติดตั้งและคืนค่า NVRAM โดยไม่ต้องใช้คอมพิวเตอร์
3. **รีเซ็ตปลอดภัยในกล้อง**: เข้าเมนู **ระบบ -> รีเซ็ตปลอดภัย** แล้วแตะยืนยัน 2 ครั้งภายใน 3 วินาทีเพื่อคืนค่าเริ่มต้นทั้งหมด

> [!CAUTION]
> **ข้อจำกัดความรับผิดชอบ**: ปลั๊กอินนี้เป็นโครงการทดลองที่ไม่เป็นทางการ สำหรับ Sony ZV-E10 รุ่นแรก (`ILCE-ZV-E10`) เท่านั้น กรุณาสำรองการตั้งค่าก่อนใช้งาน ผู้ใช้เป็นผู้รับผิดชอบความเสี่ยงทั้งหมดด้วยตนเอง

---

## 🎮 ปุ่มลัดและท่าทาง

| ท่าทาง / ปุ่มกด | ฟังก์ชัน | หมายเหตุ |
| :--- | :--- | :--- |
| **กดปุ่ม `C1`** | เปิด / ปิดเมนูหลักของปลั๊กอิน | เปลี่ยนเป็นกดค้าง `>=500ms` กันกดพลาดได้ในหน้า **ควบคุม** |
| **ปัดจากขอบซ้ายไปขวา** | เปิด **ลิ้นชักฟิลเตอร์** | ไม่ขัดจังหวะการกดชัตเตอร์ เปิด/ปิดได้ในหน้า **ควบคุม** |
| **ปัดจากขอบขวาไปซ้าย** | เปิด / ปิด **ไกด์ท่าโพส** | ไร้แถบลอย จัดกลางกรอบ 16:9 สลับท่าด้วยก้าน W/T ได้ขณะเปิดใช้งาน ปิด/เปิดได้ในหน้า **ควบคุม** |
| **กดปุ่ม `Fn` ค้าง (`>=500ms`)** | เปิด **พาเลตต์สี / WB 2 มิติ** | ส่งผลต่อไฟล์ภาพทันที ปิดได้ในหน้า **ควบคุม** |
| **ก้านซูม / กดปุ่มกลางค้าง** | **แป้นหมุนโหมดเสมือน** และอีก 25 ฟังก์ชัน | ตั้งค่าแยกฝั่ง W / T ได้อิสระในหน้า **ควบคุม** (รวมล็อก AWB) |

---

## 📚 คู่มือและเครื่องมือสร้างคอนเทนต์

| สิ่งที่คุณต้องการทำ | คู่มือ / Agent Skill |
| :--- | :--- |
| อ่านวิธีใช้งานฟีเจอร์ทั้งหมด โครงสร้างโฟลเดอร์บน SD และสเปก | **[คู่มือผู้ใช้ (ภาษาอังกฤษ)](docs/user-guide.en.md)** · [ภาษาจีน](docs/user-guide.md) |
| ติดตั้งผ่านคำสั่ง USB ถอนการติดตั้ง คอมไพล์เอง และดูโครงสร้างโค้ด | **[คู่มือนักพัฒนา (ภาษาอังกฤษ)](docs/developer-guide.en.md)** · [ภาษาจีน](docs/developer-guide.md) |
| เทรนฟิลเตอร์ `.zplook` เองจาก `.cube` / `.xmp` / `.dcp` หรือคู่ภาพอ้างอิง | **[Skill เทรนฟิลเตอร์](.agents/skills/zve10-look-train/SKILL.md)** · [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| สร้างแพ็กท่าโพส 5 มุม `.zppose` ด้วย AI วาดใหม่จากรูปจริง หรือ `--from-photo` | **[Skill สร้างและแพ็กท่าโพส](.agents/skills/zve10-pose-pack/SKILL.md)** · [ZVP-Share](https://nolan2628.github.io/ZVP-Share/) |
| เจาะลึกสถาปัตยกรรมแป้นหมุนโหมดเสมือน ท่อสี ระบบบันทึก RAW ผ่าน USB หรือข้อกำหนด UI 640×480 | [Virtual Mode Dial](docs/virtual-mode-dial.md) · [Color Pipeline Map](docs/zve10_color_pipeline_map.md) · [USB ExtRec Architecture](docs/zve10_usb_rec_architecture.md) · [DESIGN.md](DESIGN.md) |

---

## 🤝 ชุมชน

มีข้อเสนอแนะ ไอเดียฟีเจอร์ใหม่ หรือพบปัญหาการใช้งาน? มาพูดคุยกันได้ที่ Discord:

<p>
  <a href="https://discord.gg/wdF3y3xCYR"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white" height="28" alt="Discord"></a>
</p>

---

## สนับสนุนโครงการ

หากโครงการนี้เป็นประโยชน์ต่อการวิจัยวิศวกรรมย้อนกลับกล้อง Sony หรือการพัฒนาปลั๊กอินของคุณ สามารถร่วมสนับสนุนค่าพัฒนา อุปกรณ์ทดสอบ และ **ค่า AI Token** ผ่าน WeChat Pay หรือ Alipay ได้ที่นี่:

| WeChat Pay | Alipay |
| :---: | :---: |
| <img src="docs/assets/sponsor-wechat.jpg" width="220" alt="WeChat Sponsor"> | <img src="docs/assets/sponsor-alipay.jpg" width="220" alt="Alipay Sponsor"> |

คุณยังสามารถสนับสนุนโดยตรงด้วย **รหัสแลกสิทธิ์ (redemption code) หรือบัตรของขวัญ (gift card) สำหรับ AI Subscription (ChatGPT / Gemini)** ได้เช่นกัน (ส่งรหัส ลิงก์เปิดใช้งาน หรือบัตรของขวัญมาที่อีเมลด้านล่าง):

- **อีเมลสำหรับรับ**: 📮 [nolan262825@gmail.com](mailto:nolan262825@gmail.com)

---

## 🙏 ขอขอบคุณโครงการโอเพนซอร์ส

โครงการนี้ต่อยอดจากงานวิจัยและซอร์สโค้ดของชุมชนต่อไปนี้:

| โครงการ | สัญญาอนุญาต | ส่วนที่อ้างอิง |
| :--- | :---: | :--- |
| [Erlla/sony-a7m4-custom-firmware](https://github.com/erlla/sony-a7m4-custom-firmware) | `GPL-3.0` | การเข้ารหัสเสียงชัตเตอร์ Sony ไฟล์ตัวอย่าง WAV การปรับแต่งสมดุลแสงขาว (AWB) และแนวทางท่อสี/ฟิลเตอร์ |
| [nolan2628/ZVE10-Astra-Public](https://github.com/nolan2628/ZVE10-Astra-Public) | `MIT` | พื้นฐานการวาดโอเวอร์เลย์และการรับอินพุตปุ่ม/สัมผัสบน ZV-E10 |
| [dino2048/ZV-E10-5GHz-WiFi-Unlock](https://github.com/dino2048/ZV-E10-5GHz-WiFi-Unlock) | `MIT` | แนวทางปลดล็อกย่านความถี่และช่องสัญญาณ 5GHz Wi-Fi บน ZV-E10 รุ่นแรก |
| [ivica00/bionz-x-research](https://github.com/ivica00/bionz-x-research) | `MIT` | ระบบสัมผัสเมนู MENU/Fn เดิม (`MTF2`), Oversampling / 10-bit 4:2:2 / เพิ่มบิตเรต (`HdComp0` / `Cine422` / `BitrateBoost`) และ Mode 10 Full-FOV Binning (`OpenGate32`) |
| [nolan2628/Sony-ZVE-10-Camtool](https://github.com/nolan2628/Sony-ZVE-10-Camtool) | `See repo` | เครื่องมือดีบัก USB ส่งไฟล์ และรีสตาร์ท ZV-E10 (`third_party/camtool`) |
| [ma1co/Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) | `MIT` | ไลบรารีรับรองสิทธิ์และเชื่อมต่อ USB MSC/Senser (`third_party/pmca`) |
| [lvgl/lvgl](https://github.com/lvgl/lvgl) | `MIT` | ไลบรารี GUI แบบฝังตัวขนาดเบาที่ขับเคลื่อนเมนูปลั๊กอิน |

---

<div align="center">
โค้ดและเอกสารต้นฉบับเผยแพร่ภายใต้ <a href="LICENSE">GNU GPLv3</a> · ส่วนประกอบบุคคลที่สามยังคงอยู่ภายใต้ <a href="THIRD_PARTY_LICENSES.md">THIRD_PARTY_LICENSES.md</a> และสัญญาอนุญาตของแต่ละโครงการ
</div>
