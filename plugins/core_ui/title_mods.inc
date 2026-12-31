namespace title_mods {
using namespace item_use;
constexpr int entryId = 13;
constexpr int campPromptIconNo = 39990;
const TitleModsV1* bridge{};
const TitleModsV2* localized{};
const TitleWheelV1* wheel{};
int wheelRemainder{};
void captureWheel(bool enable) {
    wheelRemainder=0;
    if (!wheel) return;
    wheel->delta=0;
    wheel->enabled=enable;
}
std::atomic<int> layoutLanguage{1};
int language{};
std::map<std::string,std::string> catalogue;
const char* word(const char* key, const char* fallback = nullptr) {
    auto it = catalogue.find(key);
    return it == catalogue.end() ? fallback : it->second.c_str();
}
const char* lookup(const char* key) { return word(key); }
ysx_patch::PatchTransaction transaction;
using Command = void (*)(void*, Byte*);
Command originalAdd{}, originalWait{}, originalWaitSimple{}, originalFlag{};
Byte* parent{};
std::atomic<bool> active{};
bool zh{}, caption{}, logo{}, labelInstalled{}, campInstalled{};
std::atomic<bool> labelRequested{};
using MouseUpdate = void (*)(Byte*);
MouseUpdate originalMouseUpdate{};
using ResolveBindings = Byte* (*)(Byte*, int32_t, uint8_t);
using CampUpdateFn = void (*)(Byte*, float);
using CampDtorFn = Byte* (*)(Byte*, uint32_t);
using CampVfxFadeFn = void (*)(Byte*, float);
using EffectFindFn = Byte* (*)(Byte*, uint32_t);
using EffectMtxFn = int (*)(void*);
ResolveBindings originalResolveBindings{};
CampUpdateFn originalCampUpdate{};
CampDtorFn originalCampDtor{};
CampVfxFadeFn campFadeInVfx{}, campFadeOutVfx{};
EffectFindFn effectFind{};
EffectMtxFn effectMtxLock{}, effectMtxUnlock{};
Byte** rawInputSlot{};

struct SavedTitleVfx { uint32_t handle; float alpha; };
std::vector<SavedTitleVfx> titleVfx;

void setEffectAlpha(Byte* fx, float target, float duration) {
    if (!fx) return;
    if (duration <= 0.f) at<float>(fx, 0x124) = target;
    at<float>(fx, 0x11C) = at<float>(fx, 0x124);
    at<float>(fx, 0x120) = target;
    at<float>(fx, 0x128) = duration;
    at<float>(fx, 0x12C) = 0.f;
    at<int32_t>(fx, 0x130) = 0;
}

Byte* effectManager() {
    return (api.game && *api.game) ? (*api.game + 0x2E0) : nullptr;
}

void titleFadeOutVfx(float duration) {
    Byte* mgr = effectManager();
    if (!mgr || !effectFind) return;
    if (titleVfx.empty()) {
        if (effectMtxLock && effectMtxUnlock) {
            if (effectMtxLock(mgr + 0x68) == 0) {
                Byte* sentinel = at<Byte*>(mgr, 0x08);
                if (sentinel) {
                    size_t guard = 0;
                    for (Byte* n = at<Byte*>(sentinel, 0); n && n != sentinel && guard < 4096;
                         n = at<Byte*>(n, 0), ++guard) {
                        const uint32_t handle = at<uint32_t>(n, 0x10);
                        Byte* fx = at<Byte*>(n, 0x138);
                        if (!handle || !fx) continue;
                        const float curA = at<float>(fx, 0x124);
                        const float tgtA = at<float>(fx, 0x120);
                        const float dur  = at<float>(fx, 0x128);
                        const bool visibleNow = curA > 0.001f || (dur > 0.f && tgtA > 0.001f);
                        if (!visibleNow) continue;
                        float saved = (dur > 0.f && tgtA > curA) ? tgtA : curA;
                        saved = std::clamp(saved, 0.01f, 1.f);
                        titleVfx.push_back({handle, saved});
                    }
                }
                effectMtxUnlock(mgr + 0x68);
            }
        }
    }
    for (const auto& entry : titleVfx) {
        if (Byte* fx = effectFind(mgr, entry.handle)) setEffectAlpha(fx, 0.f, duration);
    }
}

void titleFadeInVfx(float duration, bool clearAfter) {
    if (titleVfx.empty()) return;
    if (Byte* mgr = effectManager(); mgr && effectFind) {
        for (const auto& entry : titleVfx) {
            if (Byte* fx = effectFind(mgr, entry.handle)) setEffectAlpha(fx, entry.alpha, duration);
        }
    }
    if (clearAfter) titleVfx.clear();
}

enum class CampPhase : int { None=0, CampOut, ModsIn, Open, ModsOut, CampIn };
Byte* camp{};
std::atomic<bool> campActive{};
CampPhase campPhase{CampPhase::None};
Byte* campPlaying{};
ULONGLONG campPhaseStart{}, campDeadline{}, campLastTick{};
bool campPrevTrigger{}, campPrevClick{};

// S1 checks this flag immediately after rebuilding mouse regions. Leave device
// detection, cursor choice and visibility transitions to the native input loop.
void mouseUpdate(Byte* state) {
    originalMouseUpdate(state);
    if ((active || campActive) && state) at<Byte>(state,0x3ac)=1;
}

Byte* resolveBindings(Byte* out, int32_t icon_no, uint8_t alt) {
    if (icon_no == campPromptIconNo && out) {
        std::memset(out, 0, 16);
        at<uint32_t>(out, 0) = 1u;  at<uint8_t>(out, 4)  = 3u; // Mouse::Middle
        at<uint32_t>(out, 8) = 10u; at<uint8_t>(out, 12) = 2u; // Gamepad::L3
        return out;
    }
    return originalResolveBindings(out, icon_no, alt);
}

int tab{}, index{};
struct Row { std::string id, text, desc; bool on; };
std::vector<Row> rows;

int resolve(const char* path, int mode, char* out, size_t cap) {
    if (!path || !out || mode == 1) return 0;
    if (labelInstalled && (!_strnicmp(path,"asset/dx11/image",16) || !_strnicmp(path,"asset\\dx11\\image",16))) {
        auto suffix=path+16;
        auto separator=std::strpbrk(suffix,"/\\");
        if (!separator || _stricmp(separator+1,"ui_mod_label.dds")) return 0;
        if (separator!=suffix && (separator-suffix!=4 ||
            (_strnicmp(suffix,"_eng",4) && _strnicmp(suffix,"_fre",4) && _strnicmp(suffix,"_ger",4) &&
             _strnicmp(suffix,"_ita",4) && _strnicmp(suffix,"_spa",4)))) return 0;
        int n = std::snprintf(out,cap,"YsX PN Mod\\core_mod\\ui_core\\title\\ui_mod_label.dds");
        if (n <= 0 || size_t(n) >= cap) return 0;
        labelRequested = true;
        return 1;
    }
    if (_strnicmp(path,"ui",2)) return 0;
    auto slash = std::strpbrk(path,"/\\");
    if (!slash) return 0;
    const char* sub = nullptr;
    if (!_stricmp(slash+1,"title_menu_list.lay")) sub = "title";
    else if (campInstalled && !_stricmp(slash+1,"menu_camp_root.lay")) sub = "camp";
    else return 0;
    struct Layout { const char* folder; int lang; };
    for (auto layout : {Layout{"ui",5}, {"ui_eng",1}, {"ui_fre",2}, {"ui_ger",3}, {"ui_spa",6}}) {
        auto file = layout.folder;
        if (size_t(slash-path)!=std::strlen(file) || _strnicmp(path,file,slash-path)) continue;
        layoutLanguage.store(layout.lang);
        int n = std::snprintf(out, cap, "YsX PN Mod\\core_mod\\ui_core\\%s\\%s.lay", sub, file);
        return n > 0 && size_t(n) < cap;
    }
    return 0;
}

Byte* node(Byte* group, const char* name) {
    if (!group) return nullptr;
    auto nodes = at<Byte**>(group, 0x258);
    auto count = at<size_t>(group, 0x260);
    if (!nodes || count > 64) return nullptr;
    for (size_t i = 0; i < count; ++i)
        if (nodes[i] && !std::strcmp(reinterpret_cast<char*>(nodes[i] + 0x78), name)) return nodes[i];
    return nullptr;
}

void visible(Byte* n, bool show) {
    if (!n) return;
    auto& flags = at<unsigned>(n, 0xbc);
    if (show) flags &= ~1u;
    else flags |= 1u;
}

Byte* rootOf(Byte* menu) {
    auto layout = at<Byte*>(menu, 0x278);
    return layout ? at<Byte*>(layout, 0xa0) : nullptr;
}

std::string clean(std::string s, size_t limit) {
    for (char& c : s) if (c == '<' || c == '>' || static_cast<unsigned char>(c) < 32) c = ' ';
    if (s.size() <= limit) return s;
    while ((s[limit] & 0xc0) == 0x80) --limit;
    return s.substr(0,limit) + "...";
}

void loadLanguage() {
    catalogue.clear();
    if (!g_api) return;
    language = g_api->get_active_game_language ? g_api->get_active_game_language() : -1;
    if (language <= 0) language = layoutLanguage.load();
    char provider[128]{};
    if (language > 6 && g_api->api_version >= 11 && g_api->get_active_language_provider)
        g_api->get_active_language_provider(provider,sizeof provider);
    zh = !_stricmp(provider,"zh_cn");
    auto svc = static_cast<const YsXWordV1*>(g_api->get_service("ysx.word",1,nullptr));
    if (svc && svc->size >= sizeof(*svc) && svc->catalogue) {
        auto receive = [](const char* k,const char* v,void*) -> int {
            if (!k || !v || !*v || std::strpbrk(v,"<>\r\n") || std::strlen(v)>512) return 0;
            return catalogue.emplace(k,v).second;
        };
        if (!svc->catalogue("ui_core",language,provider,receive,nullptr)) catalogue.clear();
    }
    auto msg = "enum=" + std::to_string(language) + " provider=" + provider + " keys=" + std::to_string(catalogue.size());
    LogInfo("TITLE_LANG",msg.c_str());
}

void collect(void*, const char* id, const char* label, const char* desc, bool on, bool failed, bool restart) {
    std::string key = std::string("mod.")+id;
    std::string prefix;
    const char* raw_label = label ? label : "";
    if (!tab && raw_label[0] == ' ') {
        // Preserve manager-emitted tree indentation & box-drawing prefix ("  └─ ", "  ├─ ", "  │  ")
        // even when words.ini overrides mod.<id>.name.
        const char* p = raw_label;
        bool has_branch = false;
        while (*p) {
            if (*p == ' ') { ++p; continue; }
            const auto b0 = static_cast<unsigned char>(p[0]);
            if (b0 == 0xE2 && p[1] && p[2]) {
                const auto b1 = static_cast<unsigned char>(p[1]);
                const auto b2 = static_cast<unsigned char>(p[2]);
                if (b1 == 0x94 && (b2 == 0x80 || b2 == 0x82 || b2 == 0x94 || b2 == 0x9C)) {
                    has_branch = true;
                    p += 3;
                    continue;
                }
            }
            break;
        }
        if (has_branch && p > raw_label) {
            prefix.assign(raw_label, p);
            raw_label = p;
        }
    }
    if (!tab) {
        raw_label = word((key+".name").c_str(), raw_label);
        desc = word((key+".desc").c_str(), desc);
    }
    auto name = prefix + clean(raw_label, tab ? 240 : 120);
    if (!tab && failed) name += std::string("  [")+word("error","Error")+"]";
    else if (restart) name += std::string("  [")+word("restart","Restart")+"]";
    rows.push_back({id, name, clean(desc, 240), on});
}

void put(Byte* group, const char* name, const char* text) {
    if (auto n = node(group, name)) g_fn_set_ui_text(n, text);
}

void refresh() {
    rows.clear();
    if (localized) localized->list(tab,zh ? 0 : language,lookup,collect,nullptr);
    else bridge->list(tab, collect, nullptr);
    index = std::clamp(index, 0, std::max(0, int(rows.size()) - 1));
}

void render(Byte* panel) {
    constexpr const char* cn[] = {"模组","编号","归属","依赖","读取·存档"};
    constexpr const char* en[] = {"Mods","IDs","Owners","Deps","IO & Save"};
    const char* names[5]{};
    for (int i=0; i<5; ++i) names[i] = word(("tab"+std::to_string(i)).c_str(),zh ? cn[i] : en[i]);
    put(panel, "heading", word("heading",zh ? "模组管理" : "Mods"));
    for (int i=0; i<5; ++i) {
        auto key = std::to_string(i);
        visible(node(panel,("active"+key).c_str()), tab == i);
        visible(node(panel,("tab"+key).c_str()), tab != i);
        visible(node(panel,("selected"+key).c_str()), tab == i);
        visible(node(panel,("tabname"+key).c_str()), tab != i);
        auto label = (tab == i ? "selected" : "tabname") + key;
        std::string title = tab == i ? names[i] : std::string("<c996>")+names[i]+"</c>";
        put(panel,label.c_str(),title.c_str());
    }
    int start = index / 8 * 8;
    char count[96]{};
    std::snprintf(count,sizeof(count),"%s   %d / %d",names[tab],rows.empty()?0:index+1,int(rows.size()));
    put(panel,"category",count);
    for (int i=0; i<8; ++i) {
        auto group = node(panel, ("row"+std::to_string(i)).c_str());
        visible(group, start+i < int(rows.size()));
        if (start+i >= int(rows.size())) continue;
        auto& row = rows[start+i];
        bool focus = start+i == index;
        visible(node(group,"pointer"),focus);
        visible(node(group,"detail"),tab != 0);
        for (auto key : {"name","track","offlabel","onlabel"}) visible(node(group,key),!tab);
        visible(node(group,"off"),!tab && !row.on);
        visible(node(group,"on"),!tab && row.on);
        put(group,tab ? "detail" : "name",row.text.c_str());
        if (tab) continue;
        put(group,"offlabel",word("off",zh ? "关闭" : "OFF"));
        put(group,"onlabel",word("on",zh ? "开启" : "ON"));
    }
    put(panel,"info",rows.empty() ? (word("empty",zh ? "暂无条目" : "No entries")) :
        (tab ? rows[index].text.c_str() : rows[index].desc.c_str()));
    put(panel,"help",word("tabs",zh ? "切换标签" : "Tabs"));
    put(panel,"select",word("select",zh ? "选择" : "Select"));
    bool share=tab==4 && !rows.empty() && rows[index].id=="@share";
    visible(node(panel,"toggle_key"),!tab || share);
    put(panel,"toggle",share ? word("share.open",zh ? "打开" : "Open") : tab ? "" : (word("toggle",zh ? "切换" : "Toggle")));
    put(panel,"back",word("back",zh ? "返回" : "Back"));
}

enum Action : unsigned { Up=1, Down=2, Prev=4, Next=8, Accept=16, Back=32, Click=64,
                         Off=128, On=256, PgUp=512, PgDown=1024 };
unsigned previous{};
POINT lastMouse{-1,-1};
ULONGLONG repeatAt{};

using ReadAction = unsigned (*)(Byte*,int);
using PlaySE = void (*)(Byte*,int,int,void*);
ReadAction readAction{};
PlaySE playSE{};

enum MenuSE { Confirm=30001, Cancel=30002, Denied=30003, Move=30004 };

void sound(MenuSE id) {
    if (!playSE || !api.game || !*api.game) return;
    // S1 title menu SE defaults from 0x6dfb08. The engine owns volume and output.
    alignas(16) unsigned params[32]{};
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto empty = base + 0xb24140;
    std::memcpy(params,&empty,sizeof empty);
    params[0x34/4] = ~0u;
    params[0x50/4] = 3;
    params[0x44/4] = params[0x64/4] = params[0x6c/4] = 0x3f800000;
    playSE(*api.game,0,id,params);
}

unsigned stickPage(int y) {
    if (y > ((previous & PgUp) ? 11000 : 19000)) return PgUp;
    if (y < ((previous & PgDown) ? -11000 : -19000)) return PgDown;
    return 0;
}

bool isGameWindowForeground(HWND& outWin) {
    outWin = GetForegroundWindow();
    DWORD pid{};
    GetWindowThreadProcessId(outWin, &pid);
    return outWin && pid == GetCurrentProcessId();
}

bool sampleMouseClient(HWND win, POINT& mouse) {
    RECT r{};
    POINT p{};
    if (!win || !GetClientRect(win,&r) || !r.right || !r.bottom || !GetCursorPos(&p) || !ScreenToClient(win,&p))
        return false;
    double scale = std::min(r.right/1920., r.bottom/1080.);
    mouse = {LONG((p.x-r.right/2)/scale+960), LONG((p.y-r.bottom/2)/scale+540)};
    return true;
}

// Read raw ph3lib::input devices so Xbox (XInput), DualSense/Switch/SteamDeck (SDL),
// and RawInput Mouse all work identically regardless of keybindings.
void sampleRawDevices(bool hasActionInput, unsigned& buttons, bool& modTrigger) {
    if (!rawInputSlot) return;
    Byte* raw = *rawInputSlot;
    if (!raw) return;
    if (Byte* mouse = at<Byte*>(raw, 0x08)) {
        if (at<uint8_t>(mouse, 0x09)) modTrigger = true; // Mouse::Middle
    }
    auto** begin = at<Byte**>(raw, 0x10);
    auto** end = at<Byte**>(raw, 0x18);
    if (!begin || !end || end <= begin || size_t(end - begin) > 16) return;
    for (auto** it = begin; it < end; ++it) {
        Byte* pad = *it;
        if (!pad) continue;
        if (at<uint8_t>(pad, 0x12)) modTrigger = true; // Gamepad::L3 (code 10)
        if (at<uint8_t>(pad, 0x08)) buttons |= Accept; // A
        if (at<uint8_t>(pad, 0x09)) buttons |= Back;   // B
        if (at<uint8_t>(pad, 0x0C) || at<uint8_t>(pad, 0x1D)) buttons |= Up;
        if (at<uint8_t>(pad, 0x0D) || at<uint8_t>(pad, 0x1E)) buttons |= Down;
        if (at<uint8_t>(pad, 0x0E)) buttons |= Off;
        if (at<uint8_t>(pad, 0x0F)) buttons |= On;
        if (!hasActionInput && at<uint8_t>(pad, 0x10)) buttons |= Prev; // L1
        if (!hasActionInput && at<uint8_t>(pad, 0x11)) buttons |= Next; // R1
        if (at<uint8_t>(pad, 0x25)) buttons |= PgUp;   // RightStickHoldUp
        if (at<uint8_t>(pad, 0x26)) buttons |= PgDown; // RightStickHoldDown
    }
}

bool sampleCampTrigger(POINT& mouse, bool& leftClickOnPrompt) {
    leftClickOnPrompt = false;
    HWND win{};
    if (!isGameWindowForeground(win)) return false;
    bool trig = (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    unsigned unused = 0;
    sampleRawDevices(true, unused, trig);
    XINPUT_STATE state{};
    if (XInputGetState(0, &state) == ERROR_SUCCESS) {
        if (state.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) trig = true;
    }
    if (sampleMouseClient(win, mouse) && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
        if (mouse.x >= 214 && mouse.x <= 440 && mouse.y >= 142 && mouse.y <= 214)
            leftClickOnPrompt = true;
    }
    return trig;
}

unsigned sample(POINT& mouse) {
    HWND win{};
    if (!isGameWindowForeground(win)) return 0;
    auto key=[](int k){ return (GetAsyncKeyState(k)&0x8000)!=0; };
    unsigned buttons = 0;
    if (key(VK_UP)||key('W')) buttons |= Up;
    if (key(VK_DOWN)||key('S')) buttons |= Down;
    auto input = readAction && api.game && *api.game ? *api.game + 0x1fde8 : nullptr;
    if (input ? (readAction(input,30005)&1) : key('Q')) buttons |= Prev;
    if (input ? (readAction(input,30006)&1) : key('E')) buttons |= Next;
    if (key(VK_RETURN)||key(VK_SPACE)) buttons |= Accept;
    if (key(VK_ESCAPE)||key(VK_RBUTTON)) buttons |= Back;
    if (key(VK_LEFT)) buttons |= Off;
    if (key(VK_RIGHT)) buttons |= On;
    if (key(VK_PRIOR)) buttons |= PgUp;
    if (key(VK_NEXT)) buttons |= PgDown;
    if (sampleMouseClient(win, mouse) && key(VK_LBUTTON)) buttons |= Click;
    bool unusedTrig = false;
    sampleRawDevices(input != nullptr, buttons, unusedTrig);
    XINPUT_STATE state{};
    if (XInputGetState(0,&state)==ERROR_SUCCESS) {
        auto& pad = state.Gamepad;
        auto b = pad.wButtons;
        buttons |= stickPage(pad.sThumbRY);
        if ((b&XINPUT_GAMEPAD_DPAD_UP)||pad.sThumbLY>18000) buttons |= Up;
        if ((b&XINPUT_GAMEPAD_DPAD_DOWN)||pad.sThumbLY<-18000) buttons |= Down;
        if (!input && (b&XINPUT_GAMEPAD_LEFT_SHOULDER)) buttons |= Prev;
        if (!input && (b&XINPUT_GAMEPAD_RIGHT_SHOULDER)) buttons |= Next;
        if (b&XINPUT_GAMEPAD_A) buttons |= Accept;
        if (b&XINPUT_GAMEPAD_B) buttons |= Back;
        if (b&XINPUT_GAMEPAD_DPAD_LEFT) buttons |= Off;
        if (b&XINPUT_GAMEPAD_DPAD_RIGHT) buttons |= On;
    }
    return buttons;
}

// Native menu_anime_play (S1, forward playback). Works on any fdk::ui::Layout*.
Byte* clipFrom(Byte* layout, const char* name) {
    if (!layout) return nullptr;
    auto players = at<Byte*>(layout,0xc8);
    if (!players) return nullptr;
    auto list = at<Byte**>(players,0);
    auto count = at<size_t>(players,8);
    if (!list || count > 128) return nullptr;
    for (size_t i=0; i<count; ++i) {
        auto def = list[i] ? at<char*>(list[i],0) : nullptr;
        if (def && !std::strcmp(def,name)) return list[i];
    }
    return nullptr;
}

Byte* clip(const char* name) {
    return parent ? clipFrom(at<Byte*>(parent,0x278), name) : nullptr;
}

void startPlayer(Byte* player) {
    if (!player) return;
    at<float>(player,0x24) = 1.f;
    at<unsigned>(player,0x28) = 1;
    at<float>(player,0x20) = 0.f;
}

bool playerFinished(Byte* player, ULONGLONG now, ULONGLONG deadline) {
    if (!player) return true;
    if (!(at<unsigned>(player,0x28)&1)) return true;
    if (now >= deadline) {
        at<unsigned>(player,0x28) &= ~1u;
        return true;
    }
    return false;
}

struct Transition {
    Byte *playing{}, *incoming{};
    bool opening{};
    ULONGLONG deadline{};
} transition;

void play(Byte* player, ULONGLONG now) {
    transition.playing = player;
    transition.deadline = now+1000;
    startPlayer(player);
}

void campBeginClose(Byte* layout, ULONGLONG now);

void advance(Byte* panel, ULONGLONG now) {
    auto& t = transition;
    if (t.playing && (at<unsigned>(t.playing,0x28)&1)) {
        if (now < t.deadline) return;
        at<unsigned>(t.playing,0x28) &= ~1u;
    }
    if (t.incoming || !t.playing) {
        auto root = rootOf(parent);
        visible(node(root,"cursor"),!t.opening);
        visible(node(root,"items"),!t.opening);
        visible(panel,t.opening);
        if (t.opening) titleFadeOutVfx(0.f);
        else titleFadeInVfx(t.incoming ? 0.2f : 0.f, !t.incoming);
        if (t.incoming) {
            play(t.incoming,now);
            t.incoming = nullptr;
            return;
        }
    }
    active = t.opening;
    captureWheel(t.opening);
    t = {};
    if (active) {
        lastMouse = {-1,-1};
        previous = sample(lastMouse);
        repeatAt = now+380;
    } else {
        titleFadeInVfx(0.f, true);
        at<int>(parent,0x210) = 2;
        at<unsigned>(parent,0x258) &= ~0x100u;
        LogInfo("TITLE_BACK","Returned from settings.");
    }
}

void switchPage(Byte* panel, bool opening, ULONGLONG now) {
    active = true;
    auto out = clip("change_out"), in = clip("change_in");
    transition = {};
    captureWheel(false);
    transition.opening = opening;
    if (opening) titleFadeOutVfx((out && in) ? 0.2f : 0.f);
    if (out && in) {
        transition.incoming = in;
        play(out,now);
    } else advance(panel,now);
}

void panelInput(Byte* panel, unsigned held, POINT mouse, ULONGLONG now) {
    unsigned action = held & ~previous;
    if (held != previous) repeatAt = now+380;
    else if (now >= repeatAt) {
        action |= held & (Up|Down|PgUp|PgDown);
        repeatAt = now+((held & (PgUp|PgDown)) ? 240 : 110);
    }
    previous = held;
    bool moved = mouse.x != lastMouse.x || mouse.y != lastMouse.y;
    lastMouse = mouse;
    if (wheel && wheel->enabled) wheelRemainder+=wheel->delta.exchange(0);
    int pages = -wheelRemainder/WHEEL_DELTA;
    wheelRemainder%=WHEEL_DELTA;
    if (action & PgUp) pages=-1;
    if (action & PgDown) pages=1;
    if (!action && !moved && !pages) return;
    int old = index, dest = tab, n = int(rows.size());
    if (action & Click) {
        if (mouse.x >= 622 && mouse.x < 1462 && mouse.y >= 123 && mouse.y < 180)
            dest = (mouse.x-622)/168;
        if (mouse.y >= 113 && mouse.y < 177) {
            if (mouse.x >= 518 && mouse.x < 582) action |= Prev;
            if (mouse.x >= 1468 && mouse.x < 1532) action |= Next;
        }
        if (mouse.y >= 996 && mouse.y < 1058) {
            if (mouse.x >= 335 && mouse.x < 389) action |= Prev;
            if (mouse.x >= 389 && mouse.x < 445) action |= Next;
            if (mouse.x >= 775 && mouse.x < 829) action |= Up;
            if (mouse.x >= 829 && mouse.x < 885) action |= Down;
            if (mouse.x >= 1185 && mouse.x < 1420) action |= Accept;
            if (mouse.x >= 1625 && mouse.x < 1820) action |= Back;
        }
    }
    if (action & Back) {
        sound(Cancel);
        if (campActive && camp) campBeginClose(at<Byte*>(camp,0x18), now);
        else switchPage(panel,false,now);
        return;
    }
    if (action & Prev) dest = (tab+4)%5;
    if (action & Next) dest = (tab+1)%5;
    MenuSE cue = Move;
    if (dest != tab) {
        wheelRemainder=0;
        tab = dest;
        index = 0;
        refresh();
    } else if (n) {
        if (action & Up) index = (index+n-1)%n;
        else if (action & Down) index = (index+1)%n;
        else if (pages && !(action & (Click|Accept|Off|On))) {
            int page=std::clamp(index/8+pages,0,(n-1)/8);
            index=std::min(n-1,page*8+index%8);
        }
        else if ((moved || (action & Click)) && mouse.x>=250 && mouse.x<1740 &&
                 mouse.y>=247 && mouse.y<879 && (mouse.y-247)%79 < 68) {
            int hit = (index/8)*8 + (mouse.y-247)/79;
            if (hit < n) {
                index = hit;
                if (tab==4 && rows[index].id=="@share" && (action&Click)) action |= Accept;
                if ((action & Click) && mouse.x>=1280 && mouse.x<1680)
                    action |= mouse.x < 1480 ? Off : On;
            }
        }
        if (tab==4 && rows[index].id=="@share" && (action&Accept)) {
            bridge->toggle("@share");
            cue=Confirm;
        } else if (!tab && ((action&Accept) || (action & (rows[index].on ? Off : On)))) {
            auto id = rows[index].id;
            bool wasOn = rows[index].on;
            bridge->toggle(id.c_str());
            refresh();
            cue = index < int(rows.size()) && rows[index].id == id && rows[index].on != wasOn ? Confirm : Denied;
        } else if (old == index) return;
    } else return;
    sound(cue);
    render(panel);
}

bool pump() {
    auto root = rootOf(parent);
    auto panel = node(root,"mods_panel");
    if (!panel) {
        titleFadeInVfx(0.f, true);
        captureWheel(false);
        active = false;
        transition = {};
        return false;
    }
    POINT mouse{-1,-1};
    if (active) {
        if (transition.playing) {
            advance(panel,GetTickCount64());
            return active;
        }
        auto held = sample(mouse);
        panelInput(panel,held,mouse,GetTickCount64());
        return active;
    }
    auto list = at<Byte**>(parent,0x20);
    auto n = at<size_t>(parent,0x28);
    int pick = at<int>(parent,0x3c);
    if (!list || n>16 || pick<0 || size_t(pick)>=n) return false;
    bool focus = false;
    for (size_t i=0; i<n; ++i) {
        if (!list[i] || at<int>(list[i],0x10)!=entryId) continue;
        auto group = at<Byte*>(list[i],0x30);
        focus = size_t(pick)==i && !(at<unsigned>(parent,0x258)&0x100);
        visible(node(group,"mods_hit"),true);
        visible(node(group,"btn"),false);
        bool ready=logo && labelRequested;
        visible(node(group,"mods_heading"),!focus && !caption && !ready);
        visible(node(group,"mods_logo"),!focus && ready);
        visible(node(group,"mods_caption"),!focus && caption);
        break;
    }
    if (!focus || at<int>(parent,0x210)!=3) return false;
    tab = index = 0;
    refresh();
    render(panel);
    switchPage(panel,true,GetTickCount64());
    LogInfo("TITLE_OPEN","Native settings panel opened.");
    return true;
}

bool topCommand(Byte* thread, int argc) {
    if (!thread || at<int>(thread,0x70) != argc) return false;
    auto stack = at<Byte*>(thread,0x58);
    int end = at<int>(thread,0x64);
    return stack && end >= argc*4 && at<unsigned>(stack,end-4) == 0x40000000;
}

// General-purpose ListMenu hook registry piggybacking on core_ui's single ListMenu detour.
struct ListMenuHookEntry {
    uint32_t                 id;
    std::string              mod_id;
    int32_t                  target_menu_id;
    YsXUi_ListMenuAdd_Fn     on_add;
    YsXUi_ListMenuConfirm_Fn on_confirm;
    YsXUi_ListMenuTick_Fn    on_tick;
    void*                    user;
};
struct InjectedListMenuRow {
    Byte*    menu;
    int32_t  menu_id;
    int32_t  item_id;
    uint32_t hook_id;
};
struct ActiveListMenuWait {
    Byte*                 menu{};
    int32_t               menu_id{};
    int32_t               item_id{};
    uint32_t              hook_id{};
    YsXUi_ListMenuTick_Fn on_tick{};
    void*                 user{};
};
std::mutex                       listHookMtx;
std::vector<ListMenuHookEntry>   listHooks;
std::atomic<uint32_t>            listHookCount{0};
uint32_t                         nextListHookId = 1u;
std::vector<InjectedListMenuRow> injectedListRows;
ActiveListMenuWait               activeListWait{};

bool decodeScpInt(uint32_t raw, int32_t& out) {
    if ((raw >> 30) != 1u) return false;
    out = static_cast<int32_t>(raw << 2) >> 2;
    return true;
}

bool menuHasItemId(Byte* menu, int32_t item_id) {
    auto list = at<Byte**>(menu, 0x20);
    auto n = at<size_t>(menu, 0x28);
    if (!list || n > 64) return false;
    for (size_t i = 0; i < n; ++i) {
        if (list[i] && at<int32_t>(list[i], 0x10) == item_id) return true;
    }
    return false;
}

void pruneStaleInjectedRows(Byte* mgr) {
    injectedListRows.erase(
        std::remove_if(injectedListRows.begin(), injectedListRows.end(),
                       [mgr](const InjectedListMenuRow& r) { return !r.menu || findMenu(mgr, r.menu_id) != r.menu; }),
        injectedListRows.end());
}

void releaseActiveListWait(bool restore_menu) {
    if (activeListWait.menu && restore_menu) {
        if (findMenu(manager(), activeListWait.menu_id) == activeListWait.menu) {
            visible(rootOf(activeListWait.menu), true);
            at<int>(activeListWait.menu, 0x210) = 2;
            at<unsigned>(activeListWait.menu, 0x258) &= ~0x100u;
        }
    }
    activeListWait = {};
}

uint32_t registerListMenuHook(const YsXUiListMenuHookDesc* desc) {
    if (!desc || desc->struct_size < sizeof(YsXUiListMenuHookDesc) ||
        !desc->mod_id || !desc->mod_id[0] || !originalAdd || (!originalWait && !originalWaitSimple) || !api.add) return 0u;
    if (!desc->on_add_item && !desc->on_confirm) return 0u;
    std::lock_guard<std::mutex> lk(listHookMtx);
    if (nextListHookId == 0xFFFFFFFFu) return 0u;
    ListMenuHookEntry e{};
    e.id             = nextListHookId++;
    e.mod_id         = desc->mod_id;
    e.target_menu_id = desc->target_menu_id;
    e.on_add         = desc->on_add_item;
    e.on_confirm     = desc->on_confirm;
    e.on_tick        = desc->on_wait_tick;
    e.user           = desc->user_data;
    listHooks.push_back(std::move(e));
    listHookCount.store(static_cast<uint32_t>(listHooks.size()), std::memory_order_release);
    return listHooks.back().id;
}

int unregisterListMenuHook(uint32_t hook_id) {
    if (!hook_id) return 0;
    std::lock_guard<std::mutex> lk(listHookMtx);
    const size_t before = listHooks.size();
    listHooks.erase(
        std::remove_if(listHooks.begin(), listHooks.end(),
                       [hook_id](const ListMenuHookEntry& e) { return e.id == hook_id; }),
        listHooks.end());
    listHookCount.store(static_cast<uint32_t>(listHooks.size()), std::memory_order_release);
    if (activeListWait.hook_id == hook_id) releaseActiveListWait(true);
    injectedListRows.erase(
        std::remove_if(injectedListRows.begin(), injectedListRows.end(),
                       [hook_id](const InjectedListMenuRow& r) { return r.hook_id == hook_id; }),
        injectedListRows.end());
    return (listHooks.size() != before) ? 1 : 0;
}

void unregisterListMenuHooksByMod(const char* mod_id) {
    if (!mod_id || !mod_id[0]) return;
    std::lock_guard<std::mutex> lk(listHookMtx);
    std::vector<uint32_t> removed;
    listHooks.erase(
        std::remove_if(listHooks.begin(), listHooks.end(),
                       [&](const ListMenuHookEntry& e) {
                           if (_stricmp(e.mod_id.c_str(), mod_id) == 0) {
                               removed.push_back(e.id);
                               return true;
                           }
                           return false;
                       }),
        listHooks.end());
    listHookCount.store(static_cast<uint32_t>(listHooks.size()), std::memory_order_release);
    for (uint32_t id : removed) {
        if (activeListWait.hook_id == id) releaseActiveListWait(true);
        injectedListRows.erase(
            std::remove_if(injectedListRows.begin(), injectedListRows.end(),
                           [id](const InjectedListMenuRow& r) { return r.hook_id == id; }),
            injectedListRows.end());
    }
}

void clearListMenuHooks() {
    std::lock_guard<std::mutex> lk(listHookMtx);
    releaseActiveListWait(false);
    injectedListRows.clear();
    listHooks.clear();
    listHookCount.store(0u, std::memory_order_release);
}

bool handleCustomListMenuWait(Byte* thread) {
    if (!thread || (listHookCount.load(std::memory_order_acquire) == 0u && !activeListWait.menu)) return false;
    const int argc = at<int>(thread, 0x70);
    auto stack = at<Byte*>(thread, 0x58);
    const int end = at<int>(thread, 0x64);
    int32_t menu_id = 0;
    if (argc < 1 || !stack || end < 4 || !decodeScpInt(at<uint32_t>(stack, end - 4), menu_id) || menu_id == 0) {
        return false;
    }
    Byte* mgr = manager();
    Byte* menu = findMenu(mgr, menu_id);

    if (activeListWait.menu) {
        if (findMenu(mgr, activeListWait.menu_id) != activeListWait.menu) {
            activeListWait = {};
            return false;
        }
        if (activeListWait.menu_id != menu_id) return false;
        int keep = 0;
        if (activeListWait.on_tick) {
            try { keep = activeListWait.on_tick(menu_id, activeListWait.item_id, activeListWait.user); }
            catch (...) { keep = 0; }
        }
        if (!keep) releaseActiveListWait(true);
        at<unsigned>(thread, 0x74) |= 4u;
        return true;
    }

    if (!menu || at<int>(menu, 0x210) != 3 || (at<unsigned>(menu, 0x258) & 0x100u)) return false;
    auto list = at<Byte**>(menu, 0x20);
    auto n = at<size_t>(menu, 0x28);
    int pick = at<int>(menu, 0x3C);
    if (!list || n > 64 || pick < 0 || size_t(pick) >= n || !list[pick]) return false;
    const int32_t chosen_id = at<int32_t>(list[pick], 0x10);

    uint32_t owner_hook_id = 0;
    for (const auto& r : injectedListRows) {
        if (r.menu == menu && r.menu_id == menu_id && r.item_id == chosen_id) {
            owner_hook_id = r.hook_id;
            break;
        }
    }
    if (!owner_hook_id) return false;

    ListMenuHookEntry hook{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(listHookMtx);
        for (const auto& e : listHooks) {
            if (e.id == owner_hook_id) { hook = e; found = true; break; }
        }
    }
    if (!found || !hook.on_confirm) return false;

    int hold = 0;
    try { hold = hook.on_confirm(menu_id, chosen_id, hook.user); }
    catch (...) { hold = 0; }
    if (hold && hook.on_tick) {
        visible(rootOf(menu), false);
        activeListWait = {menu, menu_id, chosen_id, hook.id, hook.on_tick, hook.user};
    } else {
        at<int>(menu, 0x210) = 2;
        at<unsigned>(menu, 0x258) &= ~0x100u;
    }
    at<unsigned>(thread, 0x74) |= 4u;
    return true;
}

void wait(void* cmd, Byte* thread) {
    if (parent && topCommand(thread, 3)) {
        auto mgr = manager();
        if (findMenu(mgr, 0) != parent) {
            titleFadeInVfx(0.f, true);
            transition = {};
            parent = nullptr;
            captureWheel(false);
            active = false;
        } else if (pump()) {
            at<unsigned>(thread,0x74) |= 4;
            return;
        }
    } else if (handleCustomListMenuWait(thread)) {
        return;
    }
    originalWait(cmd, thread);
}

// SYSCALL(0x0F, 0x11) ListMenuWait(menu_id) used by in-game script choice menus (e.g. sys_shop.dat::M_SHOP).
void waitSimple(void* cmd, Byte* thread) {
    if (handleCustomListMenuWait(thread)) {
        return;
    }
    originalWaitSimple(cmd, thread);
}

bool hasCaption() {
    if (!zh || !g_api || !g_api->exe_dir) return false;
    bool enabled = false;
    bridge->list(0, [](void* data,const char* id,const char*,const char*,bool on,bool failed,bool restart) {
        if (!std::strcmp(id,"zh_cn")) *static_cast<bool*>(data) = on && !failed && !restart;
    }, &enabled);
    if (!enabled) return false;
    // Probe a BC7 block inside the relocated caption at (1856, 1420) in 2048-space
    // ((3712, 2840) in 4096-space; probe at x=3776, y=2912). Old packs use live text.
    auto dir = std::filesystem::u8path(g_api->exe_dir) / "YsX PN Mod/mods/zh_cn/override/asset/dx11";
    for (auto folder : {"image","image_eng"}) {
        std::ifstream f(dir / folder / "ui_title.dds",std::ios::binary);
        char block[12];
        if (!f.seekg(148+2912*4096+4*3776).read(block,sizeof block) ||
            std::memcmp(block,"\x80\x1a\xb0\xee\x84\xfb\x90\xc0\x30\xb9\xff\x75",sizeof block)) return false;
    }
    return true;
}

void insert(Byte* menu) {
    if (!menu || !node(rootOf(menu),"mods_panel") || !g_fn_set_ui_text || !node(at<Byte*>(menu, 0x280), "mods_heading")) return;
    loadLanguage();
    ScriptHandler h{};
    auto count = at<size_t>(menu, 0x28);
    auto help = std::string("<c996>")+word("hint",zh ? "管理已安装的模组。" : "Manage installed mods.")+"</c>";
    api.add(menu, entryId, &h, 0, "", help.c_str(), nullptr);
    if (at<size_t>(menu, 0x28) != count+1) return;
    auto item = at<Byte**>(menu, 0x20)[count];
    auto group = at<Byte*>(item, 0x30);
    auto heading = node(group, "mods_heading");
    if (!heading) return;
    visible(node(group, "btn"), false);
    visible(node(group, "mods_hit"), true);
    auto sprite = node(group,"mods_caption");
    caption = sprite && !std::strcmp(word("entry","模组"),"模组") && hasCaption();
    visible(sprite,caption);
    auto lettering = node(group,"mods_logo");
    const auto entry=word("entry",zh ? "模组" : "MOD");
    logo = !zh && lettering && !std::strcmp(entry,"MOD");
    visible(lettering,logo && labelRequested);
    visible(heading,!caption && !(logo && labelRequested));
    transition = {};
    g_fn_set_ui_text(heading,entry);
    parent = menu;
    captureWheel(false);
    active = false;
    LogInfo("TITLE_ADD","Inserted native Mods caption before System.");
}

void add(void* cmd, Byte* thread) {
    if (topCommand(thread, 5)) {
        auto stack = at<Byte*>(thread,0x58);
        if (at<unsigned>(stack,at<int>(thread,0x64)-8) == 0x40000004)
            insert(findMenu(manager(), 0));
    }

    bool capture = false;
    int32_t menu_id = 0, added_id = 0;
    uint32_t stack_snap[96]{};
    size_t snap_count = 0;
    if (thread && listHookCount.load(std::memory_order_acquire) > 0u) {
        const int argc = at<int>(thread, 0x70);
        auto stack = at<Byte*>(thread, 0x58);
        const int end = at<int>(thread, 0x64);
        if (argc >= 2 && stack && end >= 8 &&
            decodeScpInt(at<uint32_t>(stack, end - 4), menu_id) &&
            decodeScpInt(at<uint32_t>(stack, end - 8), added_id) &&
            menu_id != 0) {
            const size_t total_words = static_cast<size_t>(end / 4);
            snap_count = std::min<size_t>(total_words, std::size(stack_snap));
            std::memcpy(stack_snap,
                        reinterpret_cast<const uint32_t*>(stack) + (total_words - snap_count),
                        snap_count * sizeof(uint32_t));
            capture = true;
        }
    }

    originalAdd(cmd, thread);

    if (!capture || !api.add) return;
    Byte* mgr = manager();
    Byte* menu = findMenu(mgr, menu_id);
    if (!menu) return;

    std::vector<ListMenuHookEntry> snapshot;
    {
        std::lock_guard<std::mutex> lk(listHookMtx);
        for (const auto& e : listHooks) {
            if (e.on_add && (e.target_menu_id == -1 || e.target_menu_id == menu_id)) {
                snapshot.push_back(e);
            }
        }
    }
    if (snapshot.empty()) return;
    pruneStaleInjectedRows(mgr);

    for (const auto& hook : snapshot) {
        YsXUiListMenuInjectDesc inject{};
        inject.struct_size = sizeof(inject);
        int want = 0;
        try { want = hook.on_add(menu_id, added_id, stack_snap, snap_count, &inject, hook.user); }
        catch (...) { want = 0; }
        if (!want || inject.item_id <= 0 || !inject.label_utf8 || !inject.label_utf8[0]) continue;
        if (menuHasItemId(menu, inject.item_id)) continue;
        ScriptHandler h{};
        const auto before = at<size_t>(menu, 0x28);
        api.add(menu, inject.item_id, &h, 0, inject.label_utf8,
                inject.help_utf8 ? inject.help_utf8 : "", nullptr);
        if (at<size_t>(menu, 0x28) == before + 1) {
            injectedListRows.push_back({menu, menu_id, inject.item_id, hook.id});
        }
    }
}

// ListMenuAddItem_Top hides Debug by row number. The new row moves it past Exit.
void flag(void* cmd, Byte* thread) {
    if (parent && topCommand(thread,5) && findMenu(manager(),0)==parent) {
        auto args = reinterpret_cast<unsigned*>(at<Byte*>(thread,0x58)+at<int>(thread,0x64)-20);
        size_t n = at<size_t>(parent,0x28);
        auto list = at<Byte**>(parent,0x20);
        if (n>=2 && n<=16 && list && list[n-1] && at<int>(list[n-1],0x10)==6 &&
            args[0]==0x7fffffff && args[1]==0x40000000u+n-2 && args[2]==0x40000001 && args[3]==0x40000008) {
            ++args[1];
            originalFlag(cmd,thread);
            --args[1];
            LogInfo("TITLE_DEBUG","Adjusted hidden Debug index after insertion.");
            return;
        }
    }
    originalFlag(cmd,thread);
}

// ============================================================================
// In-Game Main Menu (MainMenuCampRoot) Native MOD Page + Dynamic Prompt
// ============================================================================

Byte* partRoot(Byte* part) {
    if (!part) return nullptr;
    Byte* lay = at<Byte*>(part, 0x08);
    return lay ? at<Byte*>(lay, 0xA0) : nullptr;
}

void setPartAlpha(Byte* part, float a) {
    if (Byte* r = partRoot(part)) at<float>(r, 0xDC) = a;
}

void setPartVisible(Byte* part, bool show) {
    visible(partRoot(part), show);
}

void setCampContentVisible(Byte* root, Byte* titlePart, Byte* hpPart, bool show) {
    for (auto nm : {"TopRight", "Center", "OutSide", "CurrencyParent", "HpLvStatusAnchor", "mods_camp_prompt"})
        visible(node(root, nm), show);
    setPartVisible(titlePart, show);
    setPartVisible(hpPart, show);
}

void campPlayClip(Byte* layout, const char* name, ULONGLONG now) {
    campPlaying = clipFrom(layout, name);
    campPhaseStart = now;
    campDeadline = now + 400;
    if (campPlaying) startPlayer(campPlaying);
}

void campBeginClose(Byte* layout, ULONGLONG now) {
    captureWheel(false);
    campPhase = CampPhase::ModsOut;
    campPlayClip(layout, "mods_out", now);
}

void campReset() {
    if (campActive) captureWheel(false);
    camp = nullptr;
    campActive = false;
    campPhase = CampPhase::None;
    campPlaying = nullptr;
    campPrevTrigger = false;
    campPrevClick = false;
}

bool hasCampCaption() {
    if (!zh || !g_api || !g_api->exe_dir || !bridge) return false;
    bool enabled = false;
    bridge->list(0, [](void* data,const char* id,const char*,const char*,bool on,bool failed,bool restart) {
        if (!std::strcmp(id,"zh_cn")) *static_cast<bool*>(data) = on && !failed && !restart;
    }, &enabled);
    if (!enabled) return false;
    // Probe a BC7 block inside slot (1824,1248,192,96) of zh_cn ui_camp.dds.
    auto dir = std::filesystem::u8path(g_api->exe_dir) / "YsX PN Mod/mods/zh_cn/override/asset/dx11";
    for (auto folder : {"image","image_eng"}) {
        std::ifstream f(dir / folder / "ui_camp.dds",std::ios::binary);
        char block[12];
        if (!f.seekg(148+325*8192+473*16).read(block,sizeof block) ||
            std::memcmp(block,"\xf8\xd0\xf7\xd5\x6a\xfe\x7f\xcd\xf6\xff\xda\xed",sizeof block)) return false;
    }
    return true;
}

void campSyncPromptLabel(Byte* root) {
    if (!root) return;
    Byte* prompt = node(root, "mods_camp_prompt");
    if (!prompt) return;
    const char* entry = word("entry", zh ? "模组" : "MOD");
    Byte* cap = node(prompt, "mods_camp_caption");
    Byte* log = node(prompt, "mods_camp_logo");
    Byte* lbl = node(prompt, "mods_camp_label");
    const bool useCap = cap && zh && !std::strcmp(entry, "模组") && hasCampCaption();
    const bool useLogo = !useCap && log && !zh && !std::strcmp(entry, "MOD") && labelInstalled && labelRequested;
    visible(cap, useCap);
    visible(log, useLogo);
    visible(lbl, !useCap && !useLogo);
    if (lbl && g_fn_set_ui_text) g_fn_set_ui_text(lbl, entry);
}

bool campCanOpen(Byte* self, Byte* layout) {
    if (!self || !layout || !bridge) return false;
    if (at<int>(self, 0x1F0) != 0) return false; // Only in normal interactive CampRoot state 0
    if (api.game && *api.game && at<int>(*api.game + 0x1FDE8, 0x150) > 0) return false;
    for (auto nm : {"In", "Out", "FadeIn", "FadeOut"}) {
        if (Byte* c = clipFrom(layout, nm)) {
            if (at<unsigned>(c, 0x28) & 1u) return false;
        }
    }
    return true;
}

void campUpdate(Byte* self, float dt) {
    if (!self || !campInstalled || !bridge) {
        originalCampUpdate(self, dt);
        return;
    }
    Byte* layout = at<Byte*>(self, 0x18);
    Byte* root = layout ? at<Byte*>(layout, 0xA0) : nullptr;
    Byte* panel = root ? node(root, "mods_panel") : nullptr;
    if (!layout || !root || !panel) {
        if (camp == self) campReset();
        originalCampUpdate(self, dt);
        return;
    }

    const ULONGLONG now = GetTickCount64();
    const bool resumed = (camp != self) || (now - campLastTick > 150);
    campLastTick = now;
    if (resumed && !campActive) {
        camp = self;
        loadLanguage();
        campSyncPromptLabel(root);
        POINT m{-1,-1};
        bool clickNow = false;
        campPrevTrigger = sampleCampTrigger(m, clickNow);
        campPrevClick = clickNow;
        originalCampUpdate(self, dt);
        return;
    }
    camp = self;

    Byte* mgr = at<Byte*>(self, 0x08);
    Byte* titlePart = mgr ? at<Byte*>(mgr, 0xE0) : nullptr;
    Byte* hpPart = at<Byte*>(self, 0x208);

    if (!campActive) {
        POINT m{-1,-1};
        bool clickNow = false;
        bool trigNow = sampleCampTrigger(m, clickNow);
        bool fired = (trigNow && !campPrevTrigger) || (clickNow && !campPrevClick);
        campPrevTrigger = trigNow;
        campPrevClick = clickNow;

        if (fired && campCanOpen(self, layout)) {
            loadLanguage();
            campSyncPromptLabel(root);
            tab = index = 0;
            refresh();
            render(panel);
            sound(Confirm);
            campActive = true;
            campPhase = CampPhase::CampOut;
            campPlayClip(layout, "Out", now);
            if (campFadeOutVfx) campFadeOutVfx(self, 0.2f);
            LogInfo("CAMP_OPEN", "In-game Camp MOD panel opened.");
            return;
        }
        originalCampUpdate(self, dt);
        return;
    }

    // Camp MOD panel is open or transitioning: suppress vanilla CampRoot input/state ticks.
    switch (campPhase) {
        case CampPhase::CampOut: {
            float p = std::clamp(float(now - campPhaseStart) / 200.f, 0.f, 1.f);
            setPartAlpha(titlePart, 1.f - p);
            setPartAlpha(hpPart, 1.f - p);
            if (playerFinished(campPlaying, now, campDeadline)) {
                setPartAlpha(titlePart, 0.f);
                setPartAlpha(hpPart, 0.f);
                if (campFadeOutVfx) campFadeOutVfx(self, 0.0f);
                setCampContentVisible(root, titlePart, hpPart, false);
                visible(panel, true);
                campPhase = CampPhase::ModsIn;
                campPlayClip(layout, "mods_in", now);
            }
            break;
        }
        case CampPhase::ModsIn: {
            if (playerFinished(campPlaying, now, campDeadline)) {
                at<float>(root, 0xDC) = 1.f;
                campPhase = CampPhase::Open;
                campPlaying = nullptr;
                captureWheel(true);
                lastMouse = {-1, -1};
                previous = sample(lastMouse);
                repeatAt = now + 380;
                bool clickNow = false;
                campPrevTrigger = sampleCampTrigger(lastMouse, clickNow);
                campPrevClick = clickNow;
            }
            break;
        }
        case CampPhase::Open: {
            POINT mouse{-1, -1};
            unsigned held = sample(mouse);
            bool clickNow = false;
            bool trigNow = sampleCampTrigger(mouse, clickNow);
            bool trigEdge = trigNow && !campPrevTrigger;
            campPrevTrigger = trigNow;
            campPrevClick = clickNow;
            if (trigEdge) {
                held |= Back;
                previous &= ~Back;
            }
            panelInput(panel, held, mouse, now);
            break;
        }
        case CampPhase::ModsOut: {
            if (playerFinished(campPlaying, now, campDeadline)) {
                visible(panel, false);
                setCampContentVisible(root, titlePart, hpPart, true);
                setPartAlpha(titlePart, 0.f);
                setPartAlpha(hpPart, 0.f);
                campPhase = CampPhase::CampIn;
                campPlayClip(layout, "In", now);
                if (campFadeInVfx) campFadeInVfx(self, 0.2f);
            }
            break;
        }
        case CampPhase::CampIn: {
            float p = std::clamp(float(now - campPhaseStart) / 200.f, 0.f, 1.f);
            setPartAlpha(titlePart, p);
            setPartAlpha(hpPart, p);
            if (playerFinished(campPlaying, now, campDeadline)) {
                setPartAlpha(titlePart, 1.f);
                setPartAlpha(hpPart, 1.f);
                at<float>(root, 0xDC) = 1.f;
                campPhase = CampPhase::None;
                campActive = false;
                campPlaying = nullptr;
                POINT m{-1,-1};
                bool clickNow = false;
                campPrevTrigger = sampleCampTrigger(m, clickNow);
                campPrevClick = clickNow;
                LogInfo("CAMP_BACK", "Returned to Camp Main Menu.");
            }
            break;
        }
        default:
            campActive = false;
            campPhase = CampPhase::None;
            break;
    }
}

Byte* campDtor(Byte* self, uint32_t flags) {
    if (self && self == camp) campReset();
    return originalCampDtor(self, flags);
}

bool install() {
    if (!g_api->get_service || !g_api->register_vfs_resolver || !g_api->mod_dir) return false;
    bridge = static_cast<const TitleModsV1*>(g_api->get_service("manager.title.settings",1,nullptr));
    if (!bridge) return false;
    wheel = static_cast<const TitleWheelV1*>(g_api->get_service("manager.title.wheel",1,nullptr));
    uint32_t version{};
    auto v2 = g_api->get_service("manager.title.settings",2,&version);
    localized = version==2 ? static_cast<const TitleModsV2*>(v2) : nullptr;
    std::error_code ec;
    auto modDir = std::filesystem::u8path(g_api->mod_dir);
    auto dir = modDir / "title";
    auto campDir = modDir / "camp";
    labelInstalled = std::filesystem::is_regular_file(dir / "ui_mod_label.dds",ec);
    for (auto f : {"ui.lay", "ui_eng.lay"})
        if (!std::filesystem::is_regular_file(dir / f, ec)) return false;
    campInstalled = std::filesystem::is_regular_file(campDir / "ui.lay", ec) &&
                    std::filesystem::is_regular_file(campDir / "ui_eng.lay", ec);
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto a = base + 0x489e30, w = base + 0x48cea0, ws = base + 0x48c600, f = base + 0x48b660;
    if (std::memcmp(reinterpret_cast<void*>(f),"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18",10)) return false;
    if (std::memcmp(reinterpret_cast<void*>(a),"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18",10) ||
        std::memcmp(reinterpret_cast<void*>(w),"\x48\x89\x5c\x24\x20\x55\x56\x57\x48\x83\xec\x20",12))
        return false;
    const bool has_wait_simple =
        !std::memcmp(reinterpret_cast<void*>(ws),"\x40\x53\x48\x83\xec\x20\x83\x7a\x70\x00",10);
    if (!std::memcmp(reinterpret_cast<void*>(base+0x313980),"\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54",10))
        playSE = reinterpret_cast<PlaySE>(base+0x313980);
    if (!std::memcmp(reinterpret_cast<void*>(base+0x2bfec0),"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18",10))
        readAction = reinterpret_cast<ReadAction>(base+0x2bfec0);
    if (!std::memcmp(reinterpret_cast<void*>(base+0x738a60),"\x48\x89\x74\x24\x18\x89\x54\x24\x10\x57\x48\x83\xec\x20",14) &&
        *reinterpret_cast<const uint8_t*>(base+0x738a8d) == 0xE8 &&
        *reinterpret_cast<const uint8_t*>(base+0x738b64) == 0xE8) {
        effectFind = reinterpret_cast<EffectFindFn>(base+0x738a60);
        int32_t relLock{}, relUnlock{};
        std::memcpy(&relLock, reinterpret_cast<const void*>(base+0x738a8e), 4);
        std::memcpy(&relUnlock, reinterpret_cast<const void*>(base+0x738b65), 4);
        effectMtxLock = reinterpret_cast<EffectMtxFn>(base + 0x738a92 + relLock);
        effectMtxUnlock = reinterpret_cast<EffectMtxFn>(base + 0x738b69 + relUnlock);
    }
    if (!std::memcmp(reinterpret_cast<void*>(base+0x86ddd0),"\x48\x83\xec\x28\x48\x8b\x05",7))
        rawInputSlot = reinterpret_cast<Byte**>(ResolveRipMemTarget(base+0x86ddd0+4, 3, 7));
    auto mouse = base + 0x876240;
    if (std::memcmp(reinterpret_cast<void*>(mouse),"\x40\x57\x48\x83\xec\x50\x48\x8b\x91\x88\x03\x00\x00",13) ||
        std::memcmp(reinterpret_cast<void*>(base+0x760ec5),"\x80\xb8\xac\x03\x00\x00\x00",7)) return false;
    if (!transaction.Begin() ||
        !StageNearDetour(transaction,"title_mouse",mouse,6,(void*)mouseUpdate,(void**)&originalMouseUpdate) ||
        !StageNearDetour(transaction,"title_add",a,5,(void*)add,(void**)&originalAdd) ||
        !StageNearDetour(transaction,"title_wait",w,5,(void*)wait,(void**)&originalWait) ||
        (has_wait_simple && !StageNearDetour(transaction,"title_wait_simple",ws,6,(void*)waitSimple,(void**)&originalWaitSimple)) ||
        !StageNearDetour(transaction,"title_flag",f,5,(void*)flag,(void**)&originalFlag))
        return false;

    if (campInstalled) {
        auto cu = base + 0x573a60, cd = base + 0x5739f0, rb = base + 0x7d3c30;
        auto vfxIn = base + 0x576ef0, vfxOut = base + 0x576fd0;
        if (!std::memcmp(reinterpret_cast<void*>(vfxIn),"\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x40\x48\x8b\xd9",13) &&
            !std::memcmp(reinterpret_cast<void*>(vfxIn+0x45),"\xc7\x80\x24\x01\x00\x00\x00\x00\x80\x3f",10))
            campFadeInVfx = reinterpret_cast<CampVfxFadeFn>(vfxIn);
        if (!std::memcmp(reinterpret_cast<void*>(vfxOut),"\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x40\x48\x8b\xd9",13) &&
            !std::memcmp(reinterpret_cast<void*>(vfxOut+0x45),"\x89\xb8\x24\x01\x00\x00",6))
            campFadeOutVfx = reinterpret_cast<CampVfxFadeFn>(vfxOut);
        const bool camp_sig_ok =
            !std::memcmp(reinterpret_cast<void*>(cu),"\x40\x53\x48\x83\xec\x30\x48\x8b\xd9",9) &&
            !std::memcmp(reinterpret_cast<void*>(cd),"\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20",10) &&
            !std::memcmp(reinterpret_cast<void*>(rb),"\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57",12);
        if (camp_sig_ok &&
            StageNearDetour(transaction,"camp_update",cu,6,(void*)campUpdate,(void**)&originalCampUpdate) &&
            StageNearDetour(transaction,"camp_dtor",cd,5,(void*)campDtor,(void**)&originalCampDtor) &&
            StageNearDetour(transaction,"camp_prompt_icon",rb,5,(void*)resolveBindings,(void**)&originalResolveBindings)) {
            LogInfo("CAMP_MODS_READY", "In-game Camp Menu MOD entry + dynamic icon hooks staged.");
        } else {
            campInstalled = false;
            LogWarn("CAMP_MODS_SKIP", "Camp Menu signatures mismatch; title MOD page remains active.");
        }
    }

    if (!transaction.ApplyAll()) return false;
    g_api->register_vfs_resolver(g_api->mod_id, resolve);
    return true;
}
}
