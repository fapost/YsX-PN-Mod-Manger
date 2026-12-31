// Included inside namespace chs_mod by src/mod_manager.cpp.
// DX11 + GDI F8 MOD Manager overlay UI, diagnostics view, and input hooks.

// ---------- DX11 + GDI Overlay ----------

using Present_Fn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
Present_Fn g_orig_Present = nullptr;
void** g_present_slot = nullptr;

HWND g_hwnd = nullptr;
WNDPROC g_orig_WndProc = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11Texture2D* g_tex = nullptr;
ID3D11ShaderResourceView* g_srv = nullptr;
ysx_overlay::QuadPipeline g_quad{};

int g_tex_w = 0;
int g_tex_h = 0;
HDC g_mem_dc = nullptr;
HBITMAP g_mem_bmp = nullptr;
HGDIOBJ g_old_bmp = nullptr;
void* g_bmp_bits = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_body = nullptr;
HFONT g_font_small = nullptr;

bool EnsureD3DResources(IDXGISwapChain* sc) {
    ID3D11Device* cur_dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&cur_dev))) || !cur_dev) {
        return false;
    }
    if (g_dev != cur_dev) {
        if (g_srv) { g_srv->Release(); g_srv = nullptr; }
        if (g_tex) { g_tex->Release(); g_tex = nullptr; }
        g_quad.Release();
        if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
        if (g_dev) { g_dev->Release(); g_dev = nullptr; }
        g_tex_w = 0;
        g_tex_h = 0;
        g_dev = cur_dev;
        g_dev->GetImmediateContext(&g_ctx);
        DXGI_SWAP_CHAIN_DESC sd{};
        sc->GetDesc(&sd);
        g_hwnd = sd.OutputWindow;
    } else {
        cur_dev->Release();
    }

    if (!g_quad.vs) {
        if (!g_quad.Init(g_dev, D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_BLEND_SRC_ALPHA)) {
            return false;
        }

        g_font_title = CreateFontW(-19, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_body = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_small = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    }
    return true;
}

bool EnsureCanvas(int w, int h) {
    if (!g_dev || w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    if (w == g_tex_w && h == g_tex_h && g_tex && g_srv && g_mem_dc && g_bmp_bits) return true;
    g_bmp_bits = nullptr;
    if (g_srv) { g_srv->Release(); g_srv = nullptr; }
    if (g_tex) { g_tex->Release(); g_tex = nullptr; }
    if (g_mem_dc && g_old_bmp) { SelectObject(g_mem_dc, g_old_bmp); g_old_bmp = nullptr; }
    if (g_mem_bmp) { DeleteObject(g_mem_bmp); g_mem_bmp = nullptr; }
    if (g_mem_dc) { DeleteDC(g_mem_dc); g_mem_dc = nullptr; }

    g_tex_w = w;
    g_tex_h = h;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_mem_dc = CreateCompatibleDC(nullptr);
    if (!g_mem_dc) return false;
    g_mem_bmp = CreateDIBSection(g_mem_dc, &bi, DIB_RGB_COLORS, &g_bmp_bits, nullptr, 0);
    if (!g_mem_bmp || !g_bmp_bits) return false;
    g_old_bmp = SelectObject(g_mem_dc, g_mem_bmp);
    if (!g_old_bmp) return false;

    if (!ysx_overlay::CreateDynamicBgraTexture(g_dev, w, h, &g_tex, &g_srv)) return false;
    g_overlay_dirty.store(true);
    return true;
}

void FillRectAlpha(int x, int y, int w, int h, uint32_t bgra) {
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) row[pxx] = bgra;
    }
}

void DrawBorderAlpha(int x, int y, int w, int h, uint32_t bgra, int t = 1) {
    FillRectAlpha(x, y, w, t, bgra);
    FillRectAlpha(x, y + h - t, w, t, bgra);
    FillRectAlpha(x, y, t, h, bgra);
    FillRectAlpha(x + w - t, y, t, h, bgra);
}

void ForceRegionOpaqueText(int x, int y, int w, int h, uint32_t min_alpha = 0xE8) {
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) {
            uint32_t c = row[pxx];
            uint32_t a = (c >> 24) & 0xFF;
            if (a < min_alpha) row[pxx] = (c & 0x00FFFFFF) | (min_alpha << 24);
        }
    }
}

void FixGdiTextAlpha(int x, int y, int w, int h) {
    // GDI DrawText writes RGB and leaves alpha=0; convert any changed pixel back to full alpha!
    if (!g_bmp_bits) return;
    auto* px = static_cast<uint32_t*>(g_bmp_bits);
    int x0 = (std::max)(0, x), y0 = (std::max)(0, y);
    int x1 = (std::min)(g_tex_w, x + w), y1 = (std::min)(g_tex_h, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = px + py * g_tex_w;
        for (int pxx = x0; pxx < x1; ++pxx) {
            uint32_t c = row[pxx];
            if ((c >> 24) == 0 && (c & 0x00FFFFFF) != 0) {
                row[pxx] = c | 0xFF000000;
            }
        }
    }
}

