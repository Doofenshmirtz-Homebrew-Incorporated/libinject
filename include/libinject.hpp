// SPDX-License-Identifier: MIT
// libinject.hpp — Single-header C++ convenience wrapper for the libinject C ABI.
//
// Inspired by libtesla's header-only ergonomics, backed by the stable C ABI in
// libinject.h so modules work across compiler/ImGui versions with zero plugin
// boilerplate.
//
// Quick example (exlaunch subsdk or compiled-in module):
//
//   #include "libinject.hpp"
//
//   class MyMod : public libinject::Module {
//       libinject::ConfigVar<bool>  god_mode_{"my_mod", "god_mode", false};
//       libinject::ConfigVar<float> speed_{"my_mod", "speed", 1.0f};
//   public:
//       void onInit(const LibInjectApi* api) override {
//           api->sys.log("my_mod", "initialized");
//       }
//       void onDrawMenu(const LibInjectApi* api) override {
//           god_mode_.checkbox(api, "God Mode");
//           speed_.slider(api, "Move Speed", 0.5f, 3.0f, "%.2fx");
//       }
//   };
//   LIBINJECT_DEFINE_MODULE(MyMod, "my_mod", "My Mod", "1.0", "Author",
//                           OUNCE_ENTRY_HAS_MENU, 50)
#pragma once

#include "libinject.h"

#include <cstdint>
#include <cstring>

namespace libinject {

/// Persisted typed configuration variable backed by api->cfg (works standalone
/// in-memory and auto-persists to sdmc:/kaihen/overlay/config/<mod_id>.ini
/// when the helper plugin is present).
template <typename T>
class ConfigVar;

template <>
class ConfigVar<bool> {
public:
    constexpr ConfigVar(const char* mod_id, const char* key, bool def)
        : mod_id_(mod_id), key_(key), default_(def), value_(def), loaded_(false) {}

    bool get(const LibInjectApi* api) {
        if (!loaded_ && api) {
            bool out = default_;
            api->cfg.get_bool(mod_id_, key_, default_, &out);
            value_ = out;
            loaded_ = true;
        }
        return value_;
    }

    void set(const LibInjectApi* api, bool v) {
        value_ = v;
        loaded_ = true;
        if (api) api->cfg.set_bool(mod_id_, key_, v);
    }

    bool checkbox(const LibInjectApi* api, const char* label) {
        bool v = get(api);
        if (api && api->ui.checkbox(label, &v)) {
            set(api, v);
            return true;
        }
        return false;
    }

private:
    const char* mod_id_;
    const char* key_;
    bool        default_;
    bool        value_;
    bool        loaded_;
};

template <>
class ConfigVar<int32_t> {
public:
    constexpr ConfigVar(const char* mod_id, const char* key, int32_t def)
        : mod_id_(mod_id), key_(key), default_(def), value_(def), loaded_(false) {}

    int32_t get(const LibInjectApi* api) {
        if (!loaded_ && api) {
            int32_t out = default_;
            api->cfg.get_int(mod_id_, key_, default_, &out);
            value_ = out;
            loaded_ = true;
        }
        return value_;
    }

    void set(const LibInjectApi* api, int32_t v) {
        value_ = v;
        loaded_ = true;
        if (api) api->cfg.set_int(mod_id_, key_, v);
    }

    bool slider(const LibInjectApi* api, const char* label,
                int32_t min_v, int32_t max_v) {
        int v = static_cast<int>(get(api));
        if (api && api->ui.slider_int(label, &v, static_cast<int>(min_v), static_cast<int>(max_v))) {
            set(api, static_cast<int32_t>(v));
            return true;
        }
        return false;
    }

    bool combo(const LibInjectApi* api, const char* label,
               const char* const* items, int items_count) {
        int v = static_cast<int>(get(api));
        if (api && api->ui.combo(label, &v, items, items_count)) {
            set(api, static_cast<int32_t>(v));
            return true;
        }
        return false;
    }

private:
    const char* mod_id_;
    const char* key_;
    int32_t     default_;
    int32_t     value_;
    bool        loaded_;
};

template <>
class ConfigVar<float> {
public:
    constexpr ConfigVar(const char* mod_id, const char* key, float def)
        : mod_id_(mod_id), key_(key), default_(def), value_(def), loaded_(false) {}

    float get(const LibInjectApi* api) {
        if (!loaded_ && api) {
            float out = default_;
            api->cfg.get_float(mod_id_, key_, default_, &out);
            value_ = out;
            loaded_ = true;
        }
        return value_;
    }

    void set(const LibInjectApi* api, float v) {
        value_ = v;
        loaded_ = true;
        if (api) api->cfg.set_float(mod_id_, key_, v);
    }

    bool slider(const LibInjectApi* api, const char* label,
                float min_v, float max_v, const char* fmt = "%.2f") {
        float v = get(api);
        if (api && api->ui.slider_float(label, &v, min_v, max_v, fmt)) {
            set(api, v);
            return true;
        }
        return false;
    }

private:
    const char* mod_id_;
    const char* key_;
    float       default_;
    float       value_;
    bool        loaded_;
};

/// Thin ergonomic helper for drawing always-on corner HUD panels in onDrawHud().
class HudCanvas {
public:
    static constexpr uint32_t kBgDark = 0x020202u;
    static constexpr uint32_t kWhite  = 0xFFFFFFu;
    static constexpr uint32_t kGreen  = 0x2E9762u;
    static constexpr uint32_t kBlue   = 0x2E97CBu;
    static constexpr uint32_t kYellow = 0xF5D042u;
    static constexpr uint32_t kRed    = 0xEB5B5Bu;

