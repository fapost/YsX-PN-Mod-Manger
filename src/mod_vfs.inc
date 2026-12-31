// Included inside namespace chs_mod by src/mod_manager.cpp.
// Unified VFS override indexing, declarative scoped rules, and path resolution.

bool TryStripVfsLangPrefix(const std::string& lower_key, std::string& out_base) {
    static const char* const kLangPrefixes[] = {
        "table_eng\\", "table_jp\\", "table_fre\\", "table_ger\\", "table_spa\\",
        "script_eng\\", "script_jp\\", "script_fre\\", "script_ger\\", "script_spa\\",
        "ui_eng\\", "ui_jp\\", "ui_fre\\", "ui_ger\\", "ui_spa\\",
        "asset\\dx11\\image_eng\\", "asset\\dx11\\image_jp\\",
        "asset\\dx11\\image_fre\\", "asset\\dx11\\image_ger\\", "asset\\dx11\\image_spa\\"
    };
    static const char* const kBasePrefixes[] = {
        "table\\", "table\\", "table\\", "table\\", "table\\",
        "script\\", "script\\", "script\\", "script\\", "script\\",
        "ui\\", "ui\\", "ui\\", "ui\\", "ui\\",
        "asset\\dx11\\image\\", "asset\\dx11\\image\\",
        "asset\\dx11\\image\\", "asset\\dx11\\image\\", "asset\\dx11\\image\\"
    };
    for (size_t i = 0; i < sizeof(kLangPrefixes) / sizeof(kLangPrefixes[0]); ++i) {
        const char* lp = kLangPrefixes[i];
        const size_t lplen = std::strlen(lp);
        if (lower_key.size() > lplen && std::memcmp(lower_key.data(), lp, lplen) == 0) {
            out_base = std::string(kBasePrefixes[i]) + lower_key.substr(lplen);
            return true;
        }
    }
    return false;
}

std::string CanonicalizeVfsConflictKey(const std::string& lower_key) {
    std::string base;
    return TryStripVfsLangPrefix(lower_key, base) ? base : lower_key;
}

