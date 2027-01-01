#include "zvp_core.h"
#include "zvp_abi.h"
#include <string.h>

void zvp_input_init(zvp_input_state_t *st, uint32_t c1_keycode)
{
    if (!st) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->c1_mode = ZVP_C1_MODE_SHORT_EXCLUSIVE;
    st->menu_visible = false;
    st->lut_drawer_open = false;
    st->native_ui_open = false;
    st->palette_active = false;
    st->edge_swipe_enabled = true;
    st->pose_edge_swipe_enabled = true;
    st->pose_active = false;
    st->pose_rocker_switch_enabled = true;
    st->pose_param_fade_enabled = true;
#if ZVP_FEAT_PALETTE
    st->fn_long_mode = ZVP_FN_LONG_PALETTE;
    st->fn_long_enabled = true;
#else
    st->fn_long_mode = ZVP_FN_LONG_OFF;
    st->fn_long_enabled = false;
#endif
    st->skip_sq_enabled = false;
    st->lut_ruler_active = false;
    st->auto_flip = true;
    st->hw_flipped = false;
    st->c1_keycode = (c1_keycode != 0) ? c1_keycode : ZVP_KEY_C1_DEFAULT;
    st->zoom_w_func = ZVP_ZOOM_FUNC_STOCK;
    st->zoom_t_func = ZVP_ZOOM_FUNC_STOCK;
    st->zoom_focus_speed = 1u;
    st->playback_active = false;
    st->zoom_w_is_down = false;
    st->zoom_t_is_down = false;
    st->mode_dial_open_request = false;
    zvp_key_remap_reset(&st->remap_cfg);
}

typedef enum zvp_zoom_slot_kind {
    ZVP_ZOOM_SLOT_NONE = 0,
    ZVP_ZOOM_SLOT_DIRECT,   /* 直发固定键码（当前无项使用） */
    ZVP_ZOOM_SLOT_FLEX,     /* 走存活虚拟槽（C4 / B / C 任一） */
    ZVP_ZOOM_SLOT_PREF_AEL, /* 历史优先级标记：仍优先分配靠前的虚拟槽 */
    ZVP_ZOOM_SLOT_ONLY_AEL  /* 历史优先级标记：独占最靠前的虚拟槽 */
} zvp_zoom_slot_kind_t;

typedef struct zvp_zoom_func_meta {
    uint32_t             direct_keycode;
    zvp_zoom_slot_kind_t slot_kind;
    uint8_t              still_fid;
    uint8_t              movie_fid;
    const char          *zh;
    const char          *en;
    const char          *vi;
    const char          *ja;
    const char          *th;
    const char          *id;
    const char          *tw;
} zvp_zoom_func_meta_t;

/* 存活虚拟槽位（按优先级）：槽 0 为机身无物理键的 C4；
 * 槽 1 为镜头 Focus Hold 键（仅在 W/T 同时占用两个不同原厂功能时按需启用）；
 * 严禁触碰 0x150104C0（物理 MOVIE 独立录像键）。 */
static const uint32_t k_vslot_keycode[ZVP_ZOOM_VSLOT_COUNT] = {
    ZVP_KEY_CUSTOM4,   /* 槽 0：0x150103A0（C4，ZV-E10 无物理键） */
    ZVP_KEY_VSLOT_B,   /* 槽 1：0x150103B0（Focus Hold，hw=0x0f000004） */
};

static const zvp_zoom_func_meta_t k_zoom_func_table[ZVP_ZOOM_FUNC_COUNT] = {
    [ZVP_ZOOM_FUNC_STOCK] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "原厂默认(变焦)", "Stock (Zoom)", "Mặc định (zoom)",
        "標準 (ズーム)", "ค่าเดิม (ซูม)", "Bawaan (Zoom)", "原廠預設(變焦)"
    },
    [ZVP_ZOOM_FUNC_EXP_FOCUS] = {
        0u, ZVP_ZOOM_SLOT_PREF_AEL, ZVP_CUST_FID_FOCUS_MAG_S, ZVP_CUST_FID_FOCUS_MAG_M,
        "放大对焦", "Focus Magnifier", "Phóng đại lấy nét",
        "ピント拡大", "ขยายจุดโฟกัส", "Perbesar Fokus", "放大對焦"
    },
    [ZVP_ZOOM_FUNC_WB] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_WB, ZVP_CUST_FID_WB,
        "白平衡", "White Balance", "Cân bằng trắng",
        "ホワイトバランス", "ไวท์บาลานซ์", "White Balance", "白平衡"
    },
    [ZVP_ZOOM_FUNC_AEL] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_AEL_TOGGLE_S, ZVP_CUST_FID_AEL_TOGGLE_M,
        "AE锁定", "AEL", "Khóa AE",
        "AEロック", "ล็อก AE", "Kunci AE", "AE鎖定"
    },
    [ZVP_ZOOM_FUNC_AF_MF] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_AFMF_TOGGLE, ZVP_CUST_FID_AFMF_TOGGLE,
        "AF·MF切换", "AF/MF Toggle", "Chuyển AF/MF",
        "AF/MF切替", "สลับ AF/MF", "Alih AF/MF", "AF·MF切換"
    },
    [ZVP_ZOOM_FUNC_PEAKING] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_PEAKING_S, ZVP_CUST_FID_PEAKING_M,
        "峰值", "Peaking", "Viền nét",
        "ピーキング", "พีคกิ้ง", "Peaking", "峰值對焦"
    },
    [ZVP_ZOOM_FUNC_ZEBRA] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_ZEBRA_S, ZVP_CUST_FID_ZEBRA_M,
        "斑马纹", "Zebra", "Sọc zebra",
        "ゼブラ表示", "ลายม้าลาย", "Zebra", "斑馬紋"
    },
    [ZVP_ZOOM_FUNC_EXP_MODE] = {
        0u, ZVP_ZOOM_SLOT_ONLY_AEL, ZVP_CUST_FID_SHOOT_MODE, ZVP_CUST_FID_SHOOT_MODE,
        "曝光模式P·A·S·M", "Exp Mode P/A/S/M", "Phơi sáng P/A/S/M",
        "露出モードP/A/S/M", "โหมดวัดแสง P/A/S/M", "Mode Eks P/A/S/M", "曝光模式P·A·S·M"
    },
    [ZVP_ZOOM_FUNC_REMOVED_C2] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "虚拟C2(已移除)", "Virtual C2 (removed)", "Phím C2 ảo (đã bỏ)",
        "仮想C2(廃止)", "C2 เสมือน (ลบแล้ว)", "C2 Virtual (dihapus)", "虛擬C2(已移除)"
    },
    [ZVP_ZOOM_FUNC_REMOVED_C3] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "虚拟C3(已移除)", "Virtual C3 (removed)", "Phím C3 ảo (đã bỏ)",
        "仮想C3(廃止)", "C3 เสมือน (ลบแล้ว)", "C3 Virtual (dihapus)", "虛擬C3(已移除)"
    },
    [ZVP_ZOOM_FUNC_DISABLE] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "变焦拨杆禁用", "Disable Lever", "Tắt cần zoom",
        "レバー無効", "ปิดก้านซูม", "Matikan Tuas", "停用變焦撥桿"
    },
    [ZVP_ZOOM_FUNC_SAFETY_SHUTTER] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "安全快门切换", "Safety Shutter", "Chớp an toàn",
        "安全シャッター切替", "ชัตเตอร์ปลอดภัย", "Rana Aman", "安全快門切換"
    },
    [ZVP_ZOOM_FUNC_LUT_DRAWER] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "滤镜抽屉", "Filter Drawer", "Ngăn lọc màu",
        "フィルタドロワー", "ลิ้นชักฟิลเตอร์", "Laci Filter", "濾鏡抽屜"
    },
    /* —— 原厂「自定义操作」高频功能（FuncID 见 include/zvp_abi.h）—— */
    [ZVP_ZOOM_FUNC_ISO] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_ISO, ZVP_CUST_FID_ISO,
        "ISO感光度", "ISO", "Độ nhạy ISO",
        "ISO感度", "ค่า ISO", "ISO", "ISO感光度"
    },
    [ZVP_ZOOM_FUNC_EXP_COMP] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_EXP_COMP, ZVP_CUST_FID_EXP_COMP,
        "曝光补偿", "Exposure Comp.", "Bù phơi sáng",
        "露出補正", "ชดเชยแสง", "Komp. Eksposur", "曝光補償"
    },
    [ZVP_ZOOM_FUNC_METERING] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_METERING, ZVP_CUST_FID_METERING,
        "测光模式", "Metering Mode", "Đo sáng",
        "測光モード", "โหมดวัดแสง", "Mode Metering", "測光模式"
    },
    [ZVP_ZOOM_FUNC_DRIVE_MODE] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_DRIVE_MODE, ZVP_CUST_FID_DRIVE_MODE,
        "驱动模式", "Drive Mode", "Chế độ chụp",
        "ドライブモード", "โหมดขับเคลื่อน", "Mode Drive", "驅動模式"
    },
    [ZVP_ZOOM_FUNC_CREATIVE_STYLE] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_CREATIVE_STYLE, ZVP_CUST_FID_CREATIVE_STYLE,
        "创意风格", "Creative Style", "Phong cách sáng tạo",
        "クリエイティブスタイル", "สไตล์สร้างสรรค์", "Gaya Kreatif", "創意風格"
    },
    [ZVP_ZOOM_FUNC_PICTURE_PROFILE] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_PICTURE_PROFILE, ZVP_CUST_FID_PICTURE_PROFILE,
        "图像配置文件", "Picture Profile", "Hồ sơ hình ảnh",
        "ピクチャープロファイル", "โปรไฟล์ภาพ", "Profil Gambar", "相片設定檔"
    },
    [ZVP_ZOOM_FUNC_FOCUS_MODE] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_FOCUS_MODE, ZVP_CUST_FID_FOCUS_MODE,
        "对焦模式", "Focus Mode", "Chế độ lấy nét",
        "フォーカスモード", "โหมดโฟกัส", "Mode Fokus", "對焦模式"
    },
    [ZVP_ZOOM_FUNC_FOCUS_AREA] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_FOCUS_AREA, ZVP_CUST_FID_FOCUS_AREA,
        "对焦区域", "Focus Area", "Vùng lấy nét",
        "フォーカスエリア", "พื้นที่โฟกัส", "Area Fokus", "對焦區域"
    },
    [ZVP_ZOOM_FUNC_FACE_DETECT] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_FACE_DETECT, ZVP_CUST_FID_FACE_DETECT,
        "人脸检测/笑脸", "Face/Smile Detect", "Nhận diện khuôn mặt",
        "顔/瞳検出", "ตรวจจับใบหน้า", "Deteksi Wajah", "人臉偵測/笑臉"
    },
    [ZVP_ZOOM_FUNC_SOFT_SKIN] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_SOFT_SKIN, ZVP_CUST_FID_SOFT_SKIN,
        "柔肤效果", "Soft Skin Effect", "Làm mịn da",
        "美肌効果", "ผิวนุ่มนวล", "Halus Kulit", "柔膚效果"
    },
    [ZVP_ZOOM_FUNC_PORTRAIT_FRAME] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_PORTRAIT_FRAME, ZVP_CUST_FID_PORTRAIT_FRAME,
        "肖像构图", "Portrait Framing", "Bố cục chân dung",
        "オートフレーミング", "จัดกรอบบุคคล", "Bingkai Potret", "肖像構圖"
    },
    [ZVP_ZOOM_FUNC_LOCK_ON_AF] = {
        0u, ZVP_ZOOM_SLOT_FLEX, ZVP_CUST_FID_LOCK_ON_AF, ZVP_CUST_FID_LOCK_ON_AF,
        "对象跟踪", "Lock-on AF", "Bám đuổi đối tượng",
        "トラッキングAF", "ติดตามวัตถุ AF", "Lacak AF", "物件追蹤"
    },
    /* 不占用任何原厂自定义键槽：拨杆事件在插件内部转为拨盘手势，原厂 setter 直接写曝光模式 */
    [ZVP_ZOOM_FUNC_MODE_DIAL] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "虚拟模式拨盘", "Virtual Mode Dial", "Vòng xoay chế độ ảo",
        "仮想モードダイヤル", "แป้นหมุนโหมดเสมือน", "Dial Mode Virtual", "虛擬模式轉盤"
    },
    /* 不占用任何原厂自定义键槽：纯插件姿势引导开关/切下一张 */
    [ZVP_ZOOM_FUNC_POSE_GUIDE] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "姿势引导", "Pose Guide", "Dáng mẫu",
        "ポーズガイド", "ไกด์ท่าโพส", "Panduan Pose", "姿勢引導"
    },
    /* 不占用任何原厂自定义键槽：纯插件手动 AWB 锁定切换 */
    [ZVP_ZOOM_FUNC_AWB_LOCK] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "AWB锁定", "AWB Lock", "Khóa AWB",
        "AWBロック", "ล็อก AWB", "Kunci AWB", "AWB鎖定"
    },
    /* no stock key slot: monitor-only False Color on/off */
    [ZVP_ZOOM_FUNC_FALSE_COLOR] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "伪色", "False Color", "Màu giả",
        "偽色", "สีหลอก", "False Color", "偽色"
    },
    /* 不占用任何原厂自定义键槽：纯插件电子手动对焦往远 / 往近 */
    [ZVP_ZOOM_FUNC_FOCUS_FAR] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "手动对焦·远", "MF Focus Far", "Lấy nét xa",
        "MF 遠距離", "ปรับโฟกัสไกล", "MF Fokus Jauh", "手動對焦·遠"
    },
    [ZVP_ZOOM_FUNC_FOCUS_NEAR] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "手动对焦·近", "MF Focus Near", "Lấy nét gần",
        "MF 近距離", "ปรับโฟกัสใกล้", "MF Fokus Dekat", "手動對焦·近"
    },
    [ZVP_ZOOM_FUNC_RACK_AB] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "A-B自动拉焦", "Rack Focus A<->B", "Chuyển nét A<->B",
        "A-B ラックフォーカス", "โฟกัส A<->B", "Rack Fokus A<->B", "A-B自動拉焦"
    },
    /* 不占用任何原厂自定义键槽：纯插件无线文件共享快捷启停 */
    [ZVP_ZOOM_FUNC_FILE_SHARE] = {
        0u, ZVP_ZOOM_SLOT_NONE, 0u, 0u,
        "文件共享", "File Share", "Chia sẻ Wi-Fi",
        "ファイル共有", "แชร์ไฟล์", "Berbagi File", "檔案共享"
    },
};