    explicit HudCanvas(const LibInjectApi* api) : api_(api) {}

    bool begin(int w, int h, LibInjectHudCorner corner = OUNCE_HUD_TOP_LEFT,
               uint32_t bg_rgb = kBgDark) const {
        return api_ && api_->hud.begin_panel(w, h, corner, bg_rgb);
    }

    void rect(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha = 255) const {
        if (api_) api_->hud.fill_rect(x, y, w, h, rgb, alpha);
    }

    void line(int x0, int y0, int x1, int y1, uint32_t rgb, int thickness = 1) const {
        if (api_) api_->hud.draw_line(x0, y0, x1, y1, rgb, thickness);
    }

    void text(int x, int y, const char* str, uint32_t rgb = kWhite,
              bool small_font = false) const {
        if (api_) api_->hud.draw_text(x, y, str, rgb, small_font);
    }

    void textRight(int right_x, int y, const char* str, uint32_t rgb = kWhite,
                   bool small_font = false) const {
        if (api_) api_->hud.draw_text_right(right_x, y, str, rgb, small_font);
    }

    int measure(const char* str, bool small_font = false) const {
        return api_ ? api_->hud.measure_text(str, small_font) : 0;
    }

    void graph(int x, int y, int w, int h, const float* samples, int count,
               float min_v, float max_v, uint32_t bg_rgb = 0x181818u,
               uint32_t line_rgb = 0x00FF00u) const {
        if (api_) api_->hud.draw_graph(x, y, w, h, samples, count, min_v, max_v, bg_rgb, line_rgb);
    }

private:
    const LibInjectApi* api_;
};

/// Base class for C++ libinject modules (Tesla/CET style).
class Module {
public:
    virtual ~Module() = default;
    virtual void onInit(const LibInjectApi*) {}
    virtual void onShutdown(const LibInjectApi*) {}
    virtual void onOverlayOpen(const LibInjectApi*) {}
    virtual void onOverlayClose(const LibInjectApi*) {}
    virtual void onUpdate(const LibInjectApi*, float) {}
    virtual void onDrawMenu(const LibInjectApi*) {}
    virtual void onDrawHud(const LibInjectApi*, const HudCanvas&) {}
    virtual void onDrawWindow(const LibInjectApi*) {}
};

namespace detail {

inline void thunkInit(const LibInjectApi* api, void* ud) {
    static_cast<Module*>(ud)->onInit(api);
}
inline void thunkShutdown(const LibInjectApi* api, void* ud) {
    static_cast<Module*>(ud)->onShutdown(api);
}
inline void thunkOpen(const LibInjectApi* api, void* ud) {
    static_cast<Module*>(ud)->onOverlayOpen(api);
}
inline void thunkClose(const LibInjectApi* api, void* ud) {
    static_cast<Module*>(ud)->onOverlayClose(api);
}
inline void thunkUpdate(const LibInjectApi* api, float dt, void* ud) {
    static_cast<Module*>(ud)->onUpdate(api, dt);
}
inline void thunkDrawMenu(const LibInjectApi* api, void* ud) {
    static_cast<Module*>(ud)->onDrawMenu(api);
}
inline void thunkDrawHud(const LibInjectApi* api, void* ud) {
    HudCanvas canvas(api);
    static_cast<Module*>(ud)->onDrawHud(api, canvas);
}
inline void thunkDrawWindow(const LibInjectApi* api, void* ud) {
    static_cast<Module*>(ud)->onDrawWindow(api);
}

inline int32_t registerModuleInstance(const LibInjectApi* api, Module* instance,
                                      const char* id, const char* title,
                                      const char* version, const char* author,
                                      uint32_t flags, int32_t sort_order) {
    if (!api || !instance) return -1;
    LibInjectModuleDesc d{};
    d.struct_size      = sizeof(d);
    d.id               = id;
    d.title            = title;
    d.version          = version;
    d.author           = author;
    d.flags            = flags;
    d.sort_order       = sort_order;
    d.user_data        = instance;
    d.on_init          = thunkInit;
    d.on_shutdown      = thunkShutdown;
    d.on_overlay_open  = thunkOpen;
    d.on_overlay_close = thunkClose;
    d.on_update        = thunkUpdate;
    d.on_draw_entry    = (flags & OUNCE_ENTRY_HAS_MENU) ? thunkDrawMenu : nullptr;
    d.on_draw_hud      = (flags & OUNCE_ENTRY_HAS_HUD) ? thunkDrawHud : nullptr;
    d.on_draw_window   = (flags & OUNCE_ENTRY_DETACHED_WINDOW) ? thunkDrawWindow : nullptr;
    return api->register_entry(&d);
}

} // namespace detail
} // namespace libinject

/// Registers a static instance of @p ModuleClass automatically via rtld
/// constructor when loaded as an exlaunch subsdk (or linked into subsdk9).
#define LIBINJECT_DEFINE_MODULE(ModuleClass, mod_id, mod_title, mod_ver, mod_author, mod_flags, mod_order) \
    __attribute__((constructor)) static void _libinject_auto_reg_##ModuleClass() {                         \
        static ModuleClass s_instance;                                                                     \
        const LibInjectApi* api = libinjectGetApi(LIBINJECT_ABI_VERSION);                                  \
        if (api) {                                                                                         \
            ::libinject::detail::registerModuleInstance(                                                   \
                api, &s_instance, (mod_id), (mod_title), (mod_ver), (mod_author),                          \
                static_cast<uint32_t>(mod_flags), static_cast<int32_t>(mod_order));                        \
        }                                                                                                  \
    }
