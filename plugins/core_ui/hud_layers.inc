// A snapshot keeps metadata alive, never the caller's user_data. Acquire a
// callback lease just before dispatch. Removal cancels queued work and waits
// only for the affected layer, without holding the registry lock on callbacks.
struct HudLayerEntry {
    uint32_t id;
    std::string owner;
    int32_t z;
    YsXUi_HudRender_Fn render;
    void* user;
    bool active = true;
    DWORD running = 0;
};
using HudLayer = std::shared_ptr<HudLayerEntry>;
std::mutex g_frame_lock, g_hud_lock;
std::condition_variable g_hud_idle;
std::vector<HudLayer> g_hud_layers;
std::atomic<DWORD> g_present_tid{0};
std::atomic<bool> g_stopping{false};
uint32_t g_next_layer_id = 1;

std::vector<HudLayer> HudSnapshot() {
    std::lock_guard<std::mutex> lock(g_hud_lock);
    return g_hud_layers;
}

void DispatchHudLayer(const HudLayer& layer, const YsXUiRenderContext* ctx) {
    {
        std::lock_guard<std::mutex> lock(g_hud_lock);
        if (!layer->active || layer->running || g_stopping) return;
        layer->running = GetCurrentThreadId();
    }
    bool failed = false;
    try { layer->render(ctx, layer->user); }
    catch (...) { failed = true; }
    {
        std::lock_guard<std::mutex> lock(g_hud_lock);
        if (failed) layer->active = false;
        layer->running = 0;
    }
    g_hud_idle.notify_all();
    if (failed) LogWarn("HUD_CALLBACK_EXCEPTION", layer->owner.c_str());
}

uint32_t Svc_RegisterHudLayer(const YsXUiHudLayerDesc* d) {
    if (!d || d->struct_size < sizeof(*d) || !d->on_render || !d->mod_id || !*d->mod_id) return 0;
    try {
        std::lock_guard<std::mutex> lock(g_hud_lock);
        if (g_stopping || !g_next_layer_id) return 0;
        const auto id = g_next_layer_id++;
        auto layer = std::make_shared<HudLayerEntry>(HudLayerEntry{id,d->mod_id,d->z_order,d->on_render,d->user_data});
        auto pos = std::upper_bound(g_hud_layers.begin(), g_hud_layers.end(), layer,
            [](const HudLayer& a, const HudLayer& b) {
                return a->z != b->z ? a->z < b->z : _stricmp(a->owner.c_str(), b->owner.c_str()) < 0;
            });
        g_hud_layers.insert(pos, std::move(layer));
        return id;
    } catch (...) { return 0; }
}

int RemoveHudLayers(uint32_t id, const char* owner) {
    std::unique_lock<std::mutex> lock(g_hud_lock);
    const auto thread = GetCurrentThreadId();
    const auto before = g_hud_layers.size();
    HudLayer running;
    // Rendering is serialized by g_frame_lock, so at most one layer is running.
    g_hud_layers.erase(std::remove_if(g_hud_layers.begin(), g_hud_layers.end(),
        [&](const HudLayer& layer) {
            if (owner ? _stricmp(owner, layer->owner.c_str()) != 0 : layer->id != id) return false;
            layer->active = false;
            if (layer->running && layer->running != thread) running = layer;
            return true;
        }), g_hud_layers.end());
    const bool removed = before != g_hud_layers.size();
    if (running) g_hud_idle.wait(lock, [&]{ return !running->running; });
    return removed;
}
int Svc_UnregisterHudLayer(uint32_t id) {
    return id && RemoveHudLayers(id, nullptr);
}
void Svc_UnregisterHudLayersByMod(const char* owner) {
    if (owner && *owner) RemoveHudLayers(0, owner);
}