static bool zoom_func_needs_virtual_slot(zvp_zoom_func_t func)
{
    if ((uint32_t)func >= (uint32_t)ZVP_ZOOM_FUNC_COUNT) {
        return false;
    }
    zvp_zoom_slot_kind_t k = k_zoom_func_table[func].slot_kind;
    return k == ZVP_ZOOM_SLOT_FLEX ||
           k == ZVP_ZOOM_SLOT_PREF_AEL ||
           k == ZVP_ZOOM_SLOT_ONLY_AEL;
}

/* 申请一个空闲虚拟槽并写入 Backup FuncID。槽位用尽返回 -1（调用方应回退原厂默认）。 */
static int alloc_vslot(const zvp_zoom_func_meta_t *m,
                       zvp_zoom_slot_plan_t *plan,
                       uint32_t *out_kc)
{
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        if (plan->vslot_used & (uint8_t)(1u << i)) {
            continue;
        }
        plan->vslot_used |= (uint8_t)(1u << i);
        plan->vslot_still_fid[i] = m->still_fid;
        plan->vslot_movie_fid[i] = m->movie_fid;
        *out_kc = k_vslot_keycode[i];
        return i;
    }
    return -1;
}

void zvp_zoom_build_slot_plan(zvp_zoom_func_t w_func,
                              zvp_zoom_func_t t_func,
                              zvp_zoom_slot_plan_t *out_plan)
{
    if (!out_plan) {
        return;
    }
    memset(out_plan, 0, sizeof(*out_plan));

    if ((uint32_t)w_func >= (uint32_t)ZVP_ZOOM_FUNC_COUNT) {
        w_func = ZVP_ZOOM_FUNC_STOCK;
    }
    if ((uint32_t)t_func >= (uint32_t)ZVP_ZOOM_FUNC_COUNT) {
        t_func = ZVP_ZOOM_FUNC_STOCK;
    }

    const zvp_zoom_func_meta_t *mw = &k_zoom_func_table[w_func];
    const zvp_zoom_func_meta_t *mt = &k_zoom_func_table[t_func];

    if (mw->slot_kind == ZVP_ZOOM_SLOT_DIRECT) {
        out_plan->w_keycode = mw->direct_keycode;
    }
    if (mt->slot_kind == ZVP_ZOOM_SLOT_DIRECT) {
        out_plan->t_keycode = mt->direct_keycode;
    }

    bool w_virt = zoom_func_needs_virtual_slot(w_func);
    bool t_virt = zoom_func_needs_virtual_slot(t_func);
    if (!w_virt && !t_virt) {
        return;
    }

    /* 两端要同一个功能：共用一个虚拟槽，两端键码相同。 */
    if (w_virt && t_virt && w_func == t_func) {
        if (alloc_vslot(mw, out_plan, &out_plan->w_keycode) >= 0) {
            out_plan->t_keycode = out_plan->w_keycode;
        }
        return;
    }

    /* 其余情况：按需各占一个槽（最多 2 个，槽位充裕）。 */
    if (w_virt) {
        if (alloc_vslot(mw, out_plan, &out_plan->w_keycode) < 0) {
            out_plan->w_keycode = 0u;
        }
    }
    if (t_virt) {
        if (alloc_vslot(mt, out_plan, &out_plan->t_keycode) < 0) {
            out_plan->t_keycode = 0u;
        }
    }
}

/* 为同一个 FuncID 对找已有虚拟槽（复用）或分配空闲槽；无可用槽返回 0 */
static uint32_t find_or_alloc_fid_slot(zvp_zoom_slot_plan_t *plan,
                                       uint8_t still_fid, uint8_t movie_fid)
{
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        if ((plan->vslot_used & (uint8_t)(1u << i)) != 0u &&
            plan->vslot_still_fid[i] == still_fid &&
            plan->vslot_movie_fid[i] == movie_fid) {
            return k_vslot_keycode[i];
        }
    }
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        if ((plan->vslot_used & (uint8_t)(1u << i)) == 0u) {
            plan->vslot_used |= (uint8_t)(1u << i);
            plan->vslot_still_fid[i] = still_fid;
            plan->vslot_movie_fid[i] = movie_fid;
            return k_vslot_keycode[i];
        }
    }
    return 0u;
}

static bool stock_act_uses_func(uint16_t act, zvp_remap_stock_func_t f)
{
    return ZVP_RACT_KIND(act) == ZVP_RKIND_STOCK_FUNC &&
           (uint8_t)ZVP_RACT_VAL(act) == (uint8_t)f;
}

void zvp_zoom_build_slot_plan_keymap(zvp_zoom_func_t w_func,
                                     zvp_zoom_func_t t_func,
                                     const zvp_key_remap_cfg_t *keymap,
                                     zvp_zoom_slot_plan_t *out_plan)
{
    if (!out_plan) {
        return;
    }
    zvp_zoom_build_slot_plan(w_func, t_func, out_plan);
    memset(out_plan->remap_stock_kc, 0, sizeof(out_plan->remap_stock_kc));
    if (!keymap) {
        return;
    }
    for (int fi = 0; fi < (int)ZVP_RSF_COUNT; ++fi) {
        zvp_remap_stock_func_t f = (zvp_remap_stock_func_t)fi;
        bool used = false;
        for (int k = 0; k < (int)ZVP_RK_COUNT && !used; ++k) {
            used = stock_act_uses_func(keymap->keys[k].short_act, f) ||
                   stock_act_uses_func(keymap->keys[k].long_act, f);
        }
        if (keymap->combo_enabled != 0u) {
            for (int c = 0; c < (int)ZVP_COMBO_COUNT && !used; ++c) {
                used = stock_act_uses_func(keymap->combo_acts[c], f);
            }
        }
        if (!used) {
            continue;
        }
        uint32_t kc = 0u;
        if (zvp_ract_stock_needs_vslot(f)) {
            uint8_t sf = 0u, mf = 0u;
            if (zvp_ract_stock_vslot_fids(f, &sf, &mf)) {
                kc = find_or_alloc_fid_slot(out_plan, sf, mf);
            }
        } else {
            kc = zvp_ract_stock_keycode(zvp_ract_stock(f));
        }
        out_plan->remap_stock_kc[fi] = kc;
    }
}

bool zvp_input_keymap_stock_assignable(const zvp_input_state_t *st,
                                       zvp_remap_stock_func_t func)
{
    if (!st || (uint32_t)func >= (uint32_t)ZVP_RSF_COUNT) {
        return false;
    }
    if (!zvp_ract_stock_needs_vslot(func)) {
        return zvp_ract_stock_supported(func);
    }
    uint8_t sf = 0u, mf = 0u;
    if (!zvp_ract_stock_vslot_fids(func, &sf, &mf)) {
        return false;
    }
    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan_keymap(st->zoom_w_func, st->zoom_t_func,
                                    &st->remap_cfg, &plan);
    if (plan.remap_stock_kc[func] != 0u) {
        return true;
    }
    /* 变焦拨杆已占用同 FuncID 槽位时可直接复用 */
    zvp_zoom_slot_plan_t zplan;
    zvp_zoom_build_slot_plan(st->zoom_w_func, st->zoom_t_func, &zplan);
    for (int i = 0; i < ZVP_ZOOM_VSLOT_COUNT; ++i) {
        if ((zplan.vslot_used & (uint8_t)(1u << i)) != 0u &&
            zplan.vslot_still_fid[i] == sf && zplan.vslot_movie_fid[i] == mf) {
            return true;
        }
    }
    uint8_t full = (uint8_t)((1u << ZVP_ZOOM_VSLOT_COUNT) - 1u);
    return (plan.vslot_used & full) != full;
}

zvp_zoom_func_t zvp_zoom_migrate_removed_func(zvp_zoom_func_t func)
{
    if (func == ZVP_ZOOM_FUNC_EXP_MODE) {
        return ZVP_ZOOM_FUNC_MODE_DIAL;
    }
    if (func == ZVP_ZOOM_FUNC_REMOVED_C2 || func == ZVP_ZOOM_FUNC_REMOVED_C3) {
        return ZVP_ZOOM_FUNC_STOCK;
    }
    if ((uint32_t)func >= (uint32_t)ZVP_ZOOM_FUNC_COUNT) {
        return ZVP_ZOOM_FUNC_STOCK;
    }
    return func;
}

bool zvp_zoom_func_selectable(zvp_zoom_func_t func)
{
    if ((uint32_t)func >= (uint32_t)ZVP_ZOOM_FUNC_COUNT) {
        return false;
    }
    if (func == ZVP_ZOOM_FUNC_REMOVED_C2 || func == ZVP_ZOOM_FUNC_REMOVED_C3 ||
        func == ZVP_ZOOM_FUNC_EXP_MODE) {
        return false;
    }
    return k_zoom_func_table[func].slot_kind != ZVP_ZOOM_SLOT_NONE ||
           func == ZVP_ZOOM_FUNC_STOCK ||
           func == ZVP_ZOOM_FUNC_DISABLE ||
           func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER ||
           func == ZVP_ZOOM_FUNC_LUT_DRAWER ||
           func == ZVP_ZOOM_FUNC_MODE_DIAL ||
           func == ZVP_ZOOM_FUNC_POSE_GUIDE ||
           func == ZVP_ZOOM_FUNC_AWB_LOCK ||
           func == ZVP_ZOOM_FUNC_FALSE_COLOR ||
           func == ZVP_ZOOM_FUNC_FOCUS_FAR ||
           func == ZVP_ZOOM_FUNC_FOCUS_NEAR ||
           func == ZVP_ZOOM_FUNC_RACK_AB ||
           func == ZVP_ZOOM_FUNC_FILE_SHARE;
}

bool zvp_zoom_is_focus_func(zvp_zoom_func_t func)
{
    return func == ZVP_ZOOM_FUNC_FOCUS_FAR ||
           func == ZVP_ZOOM_FUNC_FOCUS_NEAR ||
           func == ZVP_ZOOM_FUNC_RACK_AB;
}

uint8_t zvp_input_clamp_zoom_focus_speed(uint8_t speed)
{
    return (speed <= 4u) ? speed : 1u;
}

void zvp_input_set_zoom_focus_speed(zvp_input_state_t *st, uint8_t speed)
{
    if (st) {
        st->zoom_focus_speed = zvp_input_clamp_zoom_focus_speed(speed);
    }
}

int zvp_zoom_focus_drive_speed_for_preset(uint8_t speed)
{
    switch (zvp_input_clamp_zoom_focus_speed(speed)) {
    case 0u:  return 0; /* 最慢 micro-step (~0.025 m^-1) */
    case 2u:
    case 3u:
    case 4u:  return 3; /* 标准/更快/极速 (全步进 ~0.200 m^-1，通过缩短间隔提速) */
    default:  return 2; /* 较慢 (~0.080 m^-1) */
    }
}

uint32_t zvp_zoom_focus_step_gap_ms(uint8_t speed)
{
    switch (zvp_input_clamp_zoom_focus_speed(speed)) {
    case 0u:  return 100u; /* Slowest */
    case 1u:  return 75u;  /* Slower */
    case 2u:  return 50u;  /* Normal */
    case 3u:  return 25u;  /* Faster */
    case 4u:  return 10u;  /* Fastest */
    default:  return 75u;
    }
}

uint32_t zvp_rack_step_gap_ms(uint8_t speed)
{
    /* Rack Focus 专用节拍：实机日志表明 <=20ms 会冲垮 0x4027 队列，55~280ms 稳定无丢步 */
    switch (zvp_input_clamp_zoom_focus_speed(speed)) {
    case 0u:  return 280u; /* Slowest */
    case 1u:  return 190u; /* Slower */
    case 2u:  return 130u; /* Normal */
    case 3u:  return 85u;  /* Faster */
    case 4u:  return 55u;  /* Fastest */
    default:  return 130u;
    }
}

