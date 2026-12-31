#pragma once
#include <atomic>

// Optional channel owned by the manager. The UI drains wheel deltas on its own thread.
struct TitleWheelV1 {
    mutable std::atomic<bool> enabled{};
    mutable std::atomic<int> delta{};
};
// Private manager / UI Core bridge. No mutable ModEntry pointers cross the DLL boundary.
struct TitleModsV1 {
    using Emit = void (*)(void*, const char*, const char*, const char*, bool, bool, bool);
    bool (*list)(int, Emit, void*);
    void (*toggle)(const char*);
};

// On the dependency tab, Emit carries owner ID, is_core and issue in the ID, on and failed fields.
struct TitleModsV2 {
    using Lookup = const char* (*)(const char*);
    void (*list)(int tab, int language, Lookup, TitleModsV1::Emit, void*);
    void (*toggle)(const char*);
};
