// Only a worker can wait while the main thread updates the native menu.
namespace save_prompt {
using namespace item_use;
constexpr int id = 0x5953;
DWORD mainThread{};
std::atomic<bool> ready{false};
std::mutex lock;
std::condition_variable changed;
struct Request {
    std::string report, title, accept;
    ULONGLONG expires{};
    Byte* menu{};
    int choice = -1;
    bool copying{};
    std::string lines[3];
} current;
bool waiting{};
int result{};

void finish(int answer) {
    current = {};
    result = answer;
    changed.notify_all();
}

void stop() {
    std::lock_guard<std::mutex> guard(lock);
    ready = false;
    finish(0);
}

int confirm(const char* report, const char* title, const char* accept) {
    if (!report || !*report || !title || !accept || GetCurrentThreadId() == mainThread) return -1;
    std::unique_lock<std::mutex> guard(lock);
    if (!ready || g_stopping) return -1;
    if (waiting || current.menu) return 0;
    current = {report, title, accept, GetTickCount64() + 60000};
    waiting = true;
    // The game may be waiting on this worker. Never wait for a menu that cannot open.
    if (!changed.wait_for(guard, std::chrono::seconds(1), []{ return current.menu || current.report.empty(); })) {
        finish(-1);
    } else if (!changed.wait_for(guard, std::chrono::seconds(60), []{ return current.report.empty(); })) {
        current.expires = 0;
        result = 0;
    }
    waiting = false;
    return result;
}

void copyReport() {
    const auto size = MultiByteToWideChar(CP_UTF8, 0, current.report.c_str(), -1, nullptr, 0);
    if (!size) return;
    auto memory = GlobalAlloc(GMEM_MOVEABLE, size * sizeof(wchar_t));
    if (!memory) return;
    auto text = static_cast<wchar_t*>(GlobalLock(memory));
    if (text) {
        MultiByteToWideChar(CP_UTF8, 0, current.report.c_str(), -1, text, size);
        GlobalUnlock(memory);
        if (OpenClipboard(GetActiveWindow())) {
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) memory = nullptr;
            CloseClipboard();
        }
    }
    if (memory) GlobalFree(memory);
}

void pump() {
    if (GetCurrentThreadId() != mainThread || !g_item_tab_installed) return;
    auto mgr = manager();
    ready = mgr != nullptr;
    std::lock_guard<std::mutex> guard(lock);
    if (current.report.empty()) return;
    const auto now = GetTickCount64();
    auto menu = findMenu(mgr, id);
    if (current.menu) {
        if (menu != current.menu) { finish(0); return; }
        const int state = at<int>(menu, 0x210);
        if (state == 2 && now < current.expires) {
            const bool copy = GetActiveWindow() && GetForegroundWindow() == GetActiveWindow() &&
                              (GetAsyncKeyState(VK_CONTROL) & GetAsyncKeyState('C') & 0x8000);
            if (copy && !current.copying) copyReport();
            current.copying = copy;
            return;
        }
        const bool allow = state == 3 && now < current.expires && waiting &&
                           current.choice >= 0 && !(at<unsigned>(menu, 0x258) & 0x100) &&
                           at<int>(menu, 0x3c) == current.choice && at<uint64_t>(menu, 0x28) == 2;
        api.close(menu, false, "");
        finish(allow ? 1 : 0);
        return;
    }
    if (now >= current.expires) { finish(0); return; }
    if (!mgr || menu || pending.page || findMenu(mgr)) return;
    menu = api.create(mgr, id, at<int>(mgr, 0x48), 1, 0, 42, 1, 0.f, 0, 5);
    if (!menu) return;
    ScriptHandler handlers[5]{};
    int row = 0;
    auto add = [&](const char* text) {
        api.add(menu, row, &handlers[row], 0, text, "", nullptr);
        ++row;
    };
    add(current.title.c_str());
    // Package labels are untrusted. Keep them out of native markup and bound the visible summary.
    size_t pos = 0;
    while (row < 4 && pos < current.report.size()) {
        auto end = current.report.find('\n', pos);
        auto& line = current.lines[row - 1];
        line = current.report.substr(pos, end - pos);
        for (char& c : line) if (c == '<' || c == '>' || static_cast<unsigned char>(c) < 32) c = ' ';
        if (line.size() > 56) {
            size_t n = 53;
            while ((line[n] & 0xc0) == 0x80) --n;
            line.resize(n);
            line += "...";
        }
        if (!line.empty()) add(line.c_str());
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    current.choice = row;
    add(current.accept.c_str());
    auto& flags = at<unsigned>(menu, 0x258);
    flags = (flags | 1u) & ~16u;
    current.menu = menu;
    api.open(menu, -1, -1, "");
    changed.notify_all();
}
}