int zvp_rack_eval_step(int32_t target_fd,
                       int32_t cur_fd,
                       int32_t start_fd,
                       uint8_t base_speed,
                       uint8_t *out_dir,
                       int *out_drv_spd)
{
    (void)base_speed;
    if (target_fd <= 0 || cur_fd <= 0) {
        return -1;
    }
    /* 实机验证 drv_spd=3 为各 E 卡口镜头最稳定可动步长（spd=0/2 在多款镜头末段易不动作） */
    const int drv = 3;
    const int32_t k_inf = 100000;

    if (target_fd >= k_inf) {
        if (cur_fd >= k_inf) {
            return 1;
        }
        if (out_dir) *out_dir = 1u; /* NEAR_TO_FAR */
        if (out_drv_spd) *out_drv_spd = drv;
        return 0;
    }

    if (cur_fd >= k_inf) {
        if (out_dir) *out_dir = 2u; /* FAR_TO_NEAR */
        if (out_drv_spd) *out_drv_spd = drv;
        return 0;
    }

    int32_t tol = target_fd / 100;
    if (tol < 5) tol = 5;
    if (tol > 50) tol = 50;

    bool moving_far = (start_fd > 0 && start_fd < k_inf)
                          ? (target_fd >= start_fd)
                          : (target_fd >= cur_fd);
    if (moving_far) {
        if (cur_fd >= target_fd - tol) {
            return 1;
        }
    } else {
        if (cur_fd <= target_fd + tol) {
            return 1;
        }
    }

    if (out_dir) *out_dir = (target_fd > cur_fd) ? 1u : 2u;
    if (out_drv_spd) *out_drv_spd = drv;
    return 0;
}

const char *zvp_zoom_focus_speed_label(uint8_t speed, zvp_label_lang_t lang)
{
    static const char *const k_spd[5][7] = {
        { "Slowest", "最慢", "Chậm nhất",  "最低速",   "ช้าที่สุด",  "Paling Lambat", "最慢" },
        { "Slower",  "较慢", "Chậm hơn",   "より遅く", "ช้าลง",     "Lebih Lambat",  "較慢" },
        { "Normal",  "标准", "Thường",     "標準",     "ปกติ",      "Normal",        "標準" },
        { "Faster",  "更快", "Nhanh hơn",  "より速く", "เร็วขึ้น",  "Lebih Cepat",   "更快" },
        { "Fastest", "极速", "Nhanh nhất", "最高速",   "เร็วที่สุด", "Tercepat",      "極速" },
    };
    uint8_t s = zvp_input_clamp_zoom_focus_speed(speed);
    uint32_t li = ((uint32_t)lang <= (uint32_t)ZVP_LABEL_TW) ? (uint32_t)lang : 0u;
    return k_spd[s][li];
}

zvp_zoom_func_t zvp_zoom_migrate_v5_func(uint8_t old_v5)
{
    switch (old_v5) {
    case 0:  return ZVP_ZOOM_FUNC_STOCK;
    case 1:  return ZVP_ZOOM_FUNC_EXP_FOCUS;
    case 3:  return ZVP_ZOOM_FUNC_WB;
    case 4:  return ZVP_ZOOM_FUNC_AEL;
    case 5:  return ZVP_ZOOM_FUNC_AF_MF;
    case 8:  return ZVP_ZOOM_FUNC_PEAKING;
    case 9:  return ZVP_ZOOM_FUNC_ZEBRA;
    case 11: return ZVP_ZOOM_FUNC_MODE_DIAL;
    case 12: return ZVP_ZOOM_FUNC_STOCK; /* 原虚拟C2：槽位不存在，已删除 */
    case 13: return ZVP_ZOOM_FUNC_STOCK; /* 原虚拟C3：槽位不存在，已删除 */
    case 14: return ZVP_ZOOM_FUNC_DISABLE;
    default: return ZVP_ZOOM_FUNC_STOCK; /* 已删除的 ISO/ExpComp/Drive/DISP 自动回退默认 */
    }
}

void zvp_input_set_zoom_map(zvp_input_state_t *st, zvp_zoom_func_t w_func, zvp_zoom_func_t t_func)
{
    if (!st) {
        return;
    }
    /* 旧 prefs 里可能存着已删除的 8/9（虚拟C2/C3）或已替换的 7（曝光模式），这里统一自动迁移 */
    st->zoom_w_func = zvp_zoom_migrate_removed_func(w_func);
    st->zoom_t_func = zvp_zoom_migrate_removed_func(t_func);
    st->zoom_w_is_down = false;
    st->zoom_t_is_down = false;
    __atomic_store_n(&st->zoom_focus_far_held, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&st->zoom_focus_near_held, 0u, __ATOMIC_RELEASE);
}

void zvp_input_select_zoom_func(zvp_input_state_t *st, bool is_w, zvp_zoom_func_t func)
{
    if (!st) {
        return;
    }
    zvp_zoom_func_t w = is_w ? func : st->zoom_w_func;
    zvp_zoom_func_t t = is_w ? st->zoom_t_func : func;
    zvp_input_set_zoom_map(st, w, t);
}

void zvp_input_set_mode_dial_ready(zvp_input_state_t *st, bool ready)
{
    if (st) {
        st->mode_dial_ready = ready;
    }
}

/* The center key reaches createEvent directly. Only that callback may
 * replay a tap. The UI tick and release race to claim a hold exactly once. */
enum { CENTER_IDLE, CENTER_PENDING, CENTER_OWNED };