void DrawTextBox(const wchar_t* text, RECT rc, HFONT font, COLORREF color, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    SetBkMode(g_mem_dc, TRANSPARENT);
    SetTextColor(g_mem_dc, color);
    SelectObject(g_mem_dc, font);
    DrawTextW(g_mem_dc, text, -1, &rc, flags);
    FixGdiTextAlpha(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
}

struct UiStrings {
    const wchar_t* title;
    const wchar_t* cnt_ok_fmt;
    const wchar_t* cnt_err_fmt;
    const wchar_t* btn_close;
    const wchar_t* empty_mods;
    const wchar_t* badge_off;
    const wchar_t* badge_core;
    const wchar_t* badge_init_fail;
    const wchar_t* badge_removed;
    const wchar_t* badge_degraded;
    const wchar_t* badge_restart_on;
    const wchar_t* badge_restart_off;
    const wchar_t* badge_unloaded_restart;
    const wchar_t* badge_on_conflict;
    const wchar_t* badge_service;
    const wchar_t* badge_on;
    const wchar_t* badge_unloaded;
    const wchar_t* confirm_title;
    const wchar_t* btn_confirm_yes;
    const wchar_t* btn_confirm_no;
    const wchar_t* note_boot_fail;
    const wchar_t* note_restart;
    const wchar_t* note_help;
    const wchar_t* btn_open_dir;
    const wchar_t* btn_to_title;
    const wchar_t* btn_to_title_wait;
    const wchar_t* tab_labels[5];
    const wchar_t* diag_scroll_fmt;
};

const UiStrings& GetUiStrings(ResolvedLang lang) {
    static const UiStrings kZh{
        L"MOD 管理器", L"%d/%d 生效", L"%d/%d 生效 · %d 异常", L"关闭 [F8]",
        L"暂未发现可选 Mod（放入 YsX PN Mod\\mods\\<名称>\\）",
        L"关闭", L"核心·常驻", L"初始化失败", L"已移除·需重启", L"降级运行",
        L"重启后开启", L"重启后关闭", L"未加载·需重启", L"开启·冲突", L"基础服务", L"开启", L"未加载",
        L"确定强制返回标题？（未保存进度将丢失）", L"确认返回标题", L"取消",
        L"警告：主线程引导异常，部分插件可能未加载（见日志）",
        L"已保存设置！部分资源 Mod 需重启游戏生效。",
        L"按住标题栏拖动 · 点击条目切换 · 滚轮翻页 · 按 F8 收起",
        L"打开 mods 目录", L"回标题界面", L"回标题（未就绪）",
        {L"MOD", L"编号", L"归属", L"依赖", L"读取·存档"},
        L"第 %d-%d / %d 条（滚轮翻页）"
    };
    static const UiStrings kEn{
        L"MOD Manager", L"%d/%d Active", L"%d/%d Active · %d Issue", L"Close [F8]",
        L"No optional MODs found (put in YsX PN Mod\\mods\\<name>\\)",
        L"Off", L"Core", L"Init Failed", L"Removed·Restart", L"Degraded",
        L"Restart: On", L"Restart: Off", L"Unloaded·Restart", L"On·Conflict", L"Service", L"On", L"Unloaded",
        L"Force return to title screen? (Unsaved progress will be lost)", L"Confirm Title", L"Cancel",
        L"Warning: Main-thread bootstrap anomaly; check logs.",
        L"Saved! Some asset MODs require a game restart.",
        L"Drag header to move · Click to toggle · Wheel scroll · F8 to close",
        L"Open mods folder", L"Return to Title", L"Title (Not Ready)",
        {L"MODs", L"IDs", L"Owners", L"Deps", L"IO·Save"},
        L"Lines %d-%d / %d (Mouse wheel)"
    };
    static const UiStrings kJa{
        L"MODマネージャー", L"%d/%d 有効", L"%d/%d 有効 · %d 異常", L"閉じる [F8]",
        L"MODが見つかりません (YsX PN Mod\\mods\\<名前>\\)",
        L"無効", L"コア·常駐", L"初期化失敗", L"削除済·要再起動", L"縮退動作",
        L"再起動後ON", L"再起動後OFF", L"未読込·要再起動", L"有効·競合", L"サービス", L"有効", L"未読込",
        L"タイトル画面へ強制復帰しますか？（未保存データは失われます）", L"タイトルへ戻る", L"キャンセル",
        L"警告：起動ブート異常。一部プラグイン未読込（ログ参照）",
        L"設定を保存しました！一部MODは再起動後に反映されます。",
        L"上部ドラッグで移動 · クリック切替 · ホイールスクロール · F8で閉じる",
        L"modsフォルダを開く", L"タイトル画面へ", L"タイトル(準備中)",
        {L"MOD", L"番号", L"帰属", L"依存", L"読込·セーブ"},
        L"%d-%d / %d 行（ホイールでスクロール）"
    };
    if (lang == ResolvedLang::En) return kEn;
    if (lang == ResolvedLang::Ja) return kJa;
    return kZh;
}

struct DiagLine {
    std::wstring text;
    COLORREF color = RGB(200, 218, 240);
    std::string owner{};
    bool core{}, issue{};
};

// Only exact diagnostic conversions may reach the existing printf call sites.
bool ValidTitleFormat(const wchar_t* source, const std::wstring& value) {
    if (value.empty() || value.size()>512) return false;
    auto text = value.c_str();
    while (true) {
        source = wcschr(source,L'%');
        text = wcschr(text,L'%');
        if (!source || !text) return !source && !text;
        auto n = !wcsncmp(source,L"%llu",4) ? 4 : !wcsncmp(source,L"%ls",3) ? 3 :
                 !wcsncmp(source,L"%d",2) ? 2 : 0;
        if (!n || wcsncmp(source,text,n)) return false;
        source += n;
        text += n;
    }
}

std::vector<DiagLine> BuildDiagLines(int tab, const std::vector<ModEntry>& all_mods, ResolvedLang ui_lang,
                                     TitleModsV2::Lookup lookup = nullptr) {
    std::vector<DiagLine> out;
    const bool zh = (ui_lang == ResolvedLang::Zh);
    const bool ja = (ui_lang == ResolvedLang::Ja);
    std::unordered_map<std::string,std::wstring> translated;
    auto tr = [&](const char* key, const wchar_t* z, const wchar_t* e, const wchar_t* j) -> const wchar_t* {
        if (auto raw = lookup ? lookup(key) : nullptr) {
            auto value = Utf8ToWide(raw);
            if (ValidTitleFormat(e,value)) {
                if (*e == L' ') value.insert(0,L"  ");
                if (*e && e[wcslen(e)-1] == L' ') value += L" ";
                return translated.emplace(key,std::move(value)).first->second.c_str();
            }
        }
        return zh ? z : (ja ? j : e);
    };
    auto statusText = [&](const char* key,const wchar_t* fallback) {
        return tr(key,fallback,fallback,fallback);
    };
    const COLORREF col_hdr  = RGB(255, 220, 125);
    const COLORREF col_ok   = RGB(144, 223, 185);
    const COLORREF col_warn = RGB(255, 206, 92);
    const COLORREF col_err  = RGB(255, 125, 115);
    const COLORREF col_dim  = RGB(165, 185, 210);
    const COLORREF col_info = RGB(205, 225, 248);

    auto reg = static_cast<const YsXRegistrationV1*>(Host_GetService("ysx.registration", 1, nullptr));
    const bool has_reg_diag = reg && reg->size >= offsetof(YsXRegistrationV1, visit_entries) + sizeof(reg->visit_entries) &&
                              reg->generation && reg->visit_entries;

    if (tab == 1) {
        if (!has_reg_diag) {
            out.push_back({tr("diag.unavailable",L"[未验证] ysx.registration 服务尚未就绪或无诊断接口",
                              L"[Unverified] ysx.registration service unavailable",
                              L"[未検証] ysx.registration サービス未準備"), col_warn});
            return out;
        }
        struct Entry { std::string cat, key, val, owner; };
        std::vector<Entry> items;
        reg->visit_entries([](const char* c, const char* k, const char* v, const char* o, void* p) {
            static_cast<std::vector<Entry>*>(p)->push_back({c ? c : "", k ? k : "", v ? v : "", o ? o : ""});
        }, &items);
        uint64_t gen = reg->generation();
        int n_content = 0, n_event = 0, n_area = 0, n_q = 0;
        for (const auto& e : items) {
            if (e.cat == "content") ++n_content;
            else if (e.cat == "event") ++n_event;
            else if (e.cat == "area") ++n_area;
            else if (e.cat == "quarantined") ++n_q;
        }
        wchar_t hdr[160]{};
        _snwprintf_s(hdr, _TRUNCATE, tr("diag.generation",L"世界缓存代次: gen_%llu  |  内容 %d · 事件 %d · 区域 %d · 隔离 %d",
                           L"Published gen_%llu  |  content %d · event %d · area %d · quarantined %d",
                           L"公開世代: gen_%llu  |  内容 %d · イベント %d · 領域 %d · 隔離 %d"),
                   static_cast<unsigned long long>(gen), n_content, n_event, n_area, n_q);
        out.push_back({hdr, n_q > 0 ? col_warn : col_hdr});
        for (const auto& e : items) {
            if (e.cat != "quarantined") continue;
            out.push_back({std::wstring(L"[")+statusText("error",L"ERROR")+L"] " + Utf8ToWide(e.key + " -> " + e.val), col_err});
            out.push_back({tr("diag.fix",L"  修复建议: 检查该包声明/依赖或运行 scripts/ysx.py check",
                              L"  Fix: Inspect package manifests or run scripts/ysx.py check",
                              L"  対処: 宣言・依存を確認するか scripts/ysx.py check を実行"), col_warn});
        }
        for (const auto& cat : {"event", "area", "content"}) {
            for (const auto& e : items) {
                if (e.cat != cat) continue;
                out.push_back({L"[" + Utf8ToWide(e.cat) + L"] " + Utf8ToWide(e.key + " = " + e.val), col_info});
            }
        }
        if (items.empty()) {
            out.push_back({tr("diag.no_ids",L"当前未分配自定义编号。", L"No custom IDs allocated.", L"カスタム番号の割当はありません。"), col_dim});
        }
    } else if (tab == 2) {
        out.push_back({tr("diag.registry",L"── 公共服务注册表 ──", L"-- Service Registry --", L"-- サービス登録 --"), col_hdr});
        {
            std::lock_guard<std::mutex> lk(g_services_mtx);
            for (const auto& s : g_services) {
                out.push_back({Utf8ToWide(s.name + " v" + std::to_string(s.version) + "  <-  " + s.mod_id), col_ok});
            }
        }
        if (has_reg_diag) {
            out.push_back({tr("diag.maps",L"── 地图归属 ──", L"-- Map Ownership --", L"-- マップ帰属 --"), col_hdr});
            struct MapCtx { std::vector<DiagLine>* dst; COLORREF col; bool any; } mc{&out, col_info, false};
            reg->visit_entries([](const char* c, const char* k, const char* v, const char*, void* p) {
                auto* ctx = static_cast<MapCtx*>(p);
                if (c && std::strcmp(c, "map") == 0) {
                    ctx->dst->push_back({Utf8ToWide(std::string(k ? k : "") + "  <-  " + (v ? v : "")), ctx->col});
                    ctx->any = true;
                }
            }, &mc);
            if (!mc.any) out.push_back({tr("diag.no_maps",L"(无自定义地图)", L"(none)", L"(なし)"), col_dim});
        }
        out.push_back({tr("diag.patches",L"── 代码补丁区间 ──", L"-- Claimed Code Patches --", L"-- コードパッチ占有 --"), col_hdr});
        std::unordered_set<std::string> claimed_mods;
        {
            std::lock_guard<std::mutex> lk(g_code_patches_mtx);
            if (g_code_patches.empty()) {
                out.push_back({tr("diag.no_patches",L"(无已申报区间)", L"(none)", L"(なし)"), col_dim});
            }
            for (const auto& cp : g_code_patches) {
                claimed_mods.insert(ToLowerAscii(cp.mod_id));
                wchar_t buf[192]{};
                _snwprintf_s(buf, _TRUNCATE, L"[0x%llX+%zu] %ls  <-  %ls",
                           static_cast<unsigned long long>(cp.start),
                           static_cast<size_t>(cp.end - cp.start),
                           Utf8ToWide(cp.tag).c_str(), Utf8ToWide(cp.mod_id).c_str());
                out.push_back({buf, col_info});
            }
        }
        for (const auto& m : all_mods) {
            if (m.is_core || m.is_service || !m.has_plugin_dll || !IsModSessionEffective(m)) continue;
            if (!claimed_mods.count(ToLowerAscii(m.id))) {
                out.push_back({tr("diag.unclaimed",L"[未验证] 未申报代码区间的原生插件: ",
                                  L"[Unverified] Plugin without patch claims: ",
                                  L"[未検証] パッチ未申告プラグイン: ") + Utf8ToWide(m.id), col_warn});
            }
        }
        out.push_back({tr("diag.hotkeys",L"── 热键注册 ──", L"-- Registered Hotkeys --", L"-- ホットキー登録 --"), col_hdr});
        {
            std::lock_guard<std::mutex> lk(g_hotkeys_mtx);
            out.push_back({std::wstring(L"VK_F8  <-  mod_manager (")+statusText("diag.reserved",L"reserved")+L")", col_dim});
            for (const auto& hk : g_hotkeys) {
                wchar_t buf[128]{};
                _snwprintf_s(buf, _TRUNCATE, L"VK=0x%02X mods=0x%X  <-  %ls", hk.vk_code, hk.modifiers, Utf8ToWide(hk.mod_id).c_str());
                out.push_back({buf, col_info});
            }
        }
        int conflicts = 0;
        for (const auto& m : all_mods) {
            if (m.conflict_count > 0) {
                if (conflicts++ == 0) out.push_back({tr("diag.overlaps",L"── VFS 覆盖重叠 ──", L"-- VFS Override Overlaps --", L"-- VFS重複 --"), col_hdr});
                wchar_t buf[192]{};
                _snwprintf_s(buf, _TRUNCATE, tr("diag.conflict",L"[WARN] %ls 与高优先级包重叠 %d 个文件（按 priority 裁决）",
                                   L"[WARN] %ls overlaps %d file(s) with higher-priority mod",
                                   L"[WARN] %ls は上位MODと %d 件重複"),
                           Utf8ToWide(m.id).c_str(), m.conflict_count);
                out.push_back({buf, col_warn});
            }
        }
    } else if (tab == 3) {
        out.push_back({tr("diag.dependencies",L"── 依赖拓扑与健康状态 ──", L"-- Dependencies & Status --", L"-- 依存関係と状態 --"), col_hdr});
        for (const auto& m : all_mods) {
            std::string reqs;
            for (size_t i = 0; i < m.requires_ids.size(); ++i) {
                if (i) reqs += ",";
                reqs += m.requires_ids[i];
            }
            const wchar_t* st = m.plugin_failed ? statusText("diag.failed",L"FAILED") :
                                m.blocked ? statusText("diag.blocked",L"BLOCKED") :
                                m.plugin_degraded ? statusText("diag.degraded",L"DEGRADED") :
                                IsModSessionEffective(m) ? statusText("diag.active",L"ACTIVE") :
                                m.enabled ? statusText("restart",L"RESTART") : statusText("off",L"OFF");
            COLORREF col = (m.plugin_failed || m.blocked) ? col_err :
                           (m.plugin_degraded ? col_warn : (IsModSessionEffective(m) ? col_ok : col_dim));
            wchar_t buf[256]{};
            _snwprintf_s(buf, _TRUNCATE, L"[%ls] %ls (p=%d)  %ls: %ls",
                       st, Utf8ToWide(m.id).c_str(), m.priority, statusText("diag.requires",L"req"),
                       reqs.empty() ? L"-" : Utf8ToWide(reqs).c_str());
            out.push_back({buf, col, m.id, m.is_core,
                           m.plugin_failed || m.blocked || m.plugin_degraded || m.compat_failed});
            if (!m.status_reason.empty()) {
                out.push_back({L"  -> " + m.status_reason, col_warn});
            }
        }
    } else if (tab == 4) {
        out.push_back({tr("diag.share",L"▶ 存档分享   导出 / 导入与道具编号适配",
            L"> Share saves   Export / import and match item IDs",L"> セーブ共有   入出力・アイテム番号変換"),col_hdr,"@share"});
        if (ysx_compat::published.load(std::memory_order_acquire)) {
            const auto& snapshot=ysx_compat::startup;
            out.push_back({tr("diag.compatibility",L"── 兼容性预检 v1 ──",L"-- Compatibility preflight v1 --",L"-- 互換性チェック v1 --"),col_hdr});
            out.push_back({L"EXE SHA-256  "+Utf8ToWide(snapshot.digest.substr(0,16)),col_info});
            using Source=ysx_compat::Profile::Source;
            out.push_back({snapshot.profile.source==Source::Invalid ?
                tr("diag.invalid",L"规则无效，已停止相关功能",L"Invalid rules. Affected features stopped.",L"ルールが無効です") :
                snapshot.profile.source==Source::External ? tr("diag.external",L"外部规则",L"External rules",L"外部ルール") :
                tr("diag.internal",L"内置规则",L"Built-in rules",L"組み込みルール"),snapshot.profile.source==Source::Invalid?col_err:col_info});
            if (snapshot.digest!=ysx_compat::sample || ysx_compat::Failed("save_core"))
                out.push_back({tr("diag.save_warning",L"扩展存档已停用。原版另存可能丢失 MOD 数据，请保留原存档。",
                                  L"Save extension off. Keep the original slot. A new save may lose MOD data.",
                                  L"拡張保存は無効です。元のセーブを保持してください。"),col_err});
            for(const char* id:{"vfs","language","manager"}) {
                const bool fail=ysx_compat::Failed(id);
                out.push_back({Utf8ToWide(id)+(fail?tr("diag.failed_suffix",L"  直接失败",L"  failed",L"  失敗"):
                    tr("diag.matched_suffix",L"  静态匹配",L"  matched",L"  一致")),fail?col_err:col_ok});
            }
            for (const auto& m:all_mods) {
                if(m.is_core)continue;
                const auto* c=CoreFor(m.id);
                int status=snapshot.Query(c?c->id:m.id.c_str());
                auto label=m.compat_failed || m.plugin_failed ? tr("diag.failed",L"直接失败",L"failed",L"失敗") :
                    m.blocked ? tr("diag.blocked",L"依赖或能力阻断",L"blocked",L"依存先が無効") :
                    !m.enabled ? tr("diag.disabled",L"已禁用",L"disabled",L"無効") :
                    status==YSX_COMPAT_UNLISTED ? tr("diag.unlisted",L"无直接规则",L"no direct rule",L"直接ルールなし") :
                    tr("diag.matched",L"静态匹配",L"matched",L"一致");
                out.push_back({Utf8ToWide(m.id)+L"  "+label,m.compat_failed||m.plugin_failed?col_err:m.blocked?col_warn:col_info});
            }
        }
        out.push_back({tr("diag.trace",L"── 运行时 VFS 与追踪 ──", L"-- Runtime VFS & Trace --", L"-- VFSとトレース --"), col_hdr});
        const int idx_cnt = g_vfs_index_count.load(std::memory_order_acquire);
        const int rsv_cnt = g_vfs_cb_count.load(std::memory_order_acquire);
        wchar_t buf[192]{};
        _snwprintf_s(buf, _TRUNCATE, tr("diag.index",L"VFS 散文件索引: %d  |  活动解析器插件: %d",
                           L"VFS Indexed Overrides: %d  |  Active Resolvers: %d",
                           L"VFSインデックス: %d  |  有効リゾルバ: %d"), idx_cnt, rsv_cnt);
        out.push_back({buf, col_info});
        std::wstring trace_ini = Utf8ToWide(GetExeDir() + "YsX PN Mod\\config\\resource_trace.ini");
        const int trace_on = GetPrivateProfileIntW(L"trace", L"enabled", 0, trace_ini.c_str());
        wchar_t trace_match[64]{};
        GetPrivateProfileStringW(L"trace", L"match", L"", trace_match, 64, trace_ini.c_str());
        if (trace_on == 1 && trace_match[0] != L'\0') {
            out.push_back({tr("diag.tracing",L"资源追踪: 已启用（详见 logs\\vfs_trace.log）",
                              L"Resource Trace: ON (see logs\\vfs_trace.log)",
                              L"リソース追跡: ON (logs\\vfs_trace.log)"), col_ok});
        } else {
            out.push_back({tr("diag.trace_off",L"资源追踪: [未验证] 默认关闭（可在 config\\resource_trace.ini 开启）",
                              L"Resource Trace: [Unverified] OFF (enable in config\\resource_trace.ini)",
                              L"リソース追跡: [未検証] OFF (config\\resource_trace.ini で有効化)"), col_warn});
        }
        {
            std::lock_guard<std::mutex> lk(g_vfs_cb_mtx);
            for (const auto& r : g_vfs_cbs) {
                _snwprintf_s(buf, _TRUNCATE, L"  %ls: %ls (p=%d, %ls)",statusText("diag.resolver",L"resolver"),
                           Utf8ToWide(r.mod_id).c_str(), r.priority, r.active ? statusText("on",L"ON") : statusText("off",L"OFF"));
                out.push_back({buf, r.active ? col_ok : col_dim});
            }
        }
        out.push_back({tr("diag.session",L"── 存档会话与权限状态 ──", L"-- Save Session & Permissions --", L"-- セーブと権限状態 --"), col_hdr});
        YsXWallSnapshot wall{sizeof(wall)};
        auto sys = static_cast<const YsXSystemV1*>(Host_GetService("ysx.system", 1, nullptr));
        if (sys && sys->size >= offsetof(YsXSystemV1, wall_snapshot) + sizeof(sys->wall_snapshot) && sys->wall_snapshot && sys->wall_snapshot(&wall)) {
            _snwprintf_s(buf, _TRUNCATE, tr("diag.access",L"会话 #%llu  |  可写: %ls  |  显式区域: %ls",
                               L"Session #%llu  |  Writable: %ls  |  Explicit Scope: %ls",
                               L"セッション #%llu  |  書込可: %ls  |  明示範囲: %ls"),
                       static_cast<unsigned long long>(wall.session),
                       wall.ready ? statusText("diag.yes",L"YES") : statusText("diag.no",L"NO"),
                       wall.explicit_scope ? statusText("diag.yes",L"YES") : statusText("diag.no",L"NO"));
            out.push_back({buf, wall.ready ? col_ok : col_warn});
            _snwprintf_s(buf, _TRUNCATE, tr("diag.wall",L"爬墙权限: 永久=%ls  基础=%ls  临时通过=%llu / 查询=%llu",
                               L"Wall run: unlock=%ls  base=%ls  temp=%llu / checks=%llu",
                               L"壁走り: 解放=%ls  基本=%ls  一時=%llu / 照会=%llu"),
                       wall.unlocked ? statusText("on",L"ON") : statusText("off",L"OFF"),
                       wall.base_allowed ? statusText("on",L"ON") : statusText("off",L"OFF"),
                       static_cast<unsigned long long>(wall.temporary_checks),
                       static_cast<unsigned long long>(wall.checks));
            out.push_back({buf, col_info});
        } else {
            out.push_back({tr("diag.no_snapshot",L"[未验证] ysx.system 快照不可用",
                              L"[Unverified] ysx.system snapshot unavailable",
                              L"[未検証] ysx.system スナップショット不可"), col_warn});
        }
        out.push_back({tr("diag.packages",L"── 存档跟踪包清单 ──", L"-- Save-Tracked Packages --", L"-- セーブ追跡パッケージ --"), col_hdr});
        int pkg_cnt = 0;
        for (const auto& m : all_mods) {
            if (m.is_core || m.is_service || m.save_uuid.empty()) continue;
            ++pkg_cnt;
            std::string short_uid = m.save_uuid.size() > 8 ? m.save_uuid.substr(0, 8) : m.save_uuid;
            out.push_back({Utf8ToWide(m.id + " v" + (m.package_version.empty() ? "?" : m.package_version) +
                                      " [" + short_uid + "]"), col_info});
        }
        if (pkg_cnt == 0) out.push_back({tr("diag.no_packages",L"(无带 UUID 的内容包)", L"(none)", L"(なし)"), col_dim});
    }
    return out;
}

const wchar_t* GetLangButtonLabel(UiLangPref pref, ResolvedLang resolved) {
    if (pref == UiLangPref::Auto) {
        if (resolved == ResolvedLang::Ja) return L"言語：自動";
        if (resolved == ResolvedLang::En) return L"Lang: Auto";
        return L"语言：自动";
    }
    if (pref == UiLangPref::Zh) return L"语言：简中";
    if (pref == UiLangPref::En) return L"Lang: Eng";
    return L"言語：日本語";
}

void PaintOverlay(int client_w, int client_h) {
    const int panel_w = 540;
    const int row_h = 54;

    std::vector<ModEntry> all_mods_copy;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        all_mods_copy = g_mods;
    }
    std::vector<ModEntry> mods_copy = all_mods_copy;

    const auto lang_pref = static_cast<UiLangPref>(g_ui_lang_pref.load(std::memory_order_acquire));
    const ResolvedLang ui_lang = ResolveUiLang(mods_copy);
    const UiStrings& ui = GetUiStrings(ui_lang);
    bool health[sizeof(kCores)/sizeof(kCores[0])]{};
    {
        std::lock_guard<std::mutex> lock(g_services_mtx);
        for (const auto& m : mods_copy) {
            auto c = CoreFor(m.id);
            if (!c || !m.has_plugin_dll || m.plugin_degraded || !IsModSessionEffective(m)) continue;
            for (const auto& service : g_services)
                if (service.mod_id == m.id && service.name == c->service && service.iface_ptr && service.version)
                    health[c-kCores] = true;
        }
    }
    mods_copy.erase(std::remove_if(mods_copy.begin(), mods_copy.end(), [](const ModEntry& m){
        return m.is_core || CoreFor(m.id);
    }),mods_copy.end());
    const auto mod_tree = BuildModDisplayTree(mods_copy);

    const bool open = g_panel_open.load();
    const int desc_x = 52;
    const int desc_r = panel_w - 114;
    const int desc_pad_top = 29;
    const int desc_pad_bot = 10;

    if ((!g_mem_dc || !g_old_bmp) && !EnsureCanvas(panel_w, 64)) return;

    const int tab_bar_h = 30;
    std::vector<int> row_heights;
    int total_rows_h = 0;
    std::vector<DiagLine> diag_lines;
    constexpr int kDiagVisibleRows = 16;
    constexpr int kDiagLineH = 22;

    if (g_active_tab == 0) {
        if (mod_tree.empty()) {
            total_rows_h = row_h;
        } else {
            SelectObject(g_mem_dc, g_font_small);
            row_heights.reserve(mod_tree.size());
            for (const auto& item : mod_tree) {
                const auto& m = mods_copy[item.index];
                const int indent = (std::min)(item.depth, 3) * 24;
                int dh = 18;
                const wchar_t* loc_desc = GetModLocalizedDesc(m, ui_lang);
                if (loc_desc && loc_desc[0]) {
                    RECT calc_rc{0, 0, (std::max)(80, desc_r - (desc_x + indent)), 0};
                    DrawTextW(g_mem_dc, loc_desc, -1, &calc_rc,
                              DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
                    dh = (std::max)(18, static_cast<int>(calc_rc.bottom - calc_rc.top));
                }
                const int rh = (std::max)(58, desc_pad_top + dh + desc_pad_bot);
                row_heights.push_back(rh);
                total_rows_h += rh;
            }
        }
    } else {
        diag_lines = BuildDiagLines(g_active_tab, all_mods_copy, ui_lang);
        g_diag_total_lines = static_cast<int>(diag_lines.size());
        const int max_scroll = (std::max)(0, g_diag_total_lines - kDiagVisibleRows);
        g_diag_scroll = (std::max)(0, (std::min)(g_diag_scroll, max_scroll));
        total_rows_h = kDiagVisibleRows * kDiagLineH + 28;
    }

    constexpr int kCoreCount = static_cast<int>(sizeof(kCores) / sizeof(kCores[0]));
    int bad_cores[kCoreCount]{};
    int bad_core_cnt = 0;
    for (int n = 0; n < kCoreCount; ++n) {
        if (!health[n]) bad_cores[bad_core_cnt++] = n;
    }
    // Tab 0 collapses healthy cores into one compact 22px line (reclaiming ~88px for the MOD list);
    // only expands per-core error rows when any core fails. Wall-run diagnostics live in Tab 4.
    const int core_rows = (bad_core_cnt == 0) ? 1 : ((bad_core_cnt + 1) / 2);
    const int core_height = (g_active_tab == 0) ? (core_rows * 22) : 0;
    const int chrome_h = 52 + tab_bar_h + core_height + 72;
    int visible_rows_h = total_rows_h;
    int mod_start_idx = 0;
    int mod_end_idx = static_cast<int>(mods_copy.size());
    bool mod_scrolled = false;
    if (g_active_tab == 0 && !mods_copy.empty()) {
        const int max_list_h = (std::max)(180, client_h - 40 - chrome_h);
        if (total_rows_h > max_list_h) {
            mod_scrolled = true;
            const int avail_h = (std::max)(120, max_list_h - 20);
            int max_start = static_cast<int>(mods_copy.size()) - 1;
            int tail_h = 0;
            for (int k = static_cast<int>(mods_copy.size()) - 1; k >= 0; --k) {
                if (tail_h + row_heights[k] > avail_h && k < static_cast<int>(mods_copy.size()) - 1) break;
                tail_h += row_heights[k];
                max_start = k;
            }
            g_mod_max_scroll = (std::max)(0, max_start);
            g_mod_scroll = (std::max)(0, (std::min)(g_mod_scroll, g_mod_max_scroll));
            mod_start_idx = g_mod_scroll;
            int acc_h = 0;
            mod_end_idx = mod_start_idx;
            while (mod_end_idx < static_cast<int>(mods_copy.size())) {
                if (mod_end_idx > mod_start_idx && acc_h + row_heights[mod_end_idx] > avail_h) break;
                acc_h += row_heights[mod_end_idx++];
            }
            visible_rows_h = acc_h + 20;
        } else {
            g_mod_scroll = 0;
            g_mod_max_scroll = 0;
        }
    } else if (g_active_tab == 0) {
        g_mod_scroll = 0;
        g_mod_max_scroll = 0;
    }
    const int panel_h = chrome_h + visible_rows_h;
    const int canvas_w = panel_w;
    const int canvas_h = panel_h;

    if (!EnsureCanvas(canvas_w, canvas_h)) return;
    std::memset(g_bmp_bits, 0, static_cast<size_t>(canvas_w) * canvas_h * 4);

    if (!g_pos_inited) {
        g_panel_x = (client_w - canvas_w) / 2;
        g_panel_y = (client_h - canvas_h) / 2;
        g_pos_inited = true;
    }
    const int max_x = (std::max)(0, client_w - canvas_w);
    const int max_y = (std::max)(0, client_h - canvas_h);
    g_panel_x = (std::max)(0, (std::min)(g_panel_x, max_x));
    g_panel_y = (std::max)(0, (std::min)(g_panel_y, max_y));

    const int anchor_x = g_panel_x;
    const int anchor_y = g_panel_y;

    g_row_rects.clear();
    for (auto& b : g_buttons) b.rect = {0, 0, 0, 0};
    g_header_rect = {0, 0, 0, 0};
    g_panel_rect = {anchor_x, anchor_y, anchor_x + panel_w, anchor_y + panel_h};

    auto draw_button = [&](BtnId id, int bx, int by, int bw, int bh,
                           const wchar_t* label, uint32_t bg, uint32_t border,
                           COLORREF text_col, bool interactive = true) {
        FillRectAlpha(bx, by, bw, bh, bg);
        DrawBorderAlpha(bx, by, bw, bh, border, 1);
        DrawTextBox(label, {bx, by, bx + bw, by + bh}, g_font_small,
                    text_col, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        g_buttons[id].rect = interactive
            ? RECT{anchor_x + bx, anchor_y + by, anchor_x + bx + bw, anchor_y + by + bh}
            : RECT{0, 0, 0, 0};
    };

    if (open) {
        const int py = 0;

        // Main panel body
        FillRectAlpha(0, py, panel_w, panel_h, 0xEC0D1420);
        DrawBorderAlpha(0, py, panel_w, panel_h, 0xFF5D7FA8, 1);
        // Draggable header strip
        FillRectAlpha(1, py + 1, panel_w - 2, 46, 0xFF172235);
        FillRectAlpha(1, py + 46, panel_w - 2, 1, 0xFF3E597A);
        g_header_rect = {anchor_x + 1, anchor_y + 1, anchor_x + panel_w - 1, anchor_y + 46};

        DrawTextBox(ui.title, {16, py + 2, 182, py + 46}, g_font_title, RGB(255, 220, 125));
        wchar_t cnt_buf[80]{};
        int eff_cnt = 0;
        int err_cnt = 0;
        for (const auto& m : mods_copy) {
            if (IsModSessionEffective(m)) ++eff_cnt;
            if (m.blocked || m.plugin_failed || m.plugin_degraded) ++err_cnt;
        }
        if (err_cnt > 0) {
            swprintf_s(cnt_buf, ui.cnt_err_fmt, eff_cnt, static_cast<int>(mods_copy.size()), err_cnt);
        } else {
            swprintf_s(cnt_buf, ui.cnt_ok_fmt, eff_cnt, static_cast<int>(mods_copy.size()));
        }
        DrawTextBox(cnt_buf, {178, py + 2, panel_w - 196, py + 46}, g_font_small,
                    err_cnt > 0 ? RGB(255, 180, 120) : RGB(170, 200, 235),
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

        // Language switch button inside header strip
        const bool hl = g_buttons[BTN_LANG].hover;
        draw_button(BTN_LANG, panel_w - 188, py + 10, 92, 26, GetLangButtonLabel(lang_pref, ui_lang),
                    hl ? 0xFF355070 : 0xFF1D2E46, hl ? 0xFFFFD86B : 0xFF4F6C90,
                    hl ? RGB(255, 224, 128) : RGB(205, 225, 250));

        // Close button inside header strip
        const bool hc = g_buttons[BTN_CLOSE].hover;
        draw_button(BTN_CLOSE, panel_w - 90, py + 10, 78, 26, ui.btn_close,
                    hc ? 0xFF3A4E6E : 0xFF22324A, hc ? 0xFFFFD86B : 0xFF567399,
                    hc ? RGB(255, 224, 128) : RGB(220, 235, 255));

        int ry = py + 50;
        const int tab_pad = 12;
        const int tab_gap = 6;
        const int tab_w = (panel_w - tab_pad * 2 - tab_gap * 4) / 5;
        for (int t = 0; t < 5; ++t) {
            const BtnId bid = static_cast<BtnId>(BTN_TAB_MODS + t);
            const bool active_t = (g_active_tab == t);
            const bool hov_t = g_buttons[bid].hover;
            const int tx = tab_pad + t * (tab_w + tab_gap);
            draw_button(bid, tx, ry, tab_w, 24, ui.tab_labels[t],
                        active_t ? 0xFF284366 : (hov_t ? 0xFF213552 : 0xFF131D2E),
                        active_t ? 0xFFFFD86B : (hov_t ? 0xFF6B8EB8 : 0xFF344866),
                        active_t ? RGB(255, 224, 128) : (hov_t ? RGB(230, 242, 255) : RGB(175, 195, 220)));
        }
        ry += tab_bar_h;

        if (g_active_tab == 0) {
        if (bad_core_cnt == 0) {
            wchar_t core_line[64]{};
            const wchar_t* fmt = ui_lang == ResolvedLang::Zh ? L"核心服务  %d/%d 正常" :
                                 ui_lang == ResolvedLang::Ja ? L"コアサービス  %d/%d 正常" :
                                 L"Core Services  %d/%d OK";
            swprintf_s(core_line, fmt, kCoreCount, kCoreCount);
            DrawTextBox(core_line, {16, ry, panel_w - 16, ry + 22}, g_font_small,
                        RGB(144, 223, 185), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int bi = 0; bi < bad_core_cnt; ++bi) {
                const int n = bad_cores[bi];
                const int x = 16 + (bi % 2) * (panel_w / 2), y = ry + (bi / 2) * 22;
                auto label = Utf8ToWide(kCores[n].id);
                label += ui_lang == ResolvedLang::Zh ? L" 不正常" :
                         ui_lang == ResolvedLang::Ja ? L" 異常" : L" Error";
                DrawTextBox(label.c_str(), {x, y, x + panel_w / 2 - 20, y + 22}, g_font_small,
                            RGB(255, 138, 119), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
        }
        ry += core_height;
        if (mod_tree.empty()) {
            DrawTextBox(ui.empty_mods,
                        {16, ry, panel_w - 16, ry + row_h}, g_font_small, RGB(175, 190, 210),
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            for (int i = mod_start_idx; i < mod_end_idx; ++i) {
                const auto& item = mod_tree[i];
                const auto& m = mods_copy[item.index];
                const int rh = row_heights[i];
                const int vis_idx = i - mod_start_idx;
                const bool hov = (!m.locked && vis_idx == g_hover_row);
                const int indent = (std::min)(item.depth, 3) * 24;
                const int card_x = 8 + indent;
                const int card_w = panel_w - 16 - indent;

                // Draw tree guide lines linking child MODs to their parent card
                if (item.depth > 0) {
                    const uint32_t stem_col = 0xFF4C6588;
                    const uint32_t conn_col = hov ? 0xFFFFD86B : (m.enabled ? 0xFF56B898 : 0xFF506B8E);
                    for (int d = 0; d < item.depth - 1; ++d) {
                        if (item.ancestor_has_next & (1u << d)) {
                            const int gx = 8 + d * 24 + 10;
                            FillRectAlpha(gx, ry, 2, rh, stem_col);
                        }
                    }
                    const int gx = 8 + (item.depth - 1) * 24 + 10;
                    const int mid_y = ry + rh / 2;
                    const int stem_top = (vis_idx > 0) ? (ry - 3) : ry;
                    const int stem_bot = item.is_last_child ? (mid_y + 1) : (ry + rh);
                    if (stem_bot > stem_top) {
                        FillRectAlpha(gx, stem_top, 2, stem_bot - stem_top, conn_col);
                    }
                    FillRectAlpha(gx, mid_y - 1, card_x - gx, 2, conn_col);
                }

                FillRectAlpha(card_x, ry + 3, card_w, rh - 6,
                              m.locked ? 0xFF142136 : (hov ? 0xFF21314C : (item.depth > 0 ? 0xFF111A28 : 0xFF131C2B)));
                DrawBorderAlpha(card_x, ry + 3, card_w, rh - 6,
                                m.locked ? 0xFF3E6888 : (hov ? 0xFFFFD86B : (m.enabled ? 0xFF3B6E5C : 0xFF2E3C52)), 1);
                if (item.depth > 0) {
                    FillRectAlpha(card_x + 1, ry + 4, 3, rh - 8,
                                  hov ? 0xFFFFD86B : (m.enabled ? 0xFF3E8E76 : 0xFF425978));
                }

                // Checkbox
                int cbx = 20 + indent, cby = ry + (rh - 20) / 2;
                if (m.locked) {
                    FillRectAlpha(cbx, cby, 20, 20, 0xFF225577);
                    DrawBorderAlpha(cbx, cby, 20, 20, 0xFF70B8E8, 1);
                    DrawTextBox(L"✓", {cbx, cby - 1, cbx + 20, cby + 20}, g_font_body,
                                RGB(215, 240, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                } else {
                    FillRectAlpha(cbx, cby, 20, 20, m.enabled ? 0xFF2B8A6E : 0xFF1B2433);
                    DrawBorderAlpha(cbx, cby, 20, 20, m.enabled ? 0xFF7CE8C4 : 0xFF6B7F99, 1);
                    if (m.enabled) {
                        DrawTextBox(L"✓", {cbx, cby - 1, cbx + 20, cby + 20}, g_font_body,
                                    RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    }
                }

                // Localized Name + Wrapped Desc
                const int text_x = desc_x + indent;
                const wchar_t* loc_name = GetModLocalizedName(m, ui_lang);
                const wchar_t* loc_desc = GetModLocalizedDesc(m, ui_lang);
                const COLORREF name_col = m.locked ? RGB(180, 228, 255)
                    : (m.is_service && m.enabled ? RGB(190, 238, 255)
                    : (m.enabled ? RGB(240, 246, 255) : RGB(155, 170, 190)));
                DrawTextBox(loc_name, {text_x, ry + 6, desc_r, ry + 28}, g_font_body, name_col);
                DrawTextBox(loc_desc, {text_x, ry + desc_pad_top, desc_r, ry + rh - desc_pad_bot},
                            g_font_small, RGB(145, 165, 192),
                            DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

                // Status badge (locked / blocked / failed / pending restart / unloaded / conflict / service / active)
                const wchar_t* badge = ui.badge_off;
                COLORREF badge_col = RGB(165, 175, 190);
                if (m.is_core) {
                    badge = ui.badge_core;
                    badge_col = RGB(130, 215, 255);
                } else if (m.blocked && !m.status_reason.empty()) {
                    badge = m.status_reason.c_str();
                    badge_col = RGB(255, 115, 115);
                } else if (m.plugin_failed) {
                    badge = !m.status_reason.empty() ? m.status_reason.c_str() : ui.badge_init_fail;
                    badge_col = RGB(255, 115, 115);
                } else if (m.removed_pending_restart) {
                    badge = ui.badge_removed;
                    badge_col = RGB(255, 206, 92);
                } else if (m.plugin_degraded && m.enabled) {
                    badge = !m.status_reason.empty() ? m.status_reason.c_str() : ui.badge_degraded;
                    badge_col = RGB(255, 190, 85);
                } else if (m.is_service) {
                    badge = ui.badge_service;
                    badge_col = RGB(110, 218, 255);
                } else if (m.locked) {
                    badge = ui.badge_core;
                    badge_col = RGB(130, 215, 255);
                } else if (!m.hot_toggle && m.enabled && !m.session_active) {
                    badge = ui.badge_restart_on;
                    badge_col = RGB(255, 206, 92);
                } else if (!m.hot_toggle && !m.enabled && m.session_active) {
                    badge = ui.badge_restart_off;
                    badge_col = RGB(255, 206, 92);
                } else if (m.plugin_unloaded && m.enabled) {
                    badge = ui.badge_unloaded_restart;
                    badge_col = RGB(255, 206, 92);
                } else if (m.enabled && m.conflict_count > 0) {
                    badge = ui.badge_on_conflict;
                    badge_col = RGB(255, 206, 92);
                } else if (m.enabled) {
                    badge = ui.badge_on;
                    badge_col = RGB(118, 232, 185);
                } else if (m.plugin_unloaded) {
                    badge = ui.badge_unloaded;
                    badge_col = RGB(135, 148, 165);
                }
                DrawTextBox(badge, {panel_w - 112, ry + 4, panel_w - 16, ry + rh - 4},
                            g_font_small, badge_col,
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                g_row_rects.push_back({{anchor_x + card_x, anchor_y + ry + 3, anchor_x + panel_w - 8, anchor_y + ry + rh - 3}, m.id});
                ry += rh;
            }
            if (mod_scrolled) {
                wchar_t pg[96]{};
                swprintf_s(pg, ui.diag_scroll_fmt, mod_start_idx + 1, mod_end_idx, static_cast<int>(mods_copy.size()));
                DrawTextBox(pg, {16, ry, panel_w - 16, ry + 20}, g_font_small, RGB(145, 175, 210),
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
        }
        } else {
            const int box_x = 12, box_w = panel_w - 24, box_h = kDiagVisibleRows * kDiagLineH + 22;
            FillRectAlpha(box_x, ry + 2, box_w, box_h, 0xFF0E1624);
            DrawBorderAlpha(box_x, ry + 2, box_w, box_h, 0xFF2D4362, 1);
            const int start = g_diag_scroll;
            const int end = (std::min)(static_cast<int>(diag_lines.size()), start + kDiagVisibleRows);
            for (int idx = start; idx < end; ++idx) {
                const int ly = ry + 6 + (idx - start) * kDiagLineH;
                if (g_active_tab==4 && diag_lines[idx].owner=="@share")
                    g_row_rects.push_back({{anchor_x+box_x,anchor_y+ly,anchor_x+box_x+box_w,anchor_y+ly+kDiagLineH},"@share"});
                DrawTextBox(diag_lines[idx].text.c_str(), {box_x + 10, ly, box_x + box_w - 10, ly + kDiagLineH},
                            g_font_small, diag_lines[idx].color,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
            if (!diag_lines.empty()) {
                wchar_t pg[96]{};
                swprintf_s(pg, ui.diag_scroll_fmt, start + 1, end, static_cast<int>(diag_lines.size()));
                DrawTextBox(pg, {box_x + 10, ry + box_h - 18, box_x + box_w - 10, ry + box_h},
                            g_font_small, RGB(135, 160, 190), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            }
        }

        // Footer bar
        const int fy = py + panel_h - 66;
        FillRectAlpha(1, fy, panel_w - 2, 1, 0xFF31445E);

        if (g_confirm_to_title) {
            DrawTextBox(ui.confirm_title, {16, fy + 6, panel_w - 16, fy + 28},
                        g_font_small, RGB(255, 168, 120));
            const bool hy = g_buttons[BTN_CONFIRM_YES].hover;
            const bool hn = g_buttons[BTN_CONFIRM_NO].hover;
            draw_button(BTN_CONFIRM_YES, 16, fy + 32, 142, 26, ui.btn_confirm_yes,
                        hy ? 0xFF8C2D2D : 0xFF632020, hy ? 0xFFFFB070 : 0xFFC75B5B,
                        RGB(255, 235, 225));
            draw_button(BTN_CONFIRM_NO, 16 + 142 + 12, fy + 32, 96, 26, ui.btn_confirm_no,
                        hn ? 0xFF2B4163 : 0xFF1A2840, hn ? 0xFFFFD86B : 0xFF567399,
                        RGB(220, 235, 255));
        } else {
            const bool boot_fail = g_bootstrap_failed.load(std::memory_order_acquire);
            const bool need_restart = g_needs_restart_note.load(std::memory_order_acquire);
            const wchar_t* note = boot_fail
                ? ui.note_boot_fail
                : (need_restart ? ui.note_restart : ui.note_help);
            const COLORREF note_col = boot_fail
                ? RGB(255, 115, 115)
                : (need_restart ? RGB(255, 212, 102) : RGB(155, 175, 200));
            DrawTextBox(note, {16, fy + 6, panel_w - 16, fy + 28}, g_font_small, note_col);

            const bool ho = g_buttons[BTN_OPEN_DIR].hover;
            draw_button(BTN_OPEN_DIR, 16, fy + 32, 148, 26, ui.btn_open_dir,
                        ho ? 0xFF2B4163 : 0xFF1A2840, ho ? 0xFFFFD86B : 0xFF567399,
                        RGB(220, 235, 255));

            const bool title_ready = g_ret_title_ready.load();
            const bool ht = g_buttons[BTN_TO_TITLE].hover;
            draw_button(BTN_TO_TITLE, panel_w - 16 - 138, fy + 32, 138, 26,
                        title_ready ? ui.btn_to_title : ui.btn_to_title_wait,
                        !title_ready ? 0xFF1A1F28 : (ht ? 0xFF5C2828 : 0xFF3A1E24),
                        !title_ready ? 0xFF3A4454 : (ht ? 0xFFFFB070 : 0xFF9E4B4B),
                        title_ready ? RGB(255, 210, 200) : RGB(120, 130, 145),
                        title_ready);
        }

        // Ensure readable alpha across solid panel (preserve GDI text alpha)
        ForceRegionOpaqueText(0, py, panel_w, panel_h, 0xE6);
    }

    if (ysx_overlay::UploadBgraTexture(g_ctx, g_tex, g_bmp_bits, canvas_w, canvas_h))
        g_overlay_dirty.store(false);
}

bool PtInRectSimple(const RECT& r, int x, int y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

using GetRawInputBuffer_Fn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
using Qpc_Fn = BOOL(WINAPI*)(LARGE_INTEGER*);

GetRawInputBuffer_Fn g_orig_GetRawInputBuffer = nullptr;
Qpc_Fn g_orig_QPC = nullptr;
std::atomic<int64_t> g_pause_start_real_qpc{0};
std::atomic<int64_t> g_paused_qpc_total{0};
std::atomic<uint32_t> g_qpc_calls_this_frame{0};
std::atomic<int64_t> g_last_returned_qpc{0};

UINT WINAPI Hook_GetRawInputBuffer(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader) {
    if (g_panel_open.load(std::memory_order_relaxed) || g_photo_input.blockingRaw()) {
        // Even a size-only poll must consume queued data, never fill the game buffer.
        if (g_orig_GetRawInputBuffer)
            PhotoInput::drain(g_orig_GetRawInputBuffer,cbSizeHeader);
        if (pcbSize) *pcbSize = 0;
        return 0;
    }
    return g_orig_GetRawInputBuffer ? g_orig_GetRawInputBuffer(pData, pcbSize, cbSizeHeader) : 0;
}

BOOL WINAPI Hook_QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount) {
    if (!g_orig_QPC) return QueryPerformanceCounter(lpPerformanceCount);
    LARGE_INTEGER real_now{};
    if (!g_orig_QPC(&real_now)) return FALSE;
    if (!lpPerformanceCount) return TRUE;

    const int64_t paused_total = g_paused_qpc_total.load(std::memory_order_relaxed);
    int64_t out_qpc = real_now.QuadPart - paused_total;
    if (g_panel_open.load(std::memory_order_relaxed)) {
        // Deadlock guard: if something spin-waits on QPC in the same Present frame, let real time pass.
        const uint32_t n = g_qpc_calls_this_frame.fetch_add(1, std::memory_order_relaxed);
        if (n < 200) {
            const int64_t start = g_pause_start_real_qpc.load(std::memory_order_relaxed);
            if (start > 0) {
                out_qpc = start - paused_total;
            }
        }
    }
    // Enforce strict monotonicity so QPC never moves backward across spin-guard transitions.
    int64_t prev = g_last_returned_qpc.load(std::memory_order_relaxed);
    while (true) {
        if (out_qpc < prev) {
            out_qpc = prev;
            break;
        }
        if (g_last_returned_qpc.compare_exchange_weak(prev, out_qpc, std::memory_order_relaxed)) {
            break;
        }
    }
    lpPerformanceCount->QuadPart = out_qpc;
    return TRUE;
}

int g_cursor_show_delta = 0;

void SetPanelOpen(bool open) {
    const bool prev = g_panel_open.exchange(open);
    if (open) g_photo_input.clear();
    if (open == prev) return;

    if (open) {
        if (g_orig_QPC) {
            LARGE_INTEGER now{};
            if (g_orig_QPC(&now)) {
                g_pause_start_real_qpc.store(now.QuadPart, std::memory_order_release);
            }
        }
        g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
        std::vector<std::string> removed_ids;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            ++g_cleanup_depth;
            ScanModsLocked(true, &removed_ids);
        }
        for (const auto& rid : removed_ids) {
            CleanupModHostResources(rid.c_str());
        }
        bool committed_rev = false;
        {
            std::lock_guard<std::mutex> lk(g_mods_mtx);
            --g_cleanup_depth;
            committed_rev = PublishEffectiveStateLocked(!removed_ids.empty());
        }
        if (committed_rev) {
            NotifyEffectiveModsChanged();
        }
        DrainPluginToggleDispatcher();
        g_confirm_to_title = false;
        ClipCursor(nullptr);
        int safety = 0;
        while (safety++ < 16) {
            const int cnt = ShowCursor(TRUE);
            ++g_cursor_show_delta;
            if (cnt >= 0) break;
        }
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
    } else {
        if (g_dragging) {
            g_dragging = false;
            ReleaseCapture();
        }
        g_confirm_to_title = false;
        for (auto& b : g_buttons) b.Reset();
        g_hover_row = -1;
        g_header_rect = {0, 0, 0, 0};
        g_panel_rect = {0, 0, 0, 0};
        g_row_rects.clear();
        while (g_cursor_show_delta > 0) {
            ShowCursor(FALSE);
            --g_cursor_show_delta;
        }
        if (g_orig_QPC) {
            LARGE_INTEGER now{};
            if (g_orig_QPC(&now)) {
                const int64_t start = g_pause_start_real_qpc.exchange(0, std::memory_order_acq_rel);
                if (start > 0 && now.QuadPart > start) {
                    const int64_t delta = now.QuadPart - start;
                    const int64_t last_ret = g_last_returned_qpc.load(std::memory_order_acquire);
                    const int64_t cur_total = g_paused_qpc_total.load(std::memory_order_acquire);
                    int64_t target_total = cur_total + delta;
                    // Clamp so (now - target_total) >= last_ret: prevents clock stall if >200 spin-guard fired.
                    const int64_t max_total = now.QuadPart - last_ret;
                    if (last_ret > 0 && target_total > max_total) {
                        target_total = max_total;
                    }
                    if (target_total > cur_total) {
                        g_paused_qpc_total.store(target_total, std::memory_order_release);
                    }
                }
            }
        }
    }
    g_overlay_dirty.store(true);
}

void ToggleManagedMod(const char* clicked_id) {
    if (!clicked_id || !*clicked_id) return;
    if (!strcmp(clicked_id,"@share")) {
        const auto dir=Utf8ToWide(GetExeDir()+"YsX PN Mod\\tools");
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",(dir+L"\\SaveShare.exe").c_str(),
            nullptr,dir.c_str(),SW_SHOWNORMAL))<=32)
            MessageBoxW(nullptr,L"Cannot open YsX PN Mod\\tools\\SaveShare.exe",L"Save Share",MB_ICONERROR);
        return;
    }
    bool eff_changed = false;
    {
        std::lock_guard<std::mutex> lk(g_mods_mtx);
        ModEntry* target = nullptr;
        for (auto& m : g_mods) {
            if (_stricmp(m.id.c_str(), clicked_id) == 0) {
                target = &m;
                break;
            }
        }
        if (target) {
            if (target->is_core || target->locked) {
                LogInfo("MODMGR", "TOGGLE_LOCKED", target->id + " is core/locked and cannot be disabled.");
                return;
            }
            target->enabled = !target->enabled;
            // Linked parent-child toggle: disabling a parent cascades off its child MODs;
            // enabling a child automatically enables its disabled parent chain.
            if (!target->enabled) {
                std::vector<std::string> queue{ToLowerAscii(target->id)};
                std::unordered_set<std::string> seen(queue.begin(), queue.end());
                for (size_t qi = 0; qi < queue.size(); ++qi) {
                    const std::string& pid = queue[qi];
                    for (auto& child : g_mods) {
                        if (child.is_core || child.locked || !child.enabled || child.parent_id.empty()) continue;
                        if (ToLowerAscii(child.parent_id) != pid) continue;
                        child.enabled = false;
                        LogInfo("MODMGR", "TOGGLE_CHILD", child.id + "=0 (parent " + pid + " disabled)");
                        const std::string cid = ToLowerAscii(child.id);
                        if (seen.insert(cid).second) queue.push_back(cid);
                    }
                }
            } else {
                std::unordered_set<std::string> seen{ToLowerAscii(target->id)};
                std::string pkey = ToLowerAscii(target->parent_id);
                while (!pkey.empty() && seen.insert(pkey).second) {
                    ModEntry* par = nullptr;
                    for (auto& cand : g_mods) {
                        if (ToLowerAscii(cand.id) == pkey) { par = &cand; break; }
                    }
                    if (!par) break;
                    if (!par->is_core && !par->locked && !par->enabled) {
                        par->enabled = true;
                        LogInfo("MODMGR", "TOGGLE_PARENT", par->id + "=1 (enabled for child " + target->id + ")");
                    }
                    pkey = ToLowerAscii(par->parent_id);
                }
            }
            SaveModsConfigLocked();
            ValidateModsLocked();
            for (auto& m : g_mods) {
                if (m.hot_toggle) {
                    m.session_active = IsModSessionEffective(m);
                }
            }

            bool live_handled = false;
            if (!target->hot_toggle || target->removed_pending_restart) {
                // Restart-only or removed-then-restored MOD: its own VFS & plugin state remain
                // locked for this session while rebuilding VFS index cleanly updates dependents.
                eff_changed = PublishEffectiveStateLocked();
                SyncPluginDesiredToggleStatesLocked();
            } else {
                eff_changed = PublishEffectiveStateLocked();
                SyncPluginDesiredToggleStatesLocked();
                if (!target->blocked && !target->plugin_failed) {
                    if (!target->has_plugin_dll &&
                        (target->index_override || !target->vfs_mounts.empty() || !target->vfs_aliases.empty())) {
                        live_handled = true;
                    } else {
                        auto pit = g_plugins.find(ToLowerAscii(target->id));
                        live_handled = (pit != g_plugins.end() && pit->second &&
                                        pit->second->initialized && pit->second->on_toggle_fn != nullptr);
                    }
                }
            }
            UpdateRestartNoteLocked();
            LogInfo("MODMGR", "TOGGLE", target->id + "=" + (target->enabled ? "1" : "0") +
                    (live_handled ? " [live]" : " [restart]"));
        }
    }
    if (eff_changed) {
        NotifyEffectiveModsChanged();
    }
    DrainPluginToggleDispatcher();
    g_overlay_dirty.store(true);
}

bool TitleRows(int tab, TitleModsV1::Emit emit, void* data, int language, TitleModsV2::Lookup lookup) {
    std::vector<ModEntry> mods;
    {
        std::lock_guard<std::mutex> lock(g_mods_mtx);
        mods = g_mods;
    }
    auto lang = !lookup ? ResolveUiLang(mods) : language==5 ? ResolvedLang::Ja :
        language==0 ? ResolvedLang::Zh : ResolvedLang::En;
    if (emit && tab > 0 && tab < 5) {
        for (const auto& line : BuildDiagLines(tab, mods, lang, lookup)) {
            auto text = WideToUtf8(line.text);
            if ((lookup && tab == 3) || (tab == 4 && line.owner=="@share"))
                emit(data,line.owner.c_str(),text.c_str(),"",line.core,line.issue,false);
            else emit(data, "", text.c_str(), "", false, false, false);
        }
    } else if (emit && !tab) {
        std::vector<ModEntry> visible;
        visible.reserve(mods.size());
        for (const auto& m : mods) {
            if (!m.is_core && !m.locked && !m.removed_pending_restart) visible.push_back(m);
        }
        const auto tree = BuildModDisplayTree(visible);
        for (const auto& item : tree) {
            const auto& m = visible[item.index];
            auto name = WideToUtf8(GetModLocalizedName(m, lang));
            auto desc = WideToUtf8(GetModLocalizedDesc(m, lang));
            if (lookup && lang != ResolvedLang::Zh) {
                if (m.display_name_en.empty() && (lang != ResolvedLang::Ja || m.display_name_ja.empty())) name=m.id;
                if (m.desc_en.empty() && (lang != ResolvedLang::Ja || m.desc_ja.empty())) desc.clear();
            }
            if (name.empty()) name = m.id;
            const std::string labeled = FormatTreePrefixUtf8(item) + name;
            emit(data, m.id.c_str(), labeled.c_str(), desc.c_str(), m.enabled,
                 m.blocked || m.plugin_failed || (lookup && (m.plugin_degraded || m.compat_failed)), !m.hot_toggle && m.session_active != m.enabled);
        }
    }
    return lang == ResolvedLang::Zh;
}

bool ListTitleMods(int tab, TitleModsV1::Emit emit, void* data) {
    return TitleRows(tab,emit,data,-1,nullptr);
}

void LocalizedTitleMods(int tab, int language, TitleModsV2::Lookup lookup, TitleModsV1::Emit emit, void* data) {
    TitleRows(tab,emit,data,language,lookup);
}

LRESULT CALLBACK Hook_WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_F8 && (lParam & (1 << 30)) == 0) {
        SetPanelOpen(!g_panel_open.load());
        return 0;
    }
    if (!g_panel_open.load()) {
        if (msg == WM_MOUSEWHEEL && titleWheel.enabled && GetForegroundWindow()==hWnd) {
            titleWheel.delta.fetch_add(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }
        if (msg == WM_INPUT && g_photo_input.blockingRaw()) return DefWindowProcW(hWnd, msg, wParam, lParam);
        if (g_photo_input.consume(msg, wParam, lParam))
            return 0;
    }
    if (msg == WM_KEYDOWN && !g_panel_open.load() && (lParam & (1 << 30)) == 0) {
        if (DispatchRegisteredHotkey(static_cast<uint32_t>(wParam))) {
            return 0;
        }
    }

    if (g_panel_open.load()) {
        if (msg == WM_SETCURSOR) {
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return TRUE;
        }
        if (msg == WM_MOUSEMOVE) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (g_dragging) {
                RECT cr{};
                GetClientRect(hWnd, &cr);
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                const int max_x = (std::max)(0, cw - g_tex_w);
                const int max_y = (std::max)(0, ch - g_tex_h);
                g_panel_x = (std::max)(0, (std::min)(x - g_drag_off_x, max_x));
                g_panel_y = (std::max)(0, (std::min)(y - g_drag_off_y, max_y));
                g_overlay_dirty.store(true);
                return 0;
            }
            bool changed = false;
            const bool active[BTN_COUNT] = {
                true,
                true,
                !g_confirm_to_title,
                !g_confirm_to_title,
                g_confirm_to_title,
                g_confirm_to_title,
                true, true, true, true, true,
            };
            for (int i = 0; i < BTN_COUNT; ++i) {
                const bool h = active[i] && PtInRectSimple(g_buttons[i].rect, x, y);
                if (h != g_buttons[i].hover) {
                    g_buttons[i].hover = h;
                    changed = true;
                }
            }
            int hr = -1;
            for (size_t i = 0; i < g_row_rects.size(); ++i) {
                if (PtInRectSimple(g_row_rects[i].rect, x, y)) { hr = static_cast<int>(i); break; }
            }
            if (hr != g_hover_row) {
                g_hover_row = hr;
                changed = true;
            }
            if (changed) {
                g_overlay_dirty.store(true);
            }
        } else if (msg == WM_LBUTTONDOWN) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (PtInRectSimple(g_buttons[BTN_CLOSE].rect, x, y)) {
                SetPanelOpen(false);
                return 0;
            }
            for (int t = 0; t < 5; ++t) {
                if (PtInRectSimple(g_buttons[BTN_TAB_MODS + t].rect, x, y)) {
                    if (g_active_tab != t) {
                        g_active_tab = t;
                        g_diag_scroll = 0;
                        g_hover_row = -1;
                        g_overlay_dirty.store(true);
                    }
                    return 0;
                }
            }
            if (PtInRectSimple(g_buttons[BTN_LANG].rect, x, y)) {
                const int cur = g_ui_lang_pref.load(std::memory_order_acquire);
                const int next = (cur + 1) % 4;
                g_ui_lang_pref.store(next, std::memory_order_release);
                {
                    std::lock_guard<std::mutex> lk(g_mods_mtx);
                    SaveModsConfigLocked();
                }
                LogInfo("MODMGR", "UI_LANG", std::string("Switched UI language preference to ") +
                        UiLangPrefToString(static_cast<UiLangPref>(next)));
                g_overlay_dirty.store(true);
                return 0;
            }
            if (g_confirm_to_title) {
                if (PtInRectSimple(g_buttons[BTN_CONFIRM_YES].rect, x, y)) {
                    g_confirm_to_title = false;
                    SetPanelOpen(false);
                    g_pending_return_to_title.store(true);
                    LogInfo("MODMGR", "RET_TITLE_REQ", "User confirmed force return to title.");
                    return 0;
                }
                if (PtInRectSimple(g_buttons[BTN_CONFIRM_NO].rect, x, y)) {
                    g_confirm_to_title = false;
                    g_overlay_dirty.store(true);
                    return 0;
                }
            } else {
                if (PtInRectSimple(g_buttons[BTN_OPEN_DIR].rect, x, y)) {
                    std::wstring wp = Utf8ToWide(GetExeDir() + "YsX PN Mod\\mods");
                    ShellExecuteW(nullptr, L"open", wp.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }
                if (PtInRectSimple(g_buttons[BTN_TO_TITLE].rect, x, y)) {
                    g_confirm_to_title = true;
                    g_overlay_dirty.store(true);
                    return 0;
                }
            }
            for (size_t i = 0; i < g_row_rects.size(); ++i) {
                if (PtInRectSimple(g_row_rects[i].rect, x, y)) {
                    const std::string clicked_id = g_row_rects[i].mod_id;
                    ToggleManagedMod(clicked_id.c_str());
                    return 0;
                }
            }
            if (PtInRectSimple(g_header_rect, x, y)) {
                g_dragging = true;
                g_drag_off_x = x - g_panel_x;
                g_drag_off_y = y - g_panel_y;
                SetCapture(hWnd);
                return 0;
            }
            if (PtInRectSimple(g_panel_rect, x, y)) {
                return 0; // consume clicks inside panel
            }
        } else if (msg == WM_LBUTTONUP) {
            if (g_dragging) {
                g_dragging = false;
                ReleaseCapture();
            }
            return 0;
        } else if (msg == WM_MOUSEWHEEL) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (g_active_tab == 0) {
                const int step = (delta > 0) ? -1 : 1;
                const int next = (std::max)(0, (std::min)(g_mod_scroll + step, g_mod_max_scroll));
                if (next != g_mod_scroll) {
                    g_mod_scroll = next;
                    g_hover_row = -1;
                    g_overlay_dirty.store(true);
                }
            } else {
                const int step = (delta > 0) ? -3 : 3;
                const int max_scroll = (std::max)(0, g_diag_total_lines - 16);
                const int next = (std::max)(0, (std::min)(g_diag_scroll + step, max_scroll));
                if (next != g_diag_scroll) {
                    g_diag_scroll = next;
                    g_overlay_dirty.store(true);
                }
            }
            return 0;
        } else if (msg == WM_INPUT) {
            // Drain raw mouse/keyboard packet via DefWindowProcW so it never reaches the game.
            return DefWindowProcW(hWnd, msg, wParam, lParam);
        }

        // Block ALL mouse movement, button clicks, double-clicks, and wheel events from reaching the game.
        switch (msg) {
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_MBUTTONDBLCLK:
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_XBUTTONDBLCLK:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
                return 0;
            default:
                break;
        }
    }

    return g_orig_WndProc ? CallWindowProcW(g_orig_WndProc, hWnd, msg, wParam, lParam)
                          : DefWindowProcW(hWnd, msg, wParam, lParam);
}

void DrawOverlayOnBackBuffer(ID3D11Texture2D* back, int cw, int ch) {
    if (!back || !g_dev || !g_ctx || !g_srv) return;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(g_dev->CreateRenderTargetView(back, nullptr, &rtv)) || !rtv) return;

    const float x0_px = static_cast<float>(g_panel_x);
    const float y0_px = static_cast<float>(g_panel_y);
    const float x1_px = x0_px + static_cast<float>(g_tex_w);
    const float y1_px = y0_px + static_cast<float>(g_tex_h);

    g_quad.UpdateRectPixels(g_ctx, x0_px, y0_px, x1_px, y1_px, cw, ch);
    g_quad.Draw(g_ctx, rtv, g_srv, cw, ch);
    rtv->Release();
}

HRESULT WINAPI Hook_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    thread_local bool t_in_present_hook = false;
    if (t_in_present_hook) {
        static std::atomic<bool> s_logged_reentry{false};
        if (!s_logged_reentry.exchange(true, std::memory_order_acq_rel)) {
            LogWarn("MODMGR", "PRESENT_REENTRY",
                    "Detected Present hook re-entrancy (overlay cycle); breaking recursion.");
        }
        return S_OK;
    }
    struct PresentReentryGuard {
        bool& flag;
        PresentReentryGuard(bool& f) : flag(f) { flag = true; }
        ~PresentReentryGuard() { flag = false; }
    } reentry_guard(t_in_present_hook);
    g_photo_input.frame();

    g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
    ReconcileRuntimeStateIfNeeded();
    TryRunPendingReturnToTitle();
    if (EnsureD3DResources(sc) && g_hwnd) {
        if (!g_orig_WndProc) {
            g_orig_WndProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Hook_WndProc)));
        }

        if (!g_panel_open.load()) {
            if (g_present_cb_count.load(std::memory_order_acquire) > 0 && g_dev && g_ctx) {
                std::vector<PresentCallbackEntry> cbs;
                {
                    std::lock_guard<std::mutex> lock(g_present_cb_mtx);
                    cbs.reserve(g_present_cbs.size());
                    for (const auto& entry : g_present_cbs) {
                        if (entry.active && entry.cb) cbs.push_back(entry);
                    }
                }
                if (!cbs.empty()) {
                    DXGI_SWAP_CHAIN_DESC sd{};
                    int w = 0, h = 0;
                    if (SUCCEEDED(sc->GetDesc(&sd))) {
                        w = static_cast<int>(sd.BufferDesc.Width);
                        h = static_cast<int>(sd.BufferDesc.Height);
                    }
                    for (const auto& entry : cbs) {
                        ysx_overlay::D3D11StateGuard state_guard(g_ctx);
                        try { entry.cb(sc, g_dev, g_ctx, w, h); }
                        catch (...) {
                            Host_RegisterPresentCallback(entry.mod_id.c_str(), nullptr);
                            if (entry.mod_id == "photo_mode") g_photo_input.set(false);
                            LogWarn("PLUGIN", "PRESENT_EXCEPTION", entry.mod_id);
                        }
                    }
                }
            }
            return g_orig_Present(sc, sync, flags);
        }

        // True pause loop: hold the game main/render thread inside Present while pumping
        // Windows messages and re-presenting the frozen game frame with the F8 overlay on top.
        HRESULT last_hr = S_OK;
        bool quit_seen = false;
        int quit_code = 0;
        {
            ysx_overlay::D3D11StateGuard state_guard(g_ctx);

            ID3D11Texture2D* frozen_back = nullptr;
            D3D11_TEXTURE2D_DESC frozen_desc{};
            {
                ID3D11Texture2D* snap = nullptr;
                if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&snap))) && snap) {
                    snap->GetDesc(&frozen_desc);
                    D3D11_TEXTURE2D_DESC td = frozen_desc;
                    td.Usage = D3D11_USAGE_DEFAULT;
                    td.BindFlags = 0;
                    td.CPUAccessFlags = 0;
                    td.MiscFlags = 0;
                    if (SUCCEEDED(g_dev->CreateTexture2D(&td, nullptr, &frozen_back)) && frozen_back) {
                        g_ctx->CopyResource(frozen_back, snap);
                    }
                    snap->Release();
                }
            }

            LogInfo("MODMGR", "PAUSE_ENTER", "Entered F8 frozen-frame pause loop.");

            while (g_panel_open.load()) {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) {
                        quit_seen = true;
                        quit_code = static_cast<int>(msg.wParam);
                        SetPanelOpen(false);
                        break;
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                if (!g_panel_open.load()) break;

                RECT rc{};
                GetClientRect(g_hwnd, &rc);
                const int cw = rc.right - rc.left;
                const int ch = rc.bottom - rc.top;
                if (cw <= 100 || ch <= 100) {
                    Sleep(16);
                    continue;
                }

                if (g_overlay_dirty.load() || !g_tex) {
                    PaintOverlay(cw, ch);
                }

                ID3D11Texture2D* back = nullptr;
                if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
                    if (frozen_back) {
                        D3D11_TEXTURE2D_DESC bd{};
                        back->GetDesc(&bd);
                        if (bd.Width == frozen_desc.Width && bd.Height == frozen_desc.Height && bd.Format == frozen_desc.Format) {
                            g_ctx->CopyResource(back, frozen_back);
                        }
                    }
                    DrawOverlayOnBackBuffer(back, cw, ch);
                    back->Release();
                }

                last_hr = g_orig_Present(sc, 1, flags);
                g_qpc_calls_this_frame.store(0, std::memory_order_relaxed);
            }

            if (frozen_back) frozen_back->Release();
        }

        LogInfo("MODMGR", "PAUSE_EXIT", "Exited F8 frozen-frame pause loop.");
        if (quit_seen) {
            PostQuitMessage(quit_code);
        } else {
            TryRunPendingReturnToTitle();
        }
        return last_hr;
    }
    return g_orig_Present(sc, sync, flags);
}