void IndexOverrideDirRecursive(const std::wstring& abs_dir, const std::string& rel_prefix,
                               const std::string& mod_rel_base, size_t mod_idx,
                               VfsIndexMap& out_idx,
                               std::unordered_map<std::string, size_t>& key_owner_idx,
                               std::unordered_map<std::string, size_t>& canon_owner_idx,
                               int& total_conflicts) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((abs_dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
        const std::string name_u8 = WideToUtf8(fd.cFileName);
        const std::string sub_rel = rel_prefix.empty() ? name_u8 : (rel_prefix + "\\" + name_u8);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            IndexOverrideDirRecursive(abs_dir + L"\\" + fd.cFileName, sub_rel, mod_rel_base, mod_idx,
                                      out_idx, key_owner_idx, canon_owner_idx, total_conflicts);
        } else {
            const std::string key = ToLowerAscii(sub_rel);
            const std::string canon = CanonicalizeVfsConflictKey(key);
            const std::string target_rel = mod_rel_base + sub_rel;
            auto it = key_owner_idx.find(key);
            if (it == key_owner_idx.end()) {
                key_owner_idx.emplace(key, mod_idx);
                out_idx.emplace(key, VfsIndexEntry{target_rel, g_mods[mod_idx].priority, g_mods[mod_idx].id});
                auto cit = canon_owner_idx.find(canon);
                if (cit == canon_owner_idx.end()) {
                    canon_owner_idx.emplace(canon, mod_idx);
                } else if (cit->second != mod_idx) {
                    const size_t win_idx = cit->second;
                    ++g_mods[win_idx].conflict_count;
                    ++g_mods[mod_idx].conflict_count;
                    ++total_conflicts;
                    char cmsg[384]{};
                    std::snprintf(cmsg, sizeof(cmsg),
                                  "Language-fallback VFS conflict on '%s' (canonical '%s'): '%s' (prio=%d) overlaps '%s' (prio=%d)",
                                  sub_rel.c_str(), canon.c_str(),
                                  g_mods[win_idx].id.c_str(), g_mods[win_idx].priority,
                                  g_mods[mod_idx].id.c_str(), g_mods[mod_idx].priority);
                    LogWarn("VFS", "CONFLICT_LANG", cmsg);
                }
            } else {
                const size_t win_idx = it->second;
                if (win_idx != mod_idx) {
                    ++g_mods[win_idx].conflict_count;
                    ++g_mods[mod_idx].conflict_count;
                    ++total_conflicts;
                    char cmsg[384]{};
                    std::snprintf(cmsg, sizeof(cmsg),
                                  "Override conflict on '%s': winner='%s' (prio=%d) overrides '%s' (prio=%d)",
                                  sub_rel.c_str(),
                                  g_mods[win_idx].id.c_str(), g_mods[win_idx].priority,
                                  g_mods[mod_idx].id.c_str(), g_mods[mod_idx].priority);
                    LogWarn("VFS", "CONFLICT", cmsg);
                }
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void AuditCustomOverrideDirRecursive(const std::wstring& abs_dir, const std::string& rel_prefix,
                                     size_t mod_idx,
                                     const std::unordered_map<std::string, size_t>& key_owner_idx,
                                     const std::unordered_map<std::string, size_t>& canon_owner_idx,
                                     int& total_conflicts) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((abs_dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
        const std::string name_u8 = WideToUtf8(fd.cFileName);
        const std::string sub_rel = rel_prefix.empty() ? name_u8 : (rel_prefix + "\\" + name_u8);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            AuditCustomOverrideDirRecursive(abs_dir + L"\\" + fd.cFileName, sub_rel, mod_idx,
                                            key_owner_idx, canon_owner_idx, total_conflicts);
        } else {
            const std::string key = ToLowerAscii(sub_rel);
            const std::string canon = CanonicalizeVfsConflictKey(key);
            auto it = key_owner_idx.find(key);
            size_t idx_owner = static_cast<size_t>(-1);
            if (it != key_owner_idx.end() && it->second != mod_idx) {
                idx_owner = it->second;
            } else {
                auto cit = canon_owner_idx.find(canon);
                if (cit != canon_owner_idx.end() && cit->second != mod_idx) {
                    idx_owner = cit->second;
                }
            }
            if (idx_owner != static_cast<size_t>(-1)) {
                ++g_mods[idx_owner].conflict_count;
                ++g_mods[mod_idx].conflict_count;
                ++total_conflicts;
                char cmsg[384]{};
                std::snprintf(cmsg, sizeof(cmsg),
                              "Cross-mode VFS conflict on '%s': custom-resolver mod '%s' (prio=%d) overlaps indexed mod '%s' (prio=%d)",
                              sub_rel.c_str(),
                              g_mods[mod_idx].id.c_str(), g_mods[mod_idx].priority,
                              g_mods[idx_owner].id.c_str(), g_mods[idx_owner].priority);
                LogWarn("VFS", "CONFLICT_AUDIT", cmsg);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void IndexScopedMountRecursive(const std::wstring& abs_dir, const std::string& rel_prefix,
                               const std::string& mod_rel_base,
                               const std::vector<std::string>& target_pfxs,
                               std::unordered_map<std::string, std::string>& out_files) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((abs_dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
        const std::string name_u8 = WideToUtf8(fd.cFileName);
        const std::string sub_rel = rel_prefix.empty() ? name_u8 : (rel_prefix + "\\" + name_u8);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            IndexScopedMountRecursive(abs_dir + L"\\" + fd.cFileName, sub_rel, mod_rel_base, target_pfxs, out_files);
        } else {
            const std::string sub_lower = ToLowerAscii(sub_rel);
            const std::string target_rel = mod_rel_base + sub_rel;
            for (const auto& pfx : target_pfxs) {
                out_files.emplace(pfx + sub_lower, target_rel);
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void BuildVfsIndexLocked(const std::string& exe_dir) {
    auto next_idx = std::make_shared<VfsIndexMap>();
    auto next_scoped = std::make_shared<ScopedVfsRuleVec>();
    for (auto& m : g_mods) m.conflict_count = 0;

    // Order effectively active mods by priority DESC, then id ASC.
    std::vector<size_t> order;
    order.reserve(g_mods.size());
    for (size_t i = 0; i < g_mods.size(); ++i) {
        if (!IsModSessionEffective(g_mods[i])) continue;
        order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [](size_t a, size_t b) {
        if (g_mods[a].priority != g_mods[b].priority) {
            return g_mods[a].priority > g_mods[b].priority;
        }
        return _stricmp(g_mods[a].id.c_str(), g_mods[b].id.c_str()) < 0;
    });

    std::unordered_map<std::string, size_t> key_owner_idx;
    std::unordered_map<std::string, size_t> canon_owner_idx;
    int total_conflicts = 0;
    size_t indexed_mods = 0;
    size_t scoped_entries = 0;
    for (size_t idx : order) {
        const auto& mod = g_mods[idx];
        const std::string mod_rel = ModRelDir(mod.id);
        const bool has_scoped = !mod.vfs_lang_conds.empty() || !mod.vfs_mounts.empty() || !mod.vfs_aliases.empty();

        if (mod.index_override && mod.vfs_lang_conds.empty()) {
            const std::string mod_rel_base = mod_rel + "override\\";
            const std::wstring w_ovr = Utf8ToWide(exe_dir + mod_rel_base);
            DWORD attr = GetFileAttributesW(w_ovr.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                ++indexed_mods;
                IndexOverrideDirRecursive(w_ovr, "", mod_rel_base, idx, *next_idx, key_owner_idx, canon_owner_idx, total_conflicts);
            }
        }

        if (has_scoped) {
            ScopedVfsRule rule{};
            rule.mod_id = mod.id;
            rule.priority = mod.priority;
            rule.lang_conds = mod.vfs_lang_conds;
            if (mod.index_override && !mod.vfs_lang_conds.empty()) {
                const std::string ovr_base = mod_rel + "override\\";
                const std::wstring w_ovr = Utf8ToWide(exe_dir + ovr_base);
                DWORD attr = GetFileAttributesW(w_ovr.c_str());
                if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    static const std::vector<std::string> kRootPfx{""};
                    IndexScopedMountRecursive(w_ovr, "", ovr_base, kRootPfx, rule.exact_files);
                }
            }
            for (const auto& mount : mod.vfs_mounts) {
                const std::string m_base = mod_rel + mount.local_dir + "\\";
                const std::wstring w_dir = Utf8ToWide(exe_dir + m_base);
                DWORD attr = GetFileAttributesW(w_dir.c_str());
                if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    IndexScopedMountRecursive(w_dir, "", m_base, mount.target_pfxs, rule.exact_files);
                }
            }
            for (const auto& alias : mod.vfs_aliases) {
                const std::string target_rel = mod_rel + alias.local_rel;
                if (!FileExistsUtf8(exe_dir + target_rel)) {
                    LogWarn("VFS", "ALIAS_MISSING",
                            "Mod '" + mod.id + "' vfs_alias target missing: " + alias.local_rel);
                    continue;
                }
                if (alias.is_suffix) {
                    rule.suffix_aliases.emplace_back(alias.pattern, target_rel);
                } else {
                    rule.exact_files.emplace(alias.pattern, target_rel);
                }
            }
            if (!rule.exact_files.empty() || !rule.suffix_aliases.empty()) {
                scoped_entries += rule.exact_files.size() + rule.suffix_aliases.size();
                next_scoped->push_back(std::move(rule));
            }
        }
    }

    // Read-only cross-MOD conflict audit for active custom-resolver mods (index_override=0)
    // that also carry an override/ directory; logs conflicts without inserting them into generic VFS index.
    if (!key_owner_idx.empty()) {
        for (size_t i = 0; i < g_mods.size(); ++i) {
            if (g_mods[i].index_override || !IsModSessionEffective(g_mods[i])) continue;
            const std::string mod_rel_base = ModRelDir(g_mods[i].id) + "override\\";
            const std::wstring w_ovr = Utf8ToWide(exe_dir + mod_rel_base);
            DWORD attr = GetFileAttributesW(w_ovr.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                AuditCustomOverrideDirRecursive(w_ovr, "", i, key_owner_idx, canon_owner_idx, total_conflicts);
            }
        }
    }

    const size_t indexed_cnt = next_idx->size();
    const size_t scoped_cnt = next_scoped->size();
    {
        std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
        g_vfs_index_snap = std::move(next_idx);
        g_vfs_scoped_snap = std::move(next_scoped);
    }
    g_vfs_index_count.store(static_cast<int>(indexed_cnt), std::memory_order_release);
    g_vfs_scoped_count.store(static_cast<int>(scoped_cnt), std::memory_order_release);

    char imsg[224]{};
    std::snprintf(imsg, sizeof(imsg),
                  "Indexed %zu override file(s) across %zu mod(s), %zu declarative rule(s) (%zu entries), %d conflict(s).",
                  indexed_cnt, indexed_mods, scoped_cnt, scoped_entries, total_conflicts);
    LogInfo("VFS", "INDEX_OK", imsg);
}

// Called under g_mods_mtx. Overlapping writers leave publication to the
// last cleanup/reconcile pass, including for the ordinary VFS index.
bool PublishEffectiveStateLocked(bool force_bump = false) {
    if (g_cleanup_depth || g_dep_gen.load() != g_dep_reconciled_gen.load()) {
        g_pending_effective_bump |= force_bump;
        return false;
    }
    SyncVfsResolverStatesLocked();
    BuildVfsIndexLocked(GetExeDir());
    return CommitEffectiveModsRevLocked(force_bump);
}


void DetectGameLangFromVfsPath(const char* local_path) {
    if (g_detected_vfs_lang.load(std::memory_order_relaxed) >= 0 || !local_path) return;
    while (*local_path == '/' || *local_path == '\\') ++local_path;
    if (_strnicmp(local_path, "table_jp", 8) == 0 || _strnicmp(local_path, "script_jp", 9) == 0 ||
        _strnicmp(local_path, "ui_jp", 5) == 0) {
        g_detected_vfs_lang.store(static_cast<int>(ResolvedLang::Ja), std::memory_order_release);
        g_overlay_dirty.store(true, std::memory_order_relaxed);
    } else if (_strnicmp(local_path, "table_eng", 9) == 0 || _strnicmp(local_path, "script_eng", 10) == 0 ||
               _strnicmp(local_path, "ui_eng", 6) == 0 || _strnicmp(local_path, "table_fre", 9) == 0 ||
               _strnicmp(local_path, "table_ger", 9) == 0 || _strnicmp(local_path, "table_spa", 9) == 0) {
        g_detected_vfs_lang.store(static_cast<int>(ResolvedLang::En), std::memory_order_release);
        g_overlay_dirty.store(true, std::memory_order_relaxed);
    }
}

bool StartsWithCiVfsPath(const char* path, const char* prefix) {
    while (*path == '/' || *path == '\\') ++path;
    for (; *prefix; ++path, ++prefix) {
        char a = (*path == '\\') ? '/' : *path;
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (a != *prefix) return false;
    }
    return true;
}

void SniffVfsLangHint(const char* local_path) {
    if (!local_path || !local_path[0]) return;
    if (StartsWithCiVfsPath(local_path, "multilanguage/message_jp.yaml") ||
        StartsWithCiVfsPath(local_path, "table_jp/") ||
        StartsWithCiVfsPath(local_path, "script_jp/") ||
        StartsWithCiVfsPath(local_path, "ui_jp/")) {
        g_vfs_sniffed_lang.store(1, std::memory_order_release);
        return;
    }
    static const char* const kNonJpPrefixes[] = {
        "asset/dx11/image_eng/", "asset/dx11/image_fre/", "asset/dx11/image_ger/", "asset/dx11/image_spa/",
        "table_eng/", "table_fre/", "table_ger/", "table_spa/",
        "script_eng/", "script_fre/", "script_ger/", "script_spa/",
        "ui_eng/", "ui_fre/", "ui_ger/", "ui_spa/",
    };
    for (const char* pfx : kNonJpPrefixes) {
        if (StartsWithCiVfsPath(local_path, pfx)) {
            g_vfs_sniffed_lang.store(2, std::memory_order_release);
            return;
        }
    }
}

bool MatchesVfsLangConds(const std::vector<VfsLangCondition>& conds) {
    if (conds.empty()) return true;
    const int32_t active_lang = GetActiveGameLanguage();
    char active_prov[64]{};
    bool checked_prov = false;
    bool has_prov = false;
    for (const auto& c : conds) {
        if (c.kind == VfsLangCondition::Kind::Provider) {
            if (!checked_prov) {
                has_prov = (GetActiveGameLanguageProvider(active_prov, sizeof(active_prov)) != 0);
                checked_prov = true;
            }
            if (has_prov && _stricmp(active_prov, c.provider_id.c_str()) == 0) return true;
        } else {
            if (active_lang > 0) {
                if (active_lang == c.enum_val) return true;
            } else if (c.enum_val == 5 && g_vfs_sniffed_lang.load(std::memory_order_acquire) == 1) {
                return true;
            }
        }
    }
    return false;
}

bool VfsPriorityBeats(int prio_a, const std::string& id_a, int prio_b, const std::string& id_b) {
    return (prio_a > prio_b) || (prio_a == prio_b && _stricmp(id_a.c_str(), id_b.c_str()) < 0);
}

} // namespace

bool ResolveUnifiedVfsPath(const char* local_path, int mode, char* out_rel_path, size_t out_cap, std::string* provider) {
    if (!local_path || !local_path[0] || !out_rel_path || out_cap == 0) {
        return false;
    }
    DetectGameLangFromVfsPath(local_path);
    SniffVfsLangHint(local_path);

    // 1. Lookup best generic override & declarative scoped VFS candidate via immutable snapshots (never locks g_mods_mtx)
    bool has_ovr = false;
    VfsIndexEntry ovr_cand{};
    const bool has_idx = g_vfs_index_count.load(std::memory_order_acquire) > 0;
    const bool has_scoped = g_vfs_scoped_count.load(std::memory_order_acquire) > 0;
    if (mode != 1 && (has_idx || has_scoped) &&
        std::strstr(local_path, "..") == nullptr && std::strchr(local_path, ':') == nullptr) {
        std::shared_ptr<const VfsIndexMap> idx_snap;
        std::shared_ptr<const ScopedVfsRuleVec> scoped_snap;
        {
            std::lock_guard<std::mutex> slock(g_vfs_snap_mtx);
            if (has_idx) idx_snap = g_vfs_index_snap;
            if (has_scoped) scoped_snap = g_vfs_scoped_snap;
        }
        std::string norm;
        if ((idx_snap && !idx_snap->empty()) || (scoped_snap && !scoped_snap->empty())) {
            norm.reserve(std::strlen(local_path));
            for (const char* p = local_path; *p; ++p) {
                char c = (*p == '/') ? '\\' : *p;
                if (norm.empty() && c == '\\') continue;
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                norm.push_back(c);
            }
        }
        if (!norm.empty()) {
            if (idx_snap && !idx_snap->empty()) {
                auto it = idx_snap->find(norm);
                if (it != idx_snap->end()) {
                    ovr_cand = it->second;
                    has_ovr = true;
                } else {
                    std::string fb;
                    if (TryStripVfsLangPrefix(norm, fb)) {
                        auto fit = idx_snap->find(fb);
                        if (fit != idx_snap->end()) {
                            ovr_cand = fit->second;
                            has_ovr = true;
                        }
                    }
                }
            }
            if (scoped_snap && !scoped_snap->empty()) {
                for (const auto& rule : *scoped_snap) {
                    if (has_ovr && VfsPriorityBeats(ovr_cand.priority, ovr_cand.mod_id, rule.priority, rule.mod_id)) {
                        break; // scoped_snap is sorted by (priority DESC, mod_id ASC)
                    }
                    if (!MatchesVfsLangConds(rule.lang_conds)) continue;
                    const std::string* matched_rel = nullptr;
                    auto eit = rule.exact_files.find(norm);
                    if (eit != rule.exact_files.end()) {
                        matched_rel = &eit->second;
                    } else {
                        for (const auto& sa : rule.suffix_aliases) {
                            const std::string& suf = sa.first; // starts with '\'
                            if ((norm.size() + 1 == suf.size() &&
                                 std::memcmp(norm.data(), suf.data() + 1, norm.size()) == 0) ||
                                (norm.size() >= suf.size() &&
                                 std::memcmp(norm.data() + (norm.size() - suf.size()), suf.data(), suf.size()) == 0)) {
                                matched_rel = &sa.second;
                                break;
                            }
                        }
                    }
                    if (matched_rel && matched_rel->size() < out_cap) {
                        ovr_cand = VfsIndexEntry{*matched_rel, rule.priority, rule.mod_id};
                        has_ovr = true;
                        break;
                    }
                }
            }
        }
    }

    if (has_ovr && ovr_cand.rel_path.size() >= out_cap) has_ovr = false;
    // 2. Arbitrate active plugin VFS resolvers via immutable snapshot (zero per-call heap alloc)
    if (g_vfs_cb_count.load(std::memory_order_acquire) > 0) {
        std::shared_ptr<const VfsResolverVec> cbs_snap;
        {
            std::lock_guard<std::mutex> lock(g_vfs_cb_mtx);
            cbs_snap = g_vfs_cbs_snap;
        }
        if (cbs_snap) {
            for (const auto& r : *cbs_snap) {
                if (!r.cb || !r.active) continue;
                if (has_ovr && VfsPriorityBeats(ovr_cand.priority, ovr_cand.mod_id, r.priority, r.mod_id)) {
                    if (provider) *provider = ovr_cand.mod_id;
                    std::snprintf(out_rel_path, out_cap, "%s", ovr_cand.rel_path.c_str());
                    return true;
                }
                out_rel_path[0] = '\0';
                int resolved = 0;
                try { resolved = r.cb(local_path, mode, out_rel_path, out_cap); }
                catch (...) { LogWarn("PLUGIN", "VFS_EXCEPTION", r.mod_id); }
                if (!resolved || !out_rel_path[0] || !std::memchr(out_rel_path, 0, out_cap)) {
                    out_rel_path[0] = '\0';
                    continue;
                }
                if (provider) *provider = r.mod_id;
                return true;
            }
        }
    }

    if (has_ovr) {
        if (provider) *provider = ovr_cand.mod_id;
        std::snprintf(out_rel_path, out_cap, "%s", ovr_cand.rel_path.c_str());
        return true;
    }
    return false;
}

namespace {