void zvp_input_set_center_ready(zvp_input_state_t *st, bool ready)
{
    __atomic_store_n(&st->dial_center_ready, ready, __ATOMIC_RELEASE);
    if (!ready) {
        uint32_t pending = CENTER_PENDING;
        (void)__atomic_compare_exchange_n(&st->center_hold, &pending, CENTER_OWNED, false,
                                          __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
}

bool zvp_input_center_pending(const zvp_input_state_t *st)
{
    return __atomic_load_n(&st->center_hold, __ATOMIC_ACQUIRE) == CENTER_PENDING;
}

static bool center_due(const zvp_input_state_t *st, uint64_t now_ms)
{
    uint32_t start = __atomic_load_n(&st->center_started_ms, __ATOMIC_RELAXED);
    uint32_t elapsed = (uint32_t)now_ms - start;
    return elapsed >= ZVP_DIAL_CENTER_HOLD_MS && elapsed < 0x80000000u;
}

bool zvp_input_center_tick(zvp_input_state_t *st, uint64_t now_ms)
{
    if (!zvp_input_center_pending(st) || !center_due(st, now_ms)) return false;
    uint32_t pending = CENTER_PENDING;
    return __atomic_compare_exchange_n(&st->center_hold, &pending, CENTER_OWNED, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&st->dial_center_ready, __ATOMIC_ACQUIRE);
}

zvp_center_action_t zvp_input_center_event(zvp_input_state_t *st, uint32_t event, uint64_t now_ms)
{
    uint32_t state = __atomic_load_n(&st->center_hold, __ATOMIC_ACQUIRE);
    if (event == ZVP_EV_ENTER_PRESS) {
        if (state != CENTER_IDLE) return ZVP_CENTER_CONSUME;
        if (!__atomic_load_n(&st->dial_center_ready, __ATOMIC_ACQUIRE) ||
            st->menu_visible || st->lut_drawer_open || st->mode_dial_visible ||
            st->mode_dial_enter_owned || st->mode_dial_w.down || st->mode_dial_t.down) return ZVP_CENTER_PASS;
        __atomic_store_n(&st->center_started_ms, (uint32_t)now_ms, __ATOMIC_RELAXED);
        __atomic_store_n(&st->center_hold, CENTER_PENDING, __ATOMIC_RELEASE);
        return ZVP_CENTER_CONSUME;
    }
    if (state == CENTER_IDLE) return ZVP_CENTER_PASS;
    if (event == (ZVP_KEY_ENTER | 4u)) return ZVP_CENTER_CONSUME;
    if (event != ZVP_EV_ENTER_RELEASE) return ZVP_CENTER_PASS;
    state = __atomic_exchange_n(&st->center_hold, CENTER_IDLE, __ATOMIC_ACQ_REL);
    if (state != CENTER_PENDING || !__atomic_load_n(&st->dial_center_ready, __ATOMIC_ACQUIRE) ||
        st->menu_visible || st->mode_dial_visible) return ZVP_CENTER_CONSUME;
    return center_due(st, now_ms) ? ZVP_CENTER_OPEN : ZVP_CENTER_REPLAY;
}

bool zvp_input_owns_wheel(const zvp_input_state_t *st, uint32_t keycode)
{
    return st && zvp_input_is_dial_keycode(keycode) &&
           __atomic_load_n(&st->dial_wheel_active, __ATOMIC_ACQUIRE) && !st->menu_visible;
}

/* In a center-key session only the top dial selects PP. Raw pulses and
 * direction events share the same base code in both display orientations. */
bool zvp_input_dial_is_pp(uint32_t keycode)
{
    uint32_t base = keycode & ~15u;
    return base == ZVP_KEY_DIAL_TOP || base == ZVP_KEY_DIAL_TOP_R180;
}

int zvp_input_wheel_step(uint32_t event, int32_t speed)
{
    if (!zvp_input_is_dial_keycode(event & ~15u)) return 0;
    /* callback_dial_signed_speed emits one event per nonzero w2. The body
     * reports e.g. +22, 0 for one click. The magnitude is not a click count. */
    switch (event & 15u) {
    case 0u: return (speed > 0) - (speed < 0);
    case 10u: return 1;
    case 11u: return -1;
    default: return 0;
    }
}

void zvp_input_set_mode_dial_visible(zvp_input_state_t *st, bool visible)
{
    if (st) {
        st->mode_dial_visible = visible;
    }
}

void zvp_input_set_mode_dial_applying(zvp_input_state_t *st, bool applying)
{
    if (st) {
        st->mode_dial_applying = applying;
    }
}

bool zvp_input_is_zoom_keycode(uint32_t keycode)
{
    return keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX ||
           keycode == ZVP_KEY_ZOOM_T || keycode == ZVP_KEY_ZOOM_T_AUX;
}

uint32_t zvp_zoom_func_target_keycode(const zvp_input_state_t *st, bool is_w)
{
    if (!st) {
        return 0u;
    }
    zvp_zoom_slot_plan_t plan;
    zvp_zoom_build_slot_plan(st->zoom_w_func, st->zoom_t_func, &plan);
    return is_w ? plan.w_keycode : plan.t_keycode;
}

const char *zvp_zoom_func_label(zvp_zoom_func_t func, zvp_label_lang_t lang)
{
    if ((uint32_t)func >= (uint32_t)ZVP_ZOOM_FUNC_COUNT) {
        func = ZVP_ZOOM_FUNC_STOCK;
    }
    switch (lang) {
    case ZVP_LABEL_ZH: return k_zoom_func_table[func].zh;
    case ZVP_LABEL_VI: return k_zoom_func_table[func].vi;
    case ZVP_LABEL_JA: return k_zoom_func_table[func].ja;
    case ZVP_LABEL_TH: return k_zoom_func_table[func].th;
    case ZVP_LABEL_ID: return k_zoom_func_table[func].id;
    case ZVP_LABEL_TW: return k_zoom_func_table[func].tw;
    case ZVP_LABEL_EN:
    default:           return k_zoom_func_table[func].en;
    }
}

void zvp_input_set_c1_mode(zvp_input_state_t *st, zvp_c1_mode_t mode)
{
    if (!st) {
        return;
    }
    st->c1_mode = mode;
    st->c1_is_down = false;
    st->c1_long_fired = false;
    st->c1_suppress_aux_up = false;
}

void zvp_input_set_safety_hotkey(zvp_input_state_t *st, uint8_t hk)
{
    if (!st) {
        return;
    }
    st->safety_hotkey = hk;
    st->del_is_down = false;
    st->del_long_fired = false;
    st->del_press_ms = 0u;
    st->fn_last_tap_ms = 0u;
}

void zvp_input_set_auto_flip(zvp_input_state_t *st, bool enable)
{
    if (st) {
        st->auto_flip = enable;
    }
}

void zvp_input_update_flip(zvp_input_state_t *st, bool is_flipped)
{
    if (st) {
        st->hw_flipped = is_flipped;
    }
}

bool zvp_input_is_ui_rotated_180(const zvp_input_state_t *st)
{
    return st && st->auto_flip && st->hw_flipped;
}

void zvp_input_set_edge_swipe_enabled(zvp_input_state_t *st, bool enable)
{
    if (st) {
        st->edge_swipe_enabled = enable;
    }
}

void zvp_input_set_pose_edge_swipe_enabled(zvp_input_state_t *st, bool enable)
{
    if (st) {
        st->pose_edge_swipe_enabled = enable;
    }
}

void zvp_input_set_pose_runtime_flags(zvp_input_state_t *st,
                                      bool active,
                                      bool rocker_switch_enabled,
                                      bool param_fade_enabled)
{
    if (!st) {
        return;
    }
    st->pose_active = active;
    st->pose_rocker_switch_enabled = rocker_switch_enabled;
    st->pose_param_fade_enabled = param_fade_enabled;
}

void zvp_input_set_fn_long_mode(zvp_input_state_t *st, zvp_fn_long_mode_t mode)
{
    if (!st) {
        return;
    }
    if ((uint32_t)mode >= (uint32_t)ZVP_FN_LONG_COUNT) {
        mode = ZVP_FN_LONG_OFF;
    }
#if !ZVP_FEAT_PALETTE
    if (mode == ZVP_FN_LONG_PALETTE) {
        mode = ZVP_FN_LONG_OFF;
    }
#endif
#if !ZVP_FEAT_LUT
    if (mode == ZVP_FN_LONG_LUT) {
        mode = ZVP_FN_LONG_OFF;
    }
#endif
#if !ZVP_FEAT_FILE_SHARE
    if (mode == ZVP_FN_LONG_FILE_SHARE) {
        mode = ZVP_FN_LONG_OFF;
    }
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (mode == ZVP_FN_LONG_POSE_GUIDE) {
        mode = ZVP_FN_LONG_OFF;
    }
#endif
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (mode == ZVP_FN_LONG_SAFETY) {
        mode = ZVP_FN_LONG_OFF;
    }
#endif
#if !ZVP_FEAT_REC_LOCK
    if (mode == ZVP_FN_LONG_AWB_LOCK) {
        mode = ZVP_FN_LONG_OFF;
    }
#endif
    st->fn_long_mode = mode;
    st->fn_long_enabled = (mode != ZVP_FN_LONG_OFF);
}

void zvp_input_set_fn_long_enabled(zvp_input_state_t *st, bool enable)
{
    zvp_input_set_fn_long_mode(st, enable ? ZVP_FN_LONG_PALETTE : ZVP_FN_LONG_OFF);
}

void zvp_input_set_sq_action(zvp_input_state_t *st, zvp_sq_action_t action)
{
    if (!st) {
        return;
    }
    if ((uint32_t)action >= (uint32_t)ZVP_SQ_ACTION_COUNT) {
        action = ZVP_SQ_ACTION_OFF;
    }
#if !ZVP_FEAT_FILE_SHARE
    if (action == ZVP_SQ_ACTION_FILE_SHARE) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_LUT
    if (action == ZVP_SQ_ACTION_LUT_DRAWER) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_PALETTE
    if (action == ZVP_SQ_ACTION_PALETTE) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (action == ZVP_SQ_ACTION_POSE_GUIDE) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (action == ZVP_SQ_ACTION_SAFETY) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_REC_LOCK
    if (action == ZVP_SQ_ACTION_AWB_LOCK) action = ZVP_SQ_ACTION_OFF;
#endif
    st->sq_action = action;
    st->skip_sq_enabled = (action != ZVP_SQ_ACTION_OFF);
}

void zvp_input_set_del_action(zvp_input_state_t *st, zvp_sq_action_t action)
{
    if (!st) return;
    if (action == ZVP_SQ_ACTION_SKIP || (uint32_t)action >= (uint32_t)ZVP_SQ_ACTION_COUNT) {
        action = ZVP_SQ_ACTION_OFF;
    }
#if !ZVP_FEAT_FILE_SHARE
    if (action == ZVP_SQ_ACTION_FILE_SHARE) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_LUT
    if (action == ZVP_SQ_ACTION_LUT_DRAWER) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_PALETTE
    if (action == ZVP_SQ_ACTION_PALETTE) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (action == ZVP_SQ_ACTION_POSE_GUIDE) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (action == ZVP_SQ_ACTION_SAFETY) action = ZVP_SQ_ACTION_OFF;
#endif
#if !ZVP_FEAT_REC_LOCK
    if (action == ZVP_SQ_ACTION_AWB_LOCK) action = ZVP_SQ_ACTION_OFF;
#endif
    st->del_action = action;
}

void zvp_input_set_skip_sq_enabled(zvp_input_state_t *st, bool enable)
{
    zvp_input_set_sq_action(st, enable ? ZVP_SQ_ACTION_SKIP : ZVP_SQ_ACTION_OFF);
}

uint8_t zvp_input_remap_shooting_mode(bool skip_sq_enabled,
                                      uint8_t cur_mode,
                                      uint8_t *out_category_fixup,
                                      bool *out_need_fixup)
{
    (void)skip_sq_enabled;
    if (out_need_fixup) {
        *out_need_fixup = false;
    }
    if (out_category_fixup) {
        *out_category_fixup = 0u;
    }
    /* Issue #115：不再在 changeShootingMode 内直接改写 1 -> 2 或预写 0x01071D27；
     * 该函数仅为接口/单测兼容保留，跳过逻辑改由 zvp_entry.c 的两阶段钩子完成。 */
    return cur_mode;
}

bool zvp_input_skip_sq_should_arm(bool skip_sq_enabled, uint8_t cur_mode)
{
    /* 仅在录像态 (cur_mode == 1) 需要把原厂 录像->S&Q 重定向为 录像->拍照 */
    return skip_sq_enabled && cur_mode == 1u;
}

bool zvp_input_skip_sq_pending_valid(bool skip_sq_enabled, bool armed,
                                     uint64_t armed_ms, uint64_t now_ms,
                                     uint32_t window_ms)
{
    if (!skip_sq_enabled || !armed || now_ms < armed_ms) {
        return false;
    }
    return (now_ms - armed_ms) <= (uint64_t)window_ms;
}

void zvp_input_set_lut_drawer_open(zvp_input_state_t *st, bool open)
{
    if (!st) {
        return;
    }
    st->lut_drawer_open = open;
    if (open) {
        st->menu_visible = false;
    } else {
        st->lut_ruler_active = false;
        st->drawer_swipe_watch_active = false;
    }
}

void zvp_input_set_lut_ruler_active(zvp_input_state_t *st, bool active)
{
    if (st) {
        st->lut_ruler_active = active;
    }
}

bool zvp_input_can_open_lut_drawer(const zvp_input_state_t *st)
{
#if ZVP_FEAT_LUT
    return st && st->edge_swipe_enabled &&
           !st->menu_visible && !st->lut_drawer_open &&
           !st->playback_active && !st->native_ui_open &&
           !st->mode_dial_visible && !st->mode_dial_applying;
#else
    (void)st;
    return false;
#endif
}

bool zvp_input_can_toggle_pose_edge(const zvp_input_state_t *st)
{
#if ZVP_FEAT_POSE_GUIDE
    return st && st->pose_edge_swipe_enabled &&
           !st->menu_visible && !st->lut_drawer_open &&
           !st->playback_active && !st->native_ui_open &&
           !st->mode_dial_visible && !st->extra_floats[6].visible;
#else
    (void)st;
    return false;
#endif
}

/* 通用长按判别状态机：>=500ms 触发 toggle_act 并吞掉事件；<500ms 松手回放暂扣事件 */
static uint32_t process_long_press_key(bool *io_is_down,
                                       bool *io_long_fired,
                                       uint64_t *io_press_ms,
                                       bool *opt_suppress_aux_up,
                                       bool menu_visible,
                                       bool is_press,
                                       uint64_t now_ms,
                                       uint32_t toggle_act,
                                       uint32_t defer_act,
                                       uint32_t replay_act)
{
    if (is_press) {
        if (!*io_is_down) {
            *io_is_down = true;
            *io_long_fired = false;
            if (opt_suppress_aux_up) {
                *opt_suppress_aux_up = false;
            }
            *io_press_ms = now_ms;
            return menu_visible ? ZVP_ACT_CONSUME_SYS : (defer_act | ZVP_ACT_CONSUME_SYS);
        }
        if (!*io_long_fired && (now_ms - *io_press_ms) >= ZVP_C1_LONG_PRESS_MS) {
            *io_long_fired = true;
            return toggle_act | ZVP_ACT_CONSUME_SYS;
        }
        return ZVP_ACT_CONSUME_SYS;
    }

    bool fired = *io_long_fired;
    uint64_t held = now_ms - *io_press_ms;
    bool was_down = *io_is_down;
    *io_is_down = false;
    *io_long_fired = false;

    if (fired) {
        if (opt_suppress_aux_up) *opt_suppress_aux_up = true;
        return ZVP_ACT_CONSUME_SYS;
    }
    if (was_down && held >= ZVP_C1_LONG_PRESS_MS) {
        if (opt_suppress_aux_up) *opt_suppress_aux_up = true;
        return toggle_act | ZVP_ACT_CONSUME_SYS;
    }
    if (menu_visible) {
        if (opt_suppress_aux_up) *opt_suppress_aux_up = true;
        return ZVP_ACT_CONSUME_SYS;
    }
    return was_down ? replay_act : ZVP_ACT_NONE;
}

bool zvp_input_is_power_keycode(uint32_t keycode)
{
    return (keycode & 0xFFFFFFF0u) == ZVP_KEY_POWER;
}

bool zvp_input_is_sensor_noise_keycode(uint32_t keycode)
{
    /* 0x150780c0 / 0x15078300 等为电子水平仪/机身姿态传感器事件，非用户按键 */
    return (keycode & 0xFFFF8000u) == 0x15078000u;
}

bool zvp_input_step_power_state(volatile bool *io_power_off_seen,
                                uint32_t keycode,
                                uint32_t w2)
{
    if (!io_power_off_seen) {
        return false;
    }
    if (zvp_input_is_power_keycode(keycode)) {
        if (w2 != 0u) {
            __atomic_store_n(io_power_off_seen, true, __ATOMIC_RELEASE);
            return false;
        }
        __atomic_store_n(io_power_off_seen, false, __ATOMIC_RELEASE);
        return true;
    }
    if (__atomic_load_n(io_power_off_seen, __ATOMIC_ACQUIRE) &&
        keycode != 0u &&
        !zvp_input_is_sensor_noise_keycode(keycode)) {
        __atomic_store_n(io_power_off_seen, false, __ATOMIC_RELEASE);
        return true;
    }
    return false;
}

bool zvp_input_clear_suspend_on_input(volatile bool *io_suspend_active,
                                      uint32_t keycode,
                                      uint32_t w2)
{
    if (!io_suspend_active || !__atomic_load_n(io_suspend_active, __ATOMIC_ACQUIRE)) {
        return false;
    }
    if (zvp_input_is_power_keycode(keycode)) {
        if (w2 != 0u) {
            return false;
        }
        return __atomic_exchange_n(io_suspend_active, false, __ATOMIC_ACQ_REL);
    }
    if (keycode != 0u && !zvp_input_is_sensor_noise_keycode(keycode)) {
        return __atomic_exchange_n(io_suspend_active, false, __ATOMIC_ACQ_REL);
    }
    return false;
}

static bool is_passthrough_hw_key(uint32_t keycode)
{
    /* 快门半按/全按与电源关机开关（覆盖 0x15010010..0x1501001F）在任何状态下直通原厂 */
    return zvp_input_is_power_keycode(keycode) ||
           keycode == 0x15010020u || keycode == 0x15010030u ||
           keycode == 0x15010230u || keycode == 0x15010290u;
}

static uint32_t menu_fallback_action(uint32_t keycode)
{
    if (is_passthrough_hw_key(keycode)) {
        return ZVP_ACT_NONE;
    }
    if ((keycode & 0xFFFF0000u) == 0x15010000u ||
        (keycode & 0xFFFF0000u) == 0x15020000u ||
        (keycode & 0xFFFF0000u) == 0x15030000u) {
        return ZVP_ACT_CONSUME_SYS;
    }
    return ZVP_ACT_NONE;
}

#if ZVP_FEAT_ZOOM_LEVER
static bool zoom_func_is_enabled(zvp_zoom_func_t func)
{
#if !ZVP_FEAT_SAFETY_SHUTTER
    if (func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER) {
        return false;
    }
#endif
#if !ZVP_FEAT_LUT
    if (func == ZVP_ZOOM_FUNC_LUT_DRAWER) {
        return false;
    }
#endif
#if !ZVP_FEAT_POSE_GUIDE
    if (func == ZVP_ZOOM_FUNC_POSE_GUIDE) {
        return false;
    }
#endif
#if !ZVP_FEAT_REC_LOCK
    if (func == ZVP_ZOOM_FUNC_AWB_LOCK) {
        return false;
    }
#endif
#if !ZVP_FEAT_FILE_SHARE
    if (func == ZVP_ZOOM_FUNC_FILE_SHARE) {
        return false;
    }
#endif
#if !ZVP_FEAT_COLOR_CAL
    if (func == ZVP_ZOOM_FUNC_FALSE_COLOR) {
        return false;
    }
#endif
    return (uint32_t)func < (uint32_t)ZVP_ZOOM_FUNC_COUNT;
}

static void sync_zoom_focus_hold_flags(zvp_input_state_t *st)
{
    bool far_down = (st->zoom_w_is_down && st->zoom_w_func == ZVP_ZOOM_FUNC_FOCUS_FAR) ||
                    (st->zoom_t_is_down && st->zoom_t_func == ZVP_ZOOM_FUNC_FOCUS_FAR);
    bool near_down = (st->zoom_w_is_down && st->zoom_w_func == ZVP_ZOOM_FUNC_FOCUS_NEAR) ||
                     (st->zoom_t_is_down && st->zoom_t_func == ZVP_ZOOM_FUNC_FOCUS_NEAR);
    __atomic_store_n(&st->zoom_focus_far_held, far_down ? 1u : 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&st->zoom_focus_near_held, near_down ? 1u : 0u, __ATOMIC_RELEASE);
}

/* 统一处理变焦拨杆 W / T 端的主包与 +4 伴生辅包，并过滤连发抖动 */
static uint32_t process_zoom_lever_key(zvp_input_state_t *st,
                                       zvp_zoom_func_t func,
                                       bool *io_is_down,
                                       bool is_aux,
                                       bool is_press,
                                       uint32_t remap_act)
{
    if (st->menu_visible) {
        *io_is_down = false;
        sync_zoom_focus_hold_flags(st);
        return ZVP_ACT_CONSUME_SYS;
    }
    if (st->lut_drawer_open && func != ZVP_ZOOM_FUNC_LUT_DRAWER) {
        *io_is_down = false;
        sync_zoom_focus_hold_flags(st);
        return ZVP_ACT_CONSUME_SYS;
    }
    if (!zoom_func_is_enabled(func) || func == ZVP_ZOOM_FUNC_STOCK ||
        func == ZVP_ZOOM_FUNC_MODE_DIAL) {
        *io_is_down = false;
        sync_zoom_focus_hold_flags(st);
        return ZVP_ACT_NONE;
    }
    /* 回放界面中全部自定义模式（含禁用）均恢复原厂照片放大与缩略图索引功能 */
    if (st->playback_active) {
        *io_is_down = false;
        sync_zoom_focus_hold_flags(st);
        return ZVP_ACT_NONE;
    }
    if (func == ZVP_ZOOM_FUNC_DISABLE) {
        *io_is_down = false;
        sync_zoom_focus_hold_flags(st);
        return ZVP_ACT_CONSUME_SYS;
    }
    if (is_aux) {
        return ZVP_ACT_CONSUME_SYS;
    }
    if (is_press) {
        if (!*io_is_down) {
            *io_is_down = true;
            if (func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER) {
                return ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_LUT_DRAWER) {
                if (st->lut_drawer_open) {
                    st->lut_drawer_open = false;
                    st->lut_ruler_active = false;
                    return ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS;
                }
                if (zvp_input_can_open_lut_drawer(st)) {
                    st->lut_drawer_open = true;
                    return ZVP_ACT_TOGGLE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS;
                }
                return ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_POSE_GUIDE) {
                return ZVP_ACT_CYCLE_POSE_GUIDE | ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_AWB_LOCK) {
                __atomic_add_fetch(&st->awb_lock_toggle_seq, 1u, __ATOMIC_RELEASE);
                return ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_FILE_SHARE) {
                __atomic_add_fetch(&st->share_toggle_seq, 1u, __ATOMIC_RELEASE);
                return ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_FALSE_COLOR) {
                __atomic_add_fetch(&st->false_color_toggle_seq, 1u, __ATOMIC_RELEASE);
                return ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_FOCUS_FAR) {
                __atomic_add_fetch(&st->zoom_focus_far_req_seq, 1u, __ATOMIC_RELEASE);
                sync_zoom_focus_hold_flags(st);
                return ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_FOCUS_NEAR) {
                __atomic_add_fetch(&st->zoom_focus_near_req_seq, 1u, __ATOMIC_RELEASE);
                sync_zoom_focus_hold_flags(st);
                return ZVP_ACT_CONSUME_SYS;
            }
            if (func == ZVP_ZOOM_FUNC_RACK_AB) {
                __atomic_add_fetch(&st->zoom_rack_toggle_seq, 1u, __ATOMIC_RELEASE);
                return ZVP_ACT_CONSUME_SYS;
            }
            return remap_act | ZVP_ACT_CONSUME_SYS;
        }
        return ZVP_ACT_CONSUME_SYS;
    }
    if (*io_is_down) {
        *io_is_down = false;
        sync_zoom_focus_hold_flags(st);
        if (func == ZVP_ZOOM_FUNC_SAFETY_SHUTTER ||
            func == ZVP_ZOOM_FUNC_LUT_DRAWER ||
            func == ZVP_ZOOM_FUNC_POSE_GUIDE ||
            func == ZVP_ZOOM_FUNC_AWB_LOCK ||
            func == ZVP_ZOOM_FUNC_FILE_SHARE ||
            func == ZVP_ZOOM_FUNC_FALSE_COLOR ||
            func == ZVP_ZOOM_FUNC_FOCUS_FAR ||
            func == ZVP_ZOOM_FUNC_FOCUS_NEAR ||
            func == ZVP_ZOOM_FUNC_RACK_AB) {
            return ZVP_ACT_CONSUME_SYS;
        }
        return remap_act | ZVP_ACT_CONSUME_SYS;
    }
    return ZVP_ACT_CONSUME_SYS;
}

static uint32_t process_mode_dial_lever_key(zvp_mode_dial_lever_t *lever,
                                           bool ready, bool is_aux,
                                           bool is_press, bool ccw)
{
    if (is_aux) {
        if (is_press && !lever->aux_down) {
            lever->aux_owned = lever->down ? lever->owned : ready;
        }
        lever->aux_down = is_press;
        return lever->aux_owned ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_NONE;
    }

    /* Latch ownership for both edges, including across context changes. */
    if (is_press && !lever->down) {
        lever->owned = ready && (!lever->aux_down || lever->aux_owned);
        if (lever->owned) {
            lever->aux_owned = true;
            lever->ccw = ccw;
        }
    }
    bool edge = lever->down != is_press;
    lever->down = is_press;
    if (lever->owned) {
        uint32_t act = lever->ccw ? ZVP_ACT_MODE_DIAL_W : ZVP_ACT_MODE_DIAL_T;
        return ZVP_ACT_CONSUME_SYS | (edge ? act : ZVP_ACT_NONE);
    }
    return ready && !is_press && !edge ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_NONE;
}

/* 按下在拨盘可见时被接管，则其连发与松开也吞掉，避免原厂只收到半个按键 */
static uint32_t process_owned_dial_key(bool *io_owned, bool visible, bool is_press,
                                       uint32_t press_act)
{
    if (is_press) {
        if (*io_owned) {
            return ZVP_ACT_CONSUME_SYS;
        }
        if (!visible) {
            return ZVP_ACT_NONE;
        }
        *io_owned = true;
        return press_act | ZVP_ACT_CONSUME_SYS;
    }
    if (*io_owned) {
        *io_owned = false;
        return ZVP_ACT_CONSUME_SYS;
    }
    return ZVP_ACT_NONE;
}

/* 菜单关闭、拨盘浮层可见：中心键确认，MENU 取消，半按/全按快门取消后照常透传给相机。
 * 确认后写入仍在后台进行时，中心键与 MENU 照旧被吞掉（确认与取消此时都不起作用）。 */
static uint32_t process_mode_dial_overlay_key(zvp_input_state_t *st, uint32_t keycode,
                                              bool is_press)
{
    const bool owns = st->mode_dial_visible || st->mode_dial_applying;
    switch (keycode) {
    case ZVP_KEY_ENTER:
    case ZVP_KEY_LEGACY_ENTER:
        return process_owned_dial_key(&st->mode_dial_enter_owned, owns,
                                      is_press, ZVP_ACT_MODE_DIAL_CONFIRM);
    case ZVP_KEY_MENU:
    case ZVP_KEY_LEGACY_MENU:
        return process_owned_dial_key(&st->mode_dial_menu_owned, owns,
                                      is_press, ZVP_ACT_MODE_DIAL_CANCEL);
    case 0x15010020u: /* S1 半按 */
    case 0x15010030u: /* S2 全按 */
    case 0x15010230u:
    case 0x15010290u:
        return (is_press && st->mode_dial_visible) ? ZVP_ACT_MODE_DIAL_CANCEL : ZVP_ACT_NONE;
    default:
        return ZVP_ACT_NONE;
    }
}
#endif /* ZVP_FEAT_ZOOM_LEVER */

#if ZVP_FEAT_POSE_GUIDE
/* 姿势引导激活态下 W/T 变焦拨杆无冲突临时接管（选项A：W=上一条, T=下一条）。
 * 按下时锁存所有权，确保同一侧主包/+4辅包的松开成对吃尽，关闭线稿瞬间毫秒归还原 W/T 功能。 */
static bool process_pose_rocker_key(zvp_input_state_t *st,
                                    bool is_w,
                                    bool is_aux,
                                    bool is_press)
{
    bool *p_down      = is_w ? &st->pose_w_down      : &st->pose_t_down;
    bool *p_owned     = is_w ? &st->pose_w_owned     : &st->pose_t_owned;
    bool *p_aux_owned = is_w ? &st->pose_w_aux_owned : &st->pose_t_aux_owned;
    bool takeover = st->pose_active && st->pose_rocker_switch_enabled &&
                    !st->menu_visible && !st->lut_drawer_open &&
                    !st->playback_active && !st->native_ui_open &&
                    !st->mode_dial_visible && !st->mode_dial_applying;
    if (is_aux) {
        if (is_press) {
            *p_aux_owned = *p_down ? *p_owned : takeover;
            return *p_aux_owned;
        }
        bool was = *p_aux_owned;
        *p_aux_owned = false;
        return was;
    }
    if (is_press) {
        if (!*p_down) {
            *p_down = true;
            *p_owned = takeover;
            if (*p_owned) {
                *p_aux_owned = true;
                __atomic_add_fetch(&st->pose_step_delta, is_w ? -1 : 1, __ATOMIC_RELEASE);
                return true;
            }
            return false;
        }
        return *p_owned;
    }
    bool was = *p_owned;
    *p_down = false;
    *p_owned = false;
    return was;
}

static bool is_pose_param_adjust_keycode(uint32_t keycode)
{
    return keycode == ZVP_KEY_UP || keycode == ZVP_KEY_DOWN ||
           keycode == ZVP_KEY_LEFT || keycode == ZVP_KEY_RIGHT ||
           keycode == ZVP_KEY_ISO || keycode == ZVP_KEY_EXP_COMP ||
           keycode == ZVP_KEY_WB || keycode == ZVP_KEY_DRIVE ||
           keycode == ZVP_KEY_DISP || keycode == ZVP_KEY_AF_MF;
}
#endif

/* 切换插件主菜单显隐的公共动作（C1 原有逻辑 / 自定义按键 / 插件菜单呼出键共用） */
static uint32_t remap_toggle_menu_act(zvp_input_state_t *st)
{
    uint32_t ret = ZVP_ACT_TOGGLE_MENU;
    st->menu_visible = !st->menu_visible;
    if (st->menu_visible && st->lut_drawer_open) {
        st->lut_drawer_open = false;
        st->lut_ruler_active = false;
        ret |= ZVP_ACT_CLOSE_LUT_DRAWER;
    }
    return ret;
}

static uint32_t remap_apply_lut_drawer_toggle(zvp_input_state_t *st, uint32_t act)
{
#if ZVP_FEAT_LUT
    if (act & ZVP_ACT_TOGGLE_LUT_DRAWER) {
        st->fn_last_tap_ms = 0u;
        if (st->lut_drawer_open) {
            st->lut_drawer_open = false;
            st->lut_ruler_active = false;
        } else if (!st->playback_active && !st->native_ui_open) {
            if (st->menu_visible) {
                st->menu_visible = false;
                act |= ZVP_ACT_CLOSE_MENU;
            }
            st->lut_drawer_open = true;
        } else {
            act &= ~(uint32_t)ZVP_ACT_TOGGLE_LUT_DRAWER;
        }
    }
#else
    (void)st;
#endif
    return act;
}

static uint32_t remap_apply_plugin_act(zvp_input_state_t *st, uint32_t act, bool convert_mode_dial)
{
    if (convert_mode_dial && (act & (ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T))) {
        /* 按键/组合键动作选「虚拟模式转盘」：请求呼出拨盘，不走需持续按压的拨杆 rocker 语义 */
        __atomic_store_n(&st->mode_dial_open_request, true, __ATOMIC_RELEASE);
        act &= ~(uint32_t)(ZVP_ACT_MODE_DIAL_W | ZVP_ACT_MODE_DIAL_T);
    }
    if (act & ZVP_ACT_TOGGLE_MENU) {
        act = (act & ~(uint32_t)ZVP_ACT_TOGGLE_MENU) | remap_toggle_menu_act(st);
    }
    act = remap_apply_lut_drawer_toggle(st, act);
#if ZVP_FEAT_PALETTE
    if (act & ZVP_ACT_TOGGLE_PALETTE) {
        st->fn_last_tap_ms = 0u;
        if (st->lut_drawer_open) {
            st->lut_drawer_open = false;
            st->lut_ruler_active = false;
            act |= ZVP_ACT_CLOSE_LUT_DRAWER;
        }
    }
#endif
    if (act & ZVP_ACT_CLOSE_MENU) {
        st->menu_visible = false;
    }
    return act;
}

/* 组合键（Fn 联动）生效的拍摄上下文：插件菜单/抽屉、回放、原厂菜单、拨盘、姿势引导中不拦截 */
static bool fn_combo_context_ok(const zvp_input_state_t *st)
{
    return !st->menu_visible && !st->lut_drawer_open && !st->playback_active &&
           !st->native_ui_open && !st->mode_dial_visible && !st->mode_dial_applying &&
           !st->pose_active;
}

/* 处理 Fn 组合键（Fn+拨杆 W/T、Fn+C1、Fn+录制键）。
 * 返回 true 表示当前按键事件已由组合键接管（结果含 CONSUME_SYS / 动作位 / 重放键码）。 */
static bool process_fn_combo_key(zvp_input_state_t *st, uint32_t keycode,
                                 bool is_press, uint32_t *out_act)
{
    if (!st || !out_act || st->remap_cfg.combo_enabled == 0u) {
        return false;
    }
    zvp_remap_combo_t combo;
    bool is_aux = false;
    if (keycode == ZVP_KEY_ZOOM_W) {
        combo = ZVP_COMBO_FN_W;
    } else if (keycode == ZVP_KEY_ZOOM_W_AUX) {
        combo = ZVP_COMBO_FN_W;
        is_aux = true;
    } else if (keycode == ZVP_KEY_ZOOM_T) {
        combo = ZVP_COMBO_FN_T;
    } else if (keycode == ZVP_KEY_ZOOM_T_AUX) {
        combo = ZVP_COMBO_FN_T;
        is_aux = true;
    } else if (keycode == st->c1_keycode) {
        combo = ZVP_COMBO_FN_C1;
    } else if (keycode == ZVP_KEY_C1_DEFOCUS_AUX) {
        combo = ZVP_COMBO_FN_C1;
        is_aux = true;
    } else if (keycode == ZVP_KEY_MOVIE) {
        combo = ZVP_COMBO_FN_REC;
    } else {
        return false;
    }
    *out_act = ZVP_ACT_NONE;

    /* 已经由组合键接管：吞掉该按压周期的按下/伴生/松开全部事件 */
    if (st->combo_key_fired[combo]) {
        if (is_press) {
            if (is_aux) st->combo_key_aux_down[combo] = true;
            else        st->combo_key_main_down[combo] = true;
        } else {
            if (is_aux) st->combo_key_aux_down[combo] = false;
            else        st->combo_key_main_down[combo] = false;
            if (!st->combo_key_main_down[combo] && !st->combo_key_aux_down[combo]) {
                st->combo_key_fired[combo] = false;
            }
        }
        *out_act = ZVP_ACT_CONSUME_SYS;
        return true;
    }

    if (!st->combo_fn_held) {
        return false;
    }
    uint16_t act = zvp_key_remap_combo_act(&st->remap_cfg, combo);
    if (act == ZVP_RACT_DEFAULT) {
        return false; /* 未配置该组合键：保持原有 Fn/拨杆行为 */
    }
    bool allow_toggle_close = false;
    if (!st->playback_active && !st->native_ui_open &&
        !st->mode_dial_visible && !st->mode_dial_applying && !st->pose_active) {
        if (act == zvp_ract_plugin(ZVP_RPF_LUT_DRAWER) && st->lut_drawer_open && !st->menu_visible) {
            allow_toggle_close = true;
        } else if ((act == zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU) ||
                    act == zvp_ract_plugin(ZVP_RPF_CLOSE_MENU)) &&
                   st->menu_visible && !st->lut_drawer_open) {
            allow_toggle_close = true;
        } else if (act == zvp_ract_plugin(ZVP_RPF_TOGGLE_MENU) && st->lut_drawer_open && !st->menu_visible) {
            allow_toggle_close = true;
        }
    }
    if (!fn_combo_context_ok(st) && !allow_toggle_close) {
        return false;
    }
    if (is_aux) {
        /* 伴生 +4 包（或 C1 散焦辅码）：Fn 按住时直接吞掉，等主包触发 */
        if (is_press) {
            st->combo_key_aux_down[combo] = true;
        } else {
            st->combo_key_aux_down[combo] = false;
        }
        *out_act = ZVP_ACT_CONSUME_SYS;
        return true;
    }
    if (!is_press) {
        return false; /* 未在按下时触发（如按下时 Fn 未按住）：松开按原逻辑 */
    }

    zvp_remap_result_t rr;
    if (!zvp_key_remap_combo_evaluate_cfg(&st->remap_cfg, act, &rr)) {
        return false;
    }
    st->combo_key_fired[combo] = true;
    st->combo_key_main_down[combo] = true;
    st->combo_fn_used = true;
    /* 取消本次 Fn 按住的长按、短按与原厂回放 */
    st->fn_long_fired = true;
    st->remap_state.long_fired[ZVP_RK_FN] = true;
    st->combo_drop_fn_defer = true;

    uint32_t out = remap_apply_plugin_act(st, rr.act_mask, true) | ZVP_ACT_CONSUME_SYS;
    if (rr.replay_keycode != 0u) {
        st->remap_replay_keycode = rr.replay_keycode;
        st->remap_replay_use_current = true;
    }
    *out_act = out;
    return true;
}

uint32_t zvp_input_process_key(zvp_input_state_t *st,
                               uint32_t keycode,
                               bool is_press,
                               uint64_t now_ms)
{
    if (!st) {
        return ZVP_ACT_NONE;
    }

    /* 电源开关/关机键最高优先级直通系统：菜单/抽屉开启时顺手关闭并刷盘配置，绝不置位 CONSUME_SYS */
    if (zvp_input_is_power_keycode(keycode)) {
        uint32_t act = ZVP_ACT_NONE;
        if (st->menu_visible) {
            st->menu_visible = false;
            act |= ZVP_ACT_CLOSE_MENU;
        }
        if (st->lut_drawer_open) {
            st->lut_drawer_open = false;
            st->lut_ruler_active = false;
            act |= ZVP_ACT_CLOSE_LUT_DRAWER;
        }
        return act;
    }

    /* 半按快门(S1)：无论处于插件菜单还是滤镜抽屉，统一立即收起回拍摄取景。
     * 不含 CONSUME_SYS：半按照常透传原厂完成自动对焦，与系统一致。 */
    if (is_press && (st->menu_visible || st->lut_drawer_open)) {
        uint32_t s1_base = keycode & ~0xFu;
        if (s1_base == 0x15010020u || s1_base == 0x15010230u) {
            uint32_t act = ZVP_ACT_NONE;
            if (st->menu_visible) {
                st->menu_visible = false;
                act |= ZVP_ACT_CLOSE_MENU;
            }
            if (st->lut_drawer_open) {
                st->lut_drawer_open = false;
                st->lut_ruler_active = false;
                act |= ZVP_ACT_CLOSE_LUT_DRAWER;
            }
            return act;
        }
    }

    bool ui_active = st->menu_visible || st->lut_drawer_open;

    st->remap_replay_keycode = 0u;
    st->remap_defer_press = false;
    st->remap_replay_use_current = false;
    st->combo_drop_fn_defer = false;

    /* 物理 Fn 按住跟踪（组合键修饰键）：与 Fn 自身是否自定义/被拦截无关 */
    if (keycode == ZVP_KEY_FN) {
        if (is_press) {
            if (!st->combo_fn_held) {
                st->combo_fn_held = true;
                st->combo_fn_press_ms = now_ms;
                st->combo_fn_used = false;
            }
        } else {
            st->combo_fn_held = false;
            st->combo_fn_used = false;
            st->combo_fn_press_ms = 0u;
        }
    }

    /* ---- Fn 组合键（联动）拦截：优先于普通按键自定义/原逻辑 ---- */
    {
        uint32_t combo_act = ZVP_ACT_NONE;
        if (process_fn_combo_key(st, keycode, is_press, &combo_act)) {
            return combo_act;
        }
    }

    /* ---- 通用按键自定义（短按/长按，含「插件菜单呼出键」占用槽位）--------
     * 在既有按键逻辑之前查表。仅当该实体键配置了自定义动作（或被设为菜单呼出键）时才接管；
     * 未配置的键保持原有全部行为（含 Fn/DEL/变焦拨杆的既有语义与 C1 原厂直通）。
     * 原厂菜单/回放/虚拟模式拨盘/姿势引导进行中时不接管，避免破坏原厂导航与其他功能。 */
    zvp_remap_key_t rk;
    if (!st->native_ui_open && !st->playback_active && !st->pose_active &&
        zvp_key_remap_key_from_keycode(keycode, &rk) &&
        /* 虚拟模式转盘浮层可见/写入中不接管新按键（保护确认/取消/拨轮），
         * 但触发浮层的那次长按仍须继续处理其松开以清理按下态。 */
        (!(st->mode_dial_visible || st->mode_dial_applying) ||
         st->remap_state.down[rk]) &&
        !(st->lut_drawer_open && zvp_key_remap_menu_nav_key(rk) &&
          !st->remap_state.down[rk]) &&
        zvp_key_remap_has_custom_any(&st->remap_cfg, rk)) {
        zvp_remap_result_t rr;
        if (zvp_key_remap_process(&st->remap_state, &st->remap_cfg, rk,
                                  is_press, now_ms, ZVP_C1_LONG_PRESS_MS,
                                  st->menu_visible, &rr)) {
            if (rr.replay_keycode != 0u) {
                /* 原厂功能重放：入口层会把原按下包与当前包改写成目标键码后交给原厂回调 */
                st->remap_replay_keycode = rr.replay_keycode;
                return ZVP_ACT_CONSUME_SYS;
            }
            if (rr.replay_original) {
                /* 仅配置了长按自定义、短按未达阈值：以原键码回放按下+松开，保持原厂短按行为 */
                st->remap_replay_keycode = keycode;
                return ZVP_ACT_CONSUME_SYS;
            }
            /* 按下被暂扣：入口层需保存原始按下包，待松手/跨阈值后重放 */
            if (is_press && rr.consumed) {
                st->remap_defer_press = true;
            }
            /* 插件功能动作：菜单/滤镜抽屉/调色盘/虚拟模式转盘需同步状态位再交给 entry 更新 UI */
            rr.act_mask = remap_apply_plugin_act(st, rr.act_mask, true);
            return rr.act_mask | (rr.consumed ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_NONE);
        }
        /* process 返回 false：菜单内被过滤或未接管，继续走原逻辑 */
    }

    if (keycode == ZVP_KEY_C1_DEFOCUS_AUX) {
        /* C1 已配置自定义（含被设为菜单呼出键）时吞掉伴生散焦功能码，防止误触原厂 C1；
         * 未配置时原样放行。 */
        if (zvp_key_remap_has_custom_any(&st->remap_cfg, ZVP_RK_C1)) {
            return ZVP_ACT_CONSUME_SYS;
        }
        return ZVP_ACT_NONE;
    }

#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_SAFETY_SHUTTER || ZVP_FEAT_FILE_SHARE
    /* FN 键：长按按模式开关滤镜抽屉、调色盘或文件共享页、短按回放原厂；安全快门设为 FN 双击时亦识别双击；均关则零延迟透传 */
    if (keycode == ZVP_KEY_FN) {
        zvp_fn_long_mode_t fn_mode = ZVP_FN_LONG_OFF;
        bool want_fn_long = false;
        bool want_safety_fn = false;
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
        fn_mode = st->fn_long_mode;
#if ZVP_FEAT_PALETTE
        if (fn_mode == ZVP_FN_LONG_PALETTE) {
            want_fn_long = true;
        } else
#endif
        if (fn_mode == ZVP_FN_LONG_LUT) {
#if ZVP_FEAT_LUT
            /* 滤镜抽屉开启态始终允许长按关闭；未开启态避让回放与原厂菜单（不依赖左滑开关） */
            want_fn_long = st->lut_drawer_open || (!st->playback_active && !st->native_ui_open);
#endif
        } else if (fn_mode == ZVP_FN_LONG_FILE_SHARE) {
#if ZVP_FEAT_FILE_SHARE
            want_fn_long = !st->playback_active && !st->native_ui_open;
#endif
        } else if (fn_mode == ZVP_FN_LONG_POSE_GUIDE) {
#if ZVP_FEAT_POSE_GUIDE
            want_fn_long = !st->playback_active && !st->native_ui_open;
#endif
        } else if (fn_mode == ZVP_FN_LONG_SAFETY) {
#if ZVP_FEAT_SAFETY_SHUTTER
            want_fn_long = !st->playback_active && !st->native_ui_open;
#endif
        } else if (fn_mode == ZVP_FN_LONG_AWB_LOCK) {
#if ZVP_FEAT_REC_LOCK
            want_fn_long = !st->playback_active && !st->native_ui_open;
#endif
        }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
        want_safety_fn = (st->safety_hotkey == 3u && !ui_active && !st->playback_active);
#endif
        bool combo_defer = (st->remap_cfg.combo_enabled != 0u);
        if (combo_defer) {
            /* 组合键开启：Fn 仅作联动修饰键，Fn 长按（调色盘/滤镜/LUT）停用且不可自定义 */
            want_fn_long = false;
        }
        if (!want_fn_long && !want_safety_fn && !combo_defer) {
            if (!is_press && st->fn_is_down) {
                bool was_long = st->fn_long_fired;
                st->fn_is_down = false;
                st->fn_long_fired = false;
                return was_long ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_REPLAY_FN;
            }
            return ZVP_ACT_NONE;
        }
        if (combo_defer && ui_active) {
            /* 菜单/抽屉打开时组合键不生效：Fn 仅吞掉，不暂扣也不回放原厂 Fn */
            if (!is_press) {
                st->fn_is_down = false;
                st->fn_long_fired = false;
            }
            return ZVP_ACT_CONSUME_SYS;
        }
        uint32_t act = ZVP_ACT_NONE;
        if (want_fn_long) {
            bool prev_fired = st->fn_long_fired;
            uint32_t long_act = (fn_mode == ZVP_FN_LONG_LUT)
                                    ? ZVP_ACT_TOGGLE_LUT_DRAWER
                                    : (fn_mode == ZVP_FN_LONG_POSE_GUIDE)
                                          ? ZVP_ACT_CYCLE_POSE_GUIDE
                                          : (fn_mode == ZVP_FN_LONG_SAFETY)
                                                ? ZVP_ACT_CYCLE_SAFETY_SHUTTER
                                                : (fn_mode == ZVP_FN_LONG_FILE_SHARE ||
                                                   fn_mode == ZVP_FN_LONG_AWB_LOCK)
                                                      ? ZVP_ACT_CONSUME_SYS
                                                      : ZVP_ACT_TOGGLE_PALETTE;
            act = process_long_press_key(&st->fn_is_down, &st->fn_long_fired,
                                         &st->fn_press_ms, NULL,
                                         ui_active, is_press, now_ms,
                                         long_act, ZVP_ACT_DEFER_FN,
                                         ZVP_ACT_REPLAY_FN);
#if ZVP_FEAT_FILE_SHARE
            if (fn_mode == ZVP_FN_LONG_FILE_SHARE && !prev_fired && st->fn_long_fired &&
                !st->playback_active && !st->native_ui_open) {
                __atomic_add_fetch(&st->share_toggle_seq, 1u, __ATOMIC_RELEASE);
            }
#endif
#if ZVP_FEAT_REC_LOCK
            if (fn_mode == ZVP_FN_LONG_AWB_LOCK && !prev_fired && st->fn_long_fired &&
                !st->playback_active && !st->native_ui_open) {
                __atomic_add_fetch(&st->awb_lock_toggle_seq, 1u, __ATOMIC_RELEASE);
            }
#endif
        } else {
            /* 仅安全快门 FN 双击模式：不触发长按功能，按下暂扣、松手必回放原厂 Fn */
            if (is_press) {
                if (!st->fn_is_down) {
                    st->fn_is_down = true;
                    st->fn_long_fired = false;
                    st->fn_press_ms = now_ms;
                    act = ZVP_ACT_DEFER_FN | ZVP_ACT_CONSUME_SYS;
                } else {
                    act = ZVP_ACT_CONSUME_SYS;
                }
            } else {
                bool was_down = st->fn_is_down;
                bool was_fired = st->fn_long_fired;
                st->fn_is_down = false;
                st->fn_long_fired = false;
                act = was_down ? (was_fired ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_REPLAY_FN)
                               : ZVP_ACT_NONE;
            }
        }
#if ZVP_FEAT_PALETTE
        if (act & ZVP_ACT_TOGGLE_PALETTE) {
            st->fn_last_tap_ms = 0u;
            if (st->lut_drawer_open) {
                st->lut_drawer_open = false;
                st->lut_ruler_active = false;
                act |= ZVP_ACT_CLOSE_LUT_DRAWER;
            }
            return act;
        }
#endif
#if ZVP_FEAT_LUT
        if (act & ZVP_ACT_TOGGLE_LUT_DRAWER) {
            st->fn_last_tap_ms = 0u;
            if (st->lut_drawer_open) {
                st->lut_drawer_open = false;
                st->lut_ruler_active = false;
            } else if (!st->playback_active && !st->native_ui_open) {
                if (st->menu_visible) {
                    st->menu_visible = false;
                    act |= ZVP_ACT_CLOSE_MENU;
                }
                st->lut_drawer_open = true;
            } else {
                act &= ~ZVP_ACT_TOGGLE_LUT_DRAWER;
            }
            return act;
        }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
        if ((act & ZVP_ACT_REPLAY_FN) && want_safety_fn) {
            if (st->fn_last_tap_ms != 0u &&
                now_ms >= st->fn_last_tap_ms &&
                (now_ms - st->fn_last_tap_ms) <= 450u) {
                st->fn_last_tap_ms = 0u;
                act |= ZVP_ACT_CYCLE_SAFETY_SHUTTER;
            } else {
                st->fn_last_tap_ms = now_ms;
            }
        }
#endif
        return act;
    }
#endif

#if ZVP_FEAT_SAFETY_SHUTTER
    /* DEL 键安全快门快捷键：仅在拍摄态生效，回放与插件 UI 内保持原行为 */
    if (keycode == ZVP_KEY_DELETE && !ui_active) {
        if (st->safety_hotkey == 1u) {
            if (st->playback_active && !st->del_is_down) {
                return ZVP_ACT_NONE;
            }
            if (is_press) {
                if (!st->del_is_down) {
                    st->del_is_down = true;
                    return ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS;
                }
                return ZVP_ACT_CONSUME_SYS;
            }
            if (st->del_is_down) {
                st->del_is_down = false;
                return ZVP_ACT_CONSUME_SYS;
            }
            return ZVP_ACT_NONE;
        }
        if (st->safety_hotkey == 2u) {
            if (st->playback_active && !st->del_is_down) {
                return ZVP_ACT_NONE;
            }
            return process_long_press_key(&st->del_is_down, &st->del_long_fired,
                                          &st->del_press_ms, NULL,
                                          st->menu_visible, is_press, now_ms,
                                          ZVP_ACT_CYCLE_SAFETY_SHUTTER, ZVP_ACT_DEFER_DEL,
                                          ZVP_ACT_REPLAY_DEL);
        }
    }
#endif

#if ZVP_FEAT_POSE_GUIDE
    /* 姿势线稿激活态且开启「拨杆切姿」时，W/T 临时优先切上一条/下一条，不改任何原自定义配置 */
    if (zvp_input_is_zoom_keycode(keycode)) {
        bool is_w = keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX;
        bool is_aux = keycode == ZVP_KEY_ZOOM_W_AUX || keycode == ZVP_KEY_ZOOM_T_AUX;
        if (process_pose_rocker_key(st, is_w, is_aux, is_press)) {
            return ZVP_ACT_CONSUME_SYS;
        }
    }
#endif

#if ZVP_FEAT_ZOOM_LEVER
    if (zvp_input_is_zoom_keycode(keycode)) {
        bool is_w = keycode == ZVP_KEY_ZOOM_W || keycode == ZVP_KEY_ZOOM_W_AUX;
        bool is_aux = keycode == ZVP_KEY_ZOOM_W_AUX || keycode == ZVP_KEY_ZOOM_T_AUX;
        zvp_zoom_func_t lever_func = is_w ? st->zoom_w_func : st->zoom_t_func;
        bool dial_ready = (lever_func == ZVP_ZOOM_FUNC_MODE_DIAL) &&
                          st->mode_dial_ready && !st->movie_recording &&
                          !st->menu_visible && !st->lut_drawer_open &&
                          !st->playback_active;
        uint32_t dial_act = process_mode_dial_lever_key(
            is_w ? &st->mode_dial_w : &st->mode_dial_t, dial_ready, is_aux, is_press,
            is_w != st->dial_reverse);
        if (dial_act != ZVP_ACT_NONE) {
            return dial_act;
        }
        return process_zoom_lever_key(st, lever_func,
                                      is_w ? &st->zoom_w_is_down : &st->zoom_t_is_down,
                                      is_aux, is_press,
                                      is_w ? ZVP_ACT_ZOOM_W_REMAP : ZVP_ACT_ZOOM_T_REMAP);
    }
#endif

    /* 菜单关闭状态下，除拨盘浮层接管的确认/取消键外，所有方向键/确认键全部放行给相机 */
    if (!ui_active) {
#if ZVP_FEAT_POSE_GUIDE
        if (is_press && st->pose_active) {
            if (keycode == 0x15010020u || keycode == 0x15010230u) {
                /* S1 半按快门：立即解除调参淡出，100% 透传快门 */
                __atomic_add_fetch(&st->pose_shutter_s1_seq, 1u, __ATOMIC_RELEASE);
            } else if (st->pose_param_fade_enabled &&
                       !st->playback_active && !st->native_ui_open && !st->mode_dial_visible &&
                       is_pose_param_adjust_keycode(keycode)) {
                __atomic_add_fetch(&st->pose_param_adjust_seq, 1u, __ATOMIC_RELEASE);
            }
        }
#endif
#if ZVP_FEAT_ZOOM_LEVER
        return process_mode_dial_overlay_key(st, keycode, is_press);
#else
        return ZVP_ACT_NONE;
#endif
    }

    /* 菜单/抽屉开启状态下，拦截导航按键并转为 UI 控制动作 */
    if (!is_press) {
        switch (keycode) {
            case ZVP_KEY_UP:
            case ZVP_KEY_DOWN:
            case ZVP_KEY_LEFT:
            case ZVP_KEY_RIGHT:
            case ZVP_KEY_ENTER:
            case ZVP_KEY_MENU:
            case ZVP_KEY_PLAY:
            case ZVP_KEY_DELETE:
            case ZVP_KEY_LEGACY_UP:
            case ZVP_KEY_LEGACY_DOWN:
            case ZVP_KEY_LEGACY_LEFT:
            case ZVP_KEY_LEGACY_RIGHT:
            case ZVP_KEY_LEGACY_ENTER:
            case ZVP_KEY_LEGACY_MENU:
                return ZVP_ACT_CONSUME_SYS;
            default:
                return menu_fallback_action(keycode);
        }
    }

    switch (keycode) {
        case ZVP_KEY_UP:
        case ZVP_KEY_LEGACY_UP:
            return ZVP_ACT_NAV_UP    | ZVP_ACT_CONSUME_SYS;
        case ZVP_KEY_DOWN:
        case ZVP_KEY_LEGACY_DOWN:
            return ZVP_ACT_NAV_DOWN  | ZVP_ACT_CONSUME_SYS;
        case ZVP_KEY_LEFT:
        case ZVP_KEY_LEGACY_LEFT:
            return ZVP_ACT_NAV_LEFT  | ZVP_ACT_CONSUME_SYS;
        case ZVP_KEY_RIGHT:
        case ZVP_KEY_LEGACY_RIGHT:
            return ZVP_ACT_NAV_RIGHT | ZVP_ACT_CONSUME_SYS;
        case ZVP_KEY_ENTER:
        case ZVP_KEY_LEGACY_ENTER:
            return ZVP_ACT_NAV_ENTER | ZVP_ACT_CONSUME_SYS;
        case ZVP_KEY_MENU:
        case ZVP_KEY_LEGACY_MENU:
        case ZVP_KEY_PLAY:
            if (st->lut_drawer_open && !st->menu_visible) {
                st->lut_drawer_open = false;
                st->lut_ruler_active = false;
                return ZVP_ACT_CLOSE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS;
            }
            /* 菜单打开时仅允许 C1 开关菜单，MENU/PLAY 等仅做屏蔽拦截 */
            return ZVP_ACT_CONSUME_SYS;
        case ZVP_KEY_DELETE:
            return ZVP_ACT_CONSUME_SYS;
        default:
            /* 菜单/抽屉开启状态下：放行快门与电源关机开关，拦截其余面板键和转盘以免透传触发原厂菜单 */
            return menu_fallback_action(keycode);
    }
}

uint32_t zvp_input_tick(zvp_input_state_t *st, uint64_t now_ms)
{
    if (!st) {
        return ZVP_ACT_NONE;
    }
    uint32_t act = ZVP_ACT_NONE;
    /* 通用按键自定义：长按动作绑定插件功能时，跨过阈值即由 tick 触发（无需设备重复按下事件）。
     * 原厂功能重放需要保存的原始按下包与本次回调，由松手/下一次按下事件路径完成，这里跳过。 */
    for (int rk_i = 0; rk_i < (int)ZVP_RK_COUNT; ++rk_i) {
        if (rk_i == (int)ZVP_RK_FN && st->remap_cfg.combo_enabled != 0u) continue;
        if (!st->remap_state.down[rk_i] || st->remap_state.long_fired[rk_i]) continue;
        uint16_t la = st->remap_cfg.keys[rk_i].long_act;
        if (!zvp_ract_is_active(la) || ZVP_RACT_KIND(la) != ZVP_RKIND_PLUGIN) continue;
        if (now_ms < st->remap_state.press_ms[rk_i] ||
            (now_ms - st->remap_state.press_ms[rk_i]) < ZVP_C1_LONG_PRESS_MS) continue;
        zvp_remap_result_t rr;
        if (zvp_key_remap_process(&st->remap_state, &st->remap_cfg, (zvp_remap_key_t)rk_i,
                                  true, now_ms, ZVP_C1_LONG_PRESS_MS, st->menu_visible, &rr)) {
            uint32_t am = remap_apply_plugin_act(st, rr.act_mask, false);
            act |= am | (rr.consumed ? ZVP_ACT_CONSUME_SYS : ZVP_ACT_NONE);
        }
    }
#if ZVP_FEAT_PALETTE || ZVP_FEAT_LUT || ZVP_FEAT_FILE_SHARE
    if (st->fn_long_mode != ZVP_FN_LONG_OFF && st->remap_cfg.combo_enabled == 0u &&
        st->fn_is_down && !st->fn_long_fired &&
        now_ms >= st->fn_press_ms &&
        (now_ms - st->fn_press_ms) >= ZVP_C1_LONG_PRESS_MS) {
        st->fn_long_fired = true;
        st->fn_last_tap_ms = 0u;
#if ZVP_FEAT_PALETTE
        if (st->fn_long_mode == ZVP_FN_LONG_PALETTE) {
            act |= ZVP_ACT_TOGGLE_PALETTE | ZVP_ACT_CONSUME_SYS;
            if (st->lut_drawer_open) {
                st->lut_drawer_open = false;
                st->lut_ruler_active = false;
                act |= ZVP_ACT_CLOSE_LUT_DRAWER;
            }
        } else
#endif
        if (st->fn_long_mode == ZVP_FN_LONG_LUT) {
#if ZVP_FEAT_LUT
            act |= ZVP_ACT_CONSUME_SYS;
            if (st->lut_drawer_open) {
                st->lut_drawer_open = false;
                st->lut_ruler_active = false;
                act |= ZVP_ACT_TOGGLE_LUT_DRAWER;
            } else if (!st->playback_active && !st->native_ui_open) {
                if (st->menu_visible) {
                    st->menu_visible = false;
                    act |= ZVP_ACT_CLOSE_MENU;
                }
                st->lut_drawer_open = true;
                act |= ZVP_ACT_TOGGLE_LUT_DRAWER;
            }
#endif
        } else if (st->fn_long_mode == ZVP_FN_LONG_FILE_SHARE) {
#if ZVP_FEAT_FILE_SHARE
            act |= ZVP_ACT_CONSUME_SYS;
            if (!st->playback_active && !st->native_ui_open) {
                __atomic_add_fetch(&st->share_toggle_seq, 1u, __ATOMIC_RELEASE);
            }
#endif
        }
    }
#endif
#if ZVP_FEAT_SAFETY_SHUTTER
    if (st->del_is_down && !st->del_long_fired &&
        now_ms >= st->del_press_ms &&
        (now_ms - st->del_press_ms) >= ZVP_C1_LONG_PRESS_MS) {
        st->del_long_fired = true;
        act |= ZVP_ACT_CYCLE_SAFETY_SHUTTER | ZVP_ACT_CONSUME_SYS;
    }
#endif
    return act;
}

bool zvp_input_is_dial_keycode(uint32_t keycode)
{
    return keycode == ZVP_KEY_DIAL_TOP ||
           keycode == ZVP_KEY_DIAL_WHEEL ||
           keycode == ZVP_KEY_DIAL_TOP_R180 ||
           keycode == ZVP_KEY_DIAL_WHEEL_R180;
}

uint32_t zvp_input_process_dial(zvp_input_state_t *st,
                                uint32_t keycode,
                                int32_t delta)
{
    if (!st || !zvp_input_is_dial_keycode(keycode)) {
        return ZVP_ACT_NONE;
    }
    if (!st->menu_visible && !st->lut_drawer_open) {
#if ZVP_FEAT_POSE_GUIDE
        if (delta != 0 && st->pose_active && st->pose_param_fade_enabled &&
            !st->playback_active && !st->native_ui_open && !st->mode_dial_visible) {
            __atomic_add_fetch(&st->pose_param_adjust_seq, 1u, __ATOMIC_RELEASE);
        }
#endif
        return ZVP_ACT_NONE;
    }
    __atomic_store_n(&st->last_dial_is_wheel,
                     (keycode == ZVP_KEY_DIAL_WHEEL || keycode == ZVP_KEY_DIAL_WHEEL_R180) ? 1u : 0u,
                     __ATOMIC_RELEASE);
    if (delta > 0) {
        return ZVP_ACT_DIAL_NEXT | ZVP_ACT_CONSUME_SYS;
    }
    if (delta < 0) {
        return ZVP_ACT_DIAL_PREV | ZVP_ACT_CONSUME_SYS;
    }
    return ZVP_ACT_CONSUME_SYS;
}

static int16_t clamp_i16(int16_t v, int16_t lo, int16_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void zvp_input_set_mini_widget(zvp_input_state_t *st,
                               bool visible,
                               int16_t x,
                               int16_t y,
                               int16_t w,
                               int16_t h)
{
    if (!st) {
        return;
    }
    st->mini_widget_visible = visible;
    st->mini_x = x;
    st->mini_y = y;
    st->mini_w = w;
    st->mini_h = h;
    if (!visible && !zvp_input_has_active_overlay(st)) {
        st->mini_touch_active = false;
        st->mini_suppress_release = false;
    }
}

void zvp_input_set_extra_float(zvp_input_state_t *st,
                               uint32_t slot,
                               bool visible,
                               int16_t x,
                               int16_t y,
                               int16_t w,
                               int16_t h)
{
    if (!st || slot >= ZVP_INPUT_MAX_EXTRA_FLOATS) {
        return;
    }
    st->extra_floats[slot].visible = visible;
    st->extra_floats[slot].x = x;
    st->extra_floats[slot].y = y;
    st->extra_floats[slot].w = w;
    st->extra_floats[slot].h = h;
    if (!visible && !zvp_input_has_active_overlay(st)) {
        st->mini_touch_active = false;
        st->mini_suppress_release = false;
    }
}

bool zvp_input_has_active_overlay(const zvp_input_state_t *st)
{
    if (!st) {
        return false;
    }
    if (st->menu_visible || st->lut_drawer_open || st->mini_widget_visible || st->mode_dial_visible) {
        return true;
    }
    for (uint32_t i = 0u; i < ZVP_INPUT_MAX_EXTRA_FLOATS; i++) {
        if (st->extra_floats[i].visible) {
            return true;
        }
    }
    return false;
}

static int iabs_input(int v)
{
    return (v < 0) ? -v : v;
}

static bool point_in_rect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh)
{
    if (rw <= 0 || rh <= 0) {
        return false;
    }
    return x >= rx && x < (int16_t)(rx + rw) &&
           y >= ry && y < (int16_t)(ry + rh);
}

bool zvp_input_point_in_mini(const zvp_input_state_t *st, int16_t x, int16_t y)
{
    if (!st || !st->mini_widget_visible) {
        return false;
    }
    return point_in_rect(x, y, st->mini_x, st->mini_y, st->mini_w, st->mini_h);
}

bool zvp_input_point_in_any_float(const zvp_input_state_t *st, int16_t x, int16_t y)
{
    if (!st) {
        return false;
    }
    if (zvp_input_point_in_mini(st, x, y)) {
        return true;
    }
    for (uint32_t i = 0u; i < ZVP_INPUT_MAX_EXTRA_FLOATS; i++) {
        if (st->extra_floats[i].visible &&
            point_in_rect(x, y,
                          st->extra_floats[i].x, st->extra_floats[i].y,
                          st->extra_floats[i].w, st->extra_floats[i].h)) {
            return true;
        }
    }
    return false;
}

uint32_t zvp_input_process_touch(zvp_input_state_t *st,
                                 int16_t raw_x,
                                 int16_t raw_y,
                                 bool is_down)
{
    if (!st) {
        return ZVP_ACT_NONE;
    }

    /* 若当前手指刚触发过左缘打开/抽屉内左滑关闭，吃掉直到松手的剩余 MOVE/UP */
    if (st->edge_swipe_consumed_until_up) {
        if (!is_down) {
            st->edge_swipe_consumed_until_up = false;
            st->edge_watch_active = false;
            st->drawer_swipe_watch_active = false;
            st->touch_pressed = false;
            st->mini_touch_active = false;
            st->mini_suppress_release = true;
        }
        return ZVP_ACT_CONSUME_SYS;
    }

    int16_t x = clamp_i16(raw_x, 0, ZVP_SCREEN_WIDTH - 1);
    int16_t y = clamp_i16(raw_y, 0, ZVP_SCREEN_HEIGHT - 1);

    if (zvp_input_is_ui_rotated_180(st)) {
        x = (int16_t)((ZVP_SCREEN_WIDTH - 1) - x);
        y = (int16_t)((ZVP_SCREEN_HEIGHT - 1) - y);
    }

    if (!st->menu_visible && !st->lut_drawer_open) {
        /* 0. 虚拟模式拨盘显示或后台应用期间：全屏吞掉触控，防止透传至取景界面 */
        if (st->mode_dial_visible || st->mode_dial_applying) {
            st->edge_watch_active = false;
            st->mini_touch_active = false;
            st->touch_x = x;
            st->touch_y = y;
            if (is_down) {
                st->touch_pressed = true;
                st->edge_swipe_consumed_until_up = true;
            } else {
                st->touch_pressed = false;
                st->mini_suppress_release = true;
            }
            return ZVP_ACT_CONSUME_SYS;
        }

        /* 1. 已处于左缘或右缘内滑监听状态 */
        if (st->edge_watch_active) {
            if (!is_down) {
                st->edge_watch_active = false;
                st->touch_pressed = false;
                st->mini_suppress_release = true;
                return ZVP_ACT_CONSUME_SYS;
            }
            int dx = (int)x - (int)st->edge_start_x;
            int dy = (int)y - (int)st->edge_start_y;
            if (st->edge_watch_side == 0u) {
                if (dx >= 36 && dx > iabs_input(dy)) {
                    st->edge_watch_active = false;
                    st->lut_drawer_open = true;
                    st->palette_active = false;
                    st->edge_swipe_consumed_until_up = true;
                    st->touch_pressed = false;
                    st->touch_x = x;
                    st->touch_y = y;
                    return ZVP_ACT_OPEN_LUT_DRAWER | ZVP_ACT_CONSUME_SYS;
                }
                if (dx < -12 || iabs_input(dy) >= 28) {
                    st->edge_watch_active = false;
                    st->edge_swipe_consumed_until_up = true;
                    st->touch_x = x;
                    st->touch_y = y;
                    return ZVP_ACT_CONSUME_SYS;
                }
            } else {
                if (dx <= -36 && (-dx) > iabs_input(dy)) {
                    st->edge_watch_active = false;
                    st->edge_swipe_consumed_until_up = true;
                    st->touch_pressed = false;
                    st->touch_x = x;
                    st->touch_y = y;
                    return ZVP_ACT_TOGGLE_POSE_GUIDE | ZVP_ACT_CONSUME_SYS;
                }
                if (dx > 12 || iabs_input(dy) >= 28) {
                    st->edge_watch_active = false;
                    st->edge_swipe_consumed_until_up = true;
                    st->touch_x = x;
                    st->touch_y = y;
                    return ZVP_ACT_CONSUME_SYS;
                }
            }
            st->touch_x = x;
            st->touch_y = y;
            return ZVP_ACT_CONSUME_SYS;
        }

        /* 2. 主拍摄态下按压落在左侧触发区 (x<=48, 调色盘开启时仅限 y∈[56,155] 上方空隙) 或右侧触发区 (x>=591, y∈[56,416]) */
        int16_t edge_max_y = st->palette_active ? 155 : 416;
        if (is_down && !st->touch_pressed && !st->mini_touch_active &&
            !zvp_input_point_in_any_float(st, x, y)) {
            if (zvp_input_can_open_lut_drawer(st) &&
                x <= 48 && y >= 56 && y <= edge_max_y) {
                st->edge_watch_active = true;
                st->edge_watch_side = 0u;
                st->edge_start_x = x;
                st->edge_start_y = y;
                st->touch_pressed = true;
                st->touch_x = x;
                st->touch_y = y;
                return ZVP_ACT_CONSUME_SYS;
            }
            if (zvp_input_can_toggle_pose_edge(st) &&
                x >= (ZVP_SCREEN_WIDTH - 49) && y >= 56 && y <= 416) {
                st->edge_watch_active = true;
                st->edge_watch_side = 1u;
                st->edge_start_x = x;
                st->edge_start_y = y;
                st->touch_pressed = true;
                st->touch_x = x;
                st->touch_y = y;
                return ZVP_ACT_CONSUME_SYS;
            }
        }

        if (!zvp_input_has_active_overlay(st)) {
            if (!is_down) {
                st->touch_pressed = false;
                st->mini_touch_active = false;
                st->mini_suppress_release = false;
            }
            return ZVP_ACT_NONE;
        }

        /* 3. 仅拦截落入任一悬浮窗矩形热区内的触控，其余区域全部透传给相机对焦/追踪 */
        if (is_down) {
            bool first_down = !st->touch_pressed;
            bool in_rect = zvp_input_point_in_any_float(st, x, y);
            if (first_down && !in_rect) {
                st->mini_touch_active = false;
                st->mini_suppress_release = false;
                return ZVP_ACT_NONE;
            }
            if (!st->mini_touch_active && !in_rect) {
                return ZVP_ACT_NONE;
            }
            uint32_t act = ZVP_ACT_CONSUME_SYS |
                           (st->mini_touch_active ? ZVP_ACT_TOUCH_MOVE : ZVP_ACT_TOUCH_DOWN);
            st->mini_touch_active = true;
            st->mini_suppress_release = true;
            st->touch_pressed = true;
            st->touch_x = x;
            st->touch_y = y;
            return act;
        } else {
            st->touch_pressed = false;
            if (!st->mini_touch_active) {
                return ZVP_ACT_NONE;
            }
            st->mini_touch_active = false;
            st->touch_x = x;
            st->touch_y = y;
            return ZVP_ACT_CONSUME_SYS | ZVP_ACT_TOUCH_UP;
        }
    }

    /* 抽屉打开状态：拦截全屏触控，且在非刻度条起滑区支持向左滑 dx<=-36 关闭抽屉 */
    if (!st->menu_visible && st->lut_drawer_open) {
        st->mini_touch_active = false;
        if (is_down) {
            if (!st->touch_pressed) {
                bool in_ruler = st->lut_ruler_active &&
                                x >= 108 && x <= (ZVP_SCREEN_WIDTH - 1) &&
                                y >= 338 && y <= 378;
                st->drawer_swipe_watch_active = !in_ruler;
                st->edge_start_x = x;
                st->edge_start_y = y;
            } else if (st->drawer_swipe_watch_active) {
                int dx = (int)x - (int)st->edge_start_x;
                int dy = (int)y - (int)st->edge_start_y;
                if (dx <= -36 && (-dx) * 2 > 3 * iabs_input(dy)) {
                    st->drawer_swipe_watch_active = false;
                    st->lut_drawer_open = false;
                    st->lut_ruler_active = false;
                    st->edge_swipe_consumed_until_up = true;
                    st->touch_pressed = false;
                    st->touch_x = x;
                    st->touch_y = y;
                    return ZVP_ACT_CLOSE_LUT_DRAWER | ZVP_ACT_CONSUME_SYS;
                }
            }
        } else {
            st->drawer_swipe_watch_active = false;
        }
    } else {
        st->mini_touch_active = false;
    }

    st->touch_x = x;
    st->touch_y = y;

    uint32_t act = ZVP_ACT_CONSUME_SYS;
    if (is_down) {
        act |= st->touch_pressed ? ZVP_ACT_TOUCH_MOVE : ZVP_ACT_TOUCH_DOWN;
        st->touch_pressed = true;
    } else {
        st->touch_pressed = false;
        act |= ZVP_ACT_TOUCH_UP;
    }
    return act;
}