std::mutex g_present_hook_mtx;
std::atomic<bool> g_present_hook_installed{false};

using CreateSwapChain_Fn = HRESULT(WINAPI*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainForHwnd_Fn = HRESULT(WINAPI*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                   const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);

CreateSwapChain_Fn g_orig_CreateSwapChain = nullptr;
CreateSwapChainForHwnd_Fn g_orig_CreateSwapChainForHwnd = nullptr;

void SuspendPresentHookBeforeCreateSwapChain() {
    std::lock_guard<std::mutex> lk(g_present_hook_mtx);
    if (g_present_slot && g_orig_Present && *g_present_slot == reinterpret_cast<void*>(&Hook_Present)) {
        DWORD old_prot = 0;
        if (VirtualProtect(g_present_slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
            *g_present_slot = reinterpret_cast<void*>(g_orig_Present);
            DWORD dummy_prot = 0;
            VirtualProtect(g_present_slot, sizeof(void*), old_prot, &dummy_prot);
        }
    }
}

bool AttachPresentHookToSwapChain(IDXGISwapChain* sc, const char* source) {
    if (!sc) return false;
    std::lock_guard<std::mutex> lk(g_present_hook_mtx);
    void** vtbl = *reinterpret_cast<void***>(sc);
    if (!vtbl) return false;
    void** slot = &vtbl[8];
    if (*slot == reinterpret_cast<void*>(&Hook_Present)) {
        g_present_slot = slot;
        g_present_hook_installed.store(true, std::memory_order_release);
        return true;
    }
    DWORD old_prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
        return false;
    }
    g_present_slot = slot;
    g_orig_Present = reinterpret_cast<Present_Fn>(*slot);
    *slot = reinterpret_cast<void*>(&Hook_Present);
    DWORD dummy_prot = 0;
    VirtualProtect(slot, sizeof(void*), old_prot, &dummy_prot);
    g_present_hook_installed.store(true, std::memory_order_release);
    g_host_caps.present_available.store(true, std::memory_order_release);
    g_host_caps.SetOverlayState(OverlayCapState::Available);
    g_overlay_dirty.store(true);
    char msg[192]{};
    std::snprintf(msg, sizeof(msg),
                  "DX11 IDXGISwapChain::Present hooked via %s (orig=%p) for MOD Manager overlay (F8).",
                  source ? source : "unknown", reinterpret_cast<void*>(g_orig_Present));
    LogInfo("MODMGR", "PRESENT_HOOK", msg);
    return true;
}

thread_local int t_create_sc_depth = 0;

HRESULT WINAPI Hook_CreateSwapChain(IDXGIFactory* self, IUnknown* pDevice,
                                    DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain) {
    const bool outer = (t_create_sc_depth++ == 0);
    if (outer) SuspendPresentHookBeforeCreateSwapChain();
    HRESULT hr = g_orig_CreateSwapChain ? g_orig_CreateSwapChain(self, pDevice, pDesc, ppSwapChain) : E_FAIL;
    --t_create_sc_depth;
    if (outer && SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) {
        AttachPresentHookToSwapChain(*ppSwapChain, "CreateSwapChain");
    }
    return hr;
}

HRESULT WINAPI Hook_CreateSwapChainForHwnd(IDXGIFactory2* self, IUnknown* pDevice, HWND hWnd,
                                           const DXGI_SWAP_CHAIN_DESC1* pDesc,
                                           const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc,
                                           IDXGIOutput* pRestrictToOutput,
                                           IDXGISwapChain1** ppSwapChain) {
    const bool outer = (t_create_sc_depth++ == 0);
    if (outer) SuspendPresentHookBeforeCreateSwapChain();
    HRESULT hr = g_orig_CreateSwapChainForHwnd
        ? g_orig_CreateSwapChainForHwnd(self, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain)
        : E_FAIL;
    --t_create_sc_depth;
    if (outer && SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) {
        AttachPresentHookToSwapChain(*ppSwapChain, "CreateSwapChainForHwnd");
    }
    return hr;
}

bool InstallDxgiFactoryHooks() {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                   nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr) || !dev) {
        return false;
    }
    bool hooked_any = false;
    IDXGIDevice* dxgi_dev = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_dev))) && dxgi_dev) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgi_dev->GetAdapter(&adapter)) && adapter) {
            IDXGIFactory* factory = nullptr;
            if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory))) && factory) {
                void** fvtbl = *reinterpret_cast<void***>(factory);
                if (fvtbl) {
                    DWORD old_prot = 0;
                    if (VirtualProtect(&fvtbl[10], sizeof(void*), PAGE_READWRITE, &old_prot)) {
                        if (fvtbl[10] != reinterpret_cast<void*>(&Hook_CreateSwapChain)) {
                            g_orig_CreateSwapChain = reinterpret_cast<CreateSwapChain_Fn>(fvtbl[10]);
                            fvtbl[10] = reinterpret_cast<void*>(&Hook_CreateSwapChain);
                        }
                        DWORD dummy_prot = 0;
                        VirtualProtect(&fvtbl[10], sizeof(void*), old_prot, &dummy_prot);
                        hooked_any = true;
                    }
                }
                IDXGIFactory2* factory2 = nullptr;
                if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2))) && factory2) {
                    void** f2vtbl = *reinterpret_cast<void***>(factory2);
                    if (f2vtbl) {
                        DWORD old_prot = 0;
                        if (VirtualProtect(&f2vtbl[15], sizeof(void*), PAGE_READWRITE, &old_prot)) {
                            if (f2vtbl[15] != reinterpret_cast<void*>(&Hook_CreateSwapChainForHwnd)) {
                                g_orig_CreateSwapChainForHwnd = reinterpret_cast<CreateSwapChainForHwnd_Fn>(f2vtbl[15]);
                                f2vtbl[15] = reinterpret_cast<void*>(&Hook_CreateSwapChainForHwnd);
                            }
                            DWORD dummy_prot = 0;
                            VirtualProtect(&f2vtbl[15], sizeof(void*), old_prot, &dummy_prot);
                            hooked_any = true;
                        }
                    }
                    factory2->Release();
                }
                factory->Release();
            }
            adapter->Release();
        }
        dxgi_dev->Release();
    }
    if (ctx) ctx->Release();
    dev->Release();
    if (hooked_any) {
        LogInfo("MODMGR", "DXGI_FACTORY_HOOK",
                "Hooked IDXGIFactory::CreateSwapChain / CreateSwapChainForHwnd (Steam Overlay cycle-safe).");
    }
    return hooked_any;
}

bool InstallPresentHook() {
    WNDCLASSA wc{};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "ChsModDummyD3D11";
    RegisterClassA(&wc);
    HWND dummy = CreateWindowA(wc.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!dummy) {
        g_host_caps.present_available.store(false, std::memory_order_release);
        g_host_caps.SetOverlayState(OverlayCapState::Failed);
        RequestRuntimeReconcile(true);
        LogWarn("MODMGR", "OVERLAY_CAP_FAILED", "Dummy window creation failed; Overlay capability marked Failed.");
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
    bool ok = false;
    if (SUCCEEDED(hr) && sc) {
        ok = AttachPresentHookToSwapChain(sc, "DummySwapChain");
        sc->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    } else {
        LogWarn("MODMGR", "DUMMY_D3D_FAIL", "Could not create dummy D3D11 swapchain.");
    }
    DestroyWindow(dummy);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);
    if (!ok) {
        g_host_caps.present_available.store(false, std::memory_order_release);
        g_host_caps.SetOverlayState(OverlayCapState::Failed);
        RequestRuntimeReconcile(true);
        LogWarn("MODMGR", "OVERLAY_CAP_FAILED", "DX11 Present hook failed; Overlay capability marked Failed.");
    }
    return ok;
}

