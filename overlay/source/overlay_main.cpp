// SPDX-License-Identifier: MIT
// Switch 2 MangoHud drako3d (GA10F) overlay & manager NRO.
#include "../../common/mangohud_ipc.h"
#include "../../core/include/mangohud_config.hpp"
#include "../../core/include/mangohud_hud.hpp"
#include "../../core/include/mangohud_stats.hpp"
#include "drako_imgui.hpp"
#include "game_picker.hpp"
#include "telemetry.hpp"

#include "imgui.h"
#include <kaihen.h>
#include <kaihen/plugin_settings.h>
#include <switch.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
    extern const uint8_t g_embedded_vsh_dksh[];
    extern const uint8_t g_embedded_vsh_dksh_end[];
    extern const uint8_t g_embedded_fsh_dksh[];
    extern const uint8_t g_embedded_fsh_dksh_end[];
}

namespace {

constexpr uint32_t kWidth  = 1280;
constexpr uint32_t kHeight = 720;
constexpr const char* kPluginCfgPath = "sdmc:/kaihen/mangohud-plugin.cfg";

void traceStep(const char* step) {
    std::FILE* f = std::fopen("sdmc:/kaihen/logs/mangohud-overlay.log", "a");
    if (f) {
        std::fputs(step, f);
        std::fputc('\n', f);
        std::fclose(f);
    }
}

bool connectPlugin(Service* out_plugin) {
    Service ro{};
    if (R_FAILED(kaihenGetRoSession(&ro)))
        return false;
    Service hen{};
    Result rc = kaihenOpenHomebrewSession(&ro, &hen);
    if (R_FAILED(rc))
        return false;

    HenPluginName name{};
    std::memcpy(name.name, "mangohud", 8);
    rc = henOpenPlugin(&hen, &name, out_plugin);
    serviceClose(&hen);
    return R_SUCCEEDED(rc);
}

struct PluginPanelState {
    static constexpr int kMaxSettings = 8;
    KaihenPluginSetting items[kMaxSettings] = {
        { "enabled",    "Enable MangoHud",           KaihenPluginSetting_Bool, 1, 0, 1, 1, {0, 0, 0} },
        { "telemetry",  "Hardware Telemetry",        KaihenPluginSetting_Bool, 1, 0, 1, 1, {0, 0, 0} },
        { "logging",    "Write Plugin Log",          KaihenPluginSetting_Bool, 1, 0, 1, 1, {0, 0, 0} },
        { "vi_overlay", "VI Overlay (Experimental)", KaihenPluginSetting_Bool, 0, 0, 1, 1, {0, 0, 0} },
    };
    int count = 4;
    int plugin_count = 4;
    int selected = 0;
    bool live = false;
    bool has_lfs = false;
    uint32_t lfs_mask = 0;
    char status[128] = {};

    void loadFromFile() {
        std::FILE* f = std::fopen(kPluginCfgPath, "r");
        if (!f) return;
        char line[128];
        while (std::fgets(line, sizeof(line), f)) {
            char* eq = std::strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            const u8 val = static_cast<u8>(std::strtoul(eq + 1, nullptr, 10) ? 1 : 0);
            for (int i = 0; i < count; ++i) {
                if (std::strcmp(line, items[i].key) == 0)
                    items[i].value = val;
            }
        }
        std::fclose(f);
    }

    void saveToFile() const {
        std::FILE* f = std::fopen(kPluginCfgPath, "w");
        if (!f) return;
        for (int i = 0; i < count; ++i)
            std::fprintf(f, "%s=%u\n", items[i].key, static_cast<unsigned>(items[i].value));
        std::fclose(f);
    }

    void load(Service* plugin, bool has_plugin) {
        live = false;
        if (has_plugin) {
            KaihenPluginSettingsInfo info{};
            if (R_SUCCEEDED(kaihenPluginSettingsGetInfo(plugin, &info)) &&
                info.magic == KAIHEN_PLUGIN_SETTINGS_MAGIC && info.count > 0) {
                int n = static_cast<int>(info.count);
                if (n > kMaxSettings) n = kMaxSettings;
                int got = 0;
                for (int i = 0; i < n; ++i) {
                    KaihenPluginSetting s{};
                    if (R_SUCCEEDED(kaihenPluginSettingsGetSetting(plugin, static_cast<u32>(i), &s)))
                        items[got++] = s;
                }
                if (got > 0) {
                    plugin_count = got;
                    count = got;
                    live = true;
                    uint32_t mask = 0;
                    if (R_SUCCEEDED(serviceDispatchOut(plugin, MangoHudCmd_LayeredFsGetModules, mask)) &&
                        count + 3 <= kMaxSettings) {
                        has_lfs = true;
                        lfs_mask = mask;
                        items[count++] = { "_lfs_libinject", "LFS Auto-Inject libinject", KaihenPluginSetting_Bool,
                                           static_cast<u8>((mask & MANGOHUD_LFS_MOD_LIBINJECT) ? 1 : 0), 0, 1, 1, {0, 0, 0} };
                        items[count++] = { "_lfs_dropin",    "LFS /kaihen/modules/*.nso", KaihenPluginSetting_Bool,
                                           static_cast<u8>((mask & MANGOHUD_LFS_MOD_DROPIN) ? 1 : 0), 0, 1, 1, {0, 0, 0} };
                        items[count++] = { "_lfs_attach",    "LFS kaiHEN attach (NS2)",   KaihenPluginSetting_Bool,
                                           static_cast<u8>((mask & MANGOHUD_LFS_MOD_ATTACH) ? 1 : 0), 0, 1, 1, {0, 0, 0} };
                    }
                    std::snprintf(status, sizeof(status), "Connected to mangohud.nso (live)");
                    return;
                }
            }
        }
        loadFromFile();
        std::snprintf(status, sizeof(status), "Offline mode (edits %s)", kPluginCfgPath);
    }

    void toggleIndex(int idx, Service* plugin, bool has_plugin) {
        if (idx < 0 || idx >= count) return;
        const u8 next_val = items[idx].value ? 0 : 1;
        if (has_plugin && live && has_lfs && idx >= plugin_count) {
            uint32_t bit = 0;
            if (std::strcmp(items[idx].key, "_lfs_libinject") == 0) bit = MANGOHUD_LFS_MOD_LIBINJECT;
            else if (std::strcmp(items[idx].key, "_lfs_dropin") == 0) bit = MANGOHUD_LFS_MOD_DROPIN;
            else if (std::strcmp(items[idx].key, "_lfs_attach") == 0) bit = MANGOHUD_LFS_MOD_ATTACH;
            const uint32_t next_mask = next_val ? (lfs_mask | bit) : (lfs_mask & ~bit);
            const Result rc = serviceDispatchIn(plugin, MangoHudCmd_LayeredFsSetModules, next_mask);
            if (R_SUCCEEDED(rc)) {
                lfs_mask = next_mask;
                items[idx].value = next_val;
                std::snprintf(status, sizeof(status), "%s -> %s (kaihen.ini)",
                              items[idx].label, next_val ? "ON" : "OFF");
            } else {
                std::snprintf(status, sizeof(status), "kaihen.ini save failed (0x%x)", rc);
            }
            return;
        }
        if (has_plugin && live) {
            KaihenPluginSettingRequest req{};
            std::strncpy(req.key, items[idx].key, sizeof(req.key) - 1);
            req.value = next_val;
            const Result rc = kaihenPluginSettingsSetSetting(plugin, &req);
            if (R_SUCCEEDED(rc)) {
                items[idx].value = next_val;
                std::snprintf(status, sizeof(status), "%s -> %s (saved)",
                              items[idx].label, next_val ? "ON" : "OFF");
            } else {
                std::snprintf(status, sizeof(status), "Set %s failed (0x%x)",
                              items[idx].key, rc);
            }
        } else {
            items[idx].value = next_val;
            saveToFile();
            std::snprintf(status, sizeof(status), "%s -> %s (saved to cfg)",
                          items[idx].label, next_val ? "ON" : "OFF");
        }
    }

    void moveSelection(int delta) {
        if (count <= 0) return;
        selected += delta;
        if (selected < 0) selected = count - 1;
        if (selected >= count) selected = 0;
    }

    void renderUi(bool focused, float screen_w, float screen_h) const {
        const float w = 440.0f;
        const float h = has_lfs ? 280.0f : 220.0f;
        ImGui::SetNextWindowPos(ImVec2(screen_w - w - 24.0f, screen_h - h - 24.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(focused ? 0.90f : 0.72f);

        const char* title = focused
            ? "Plugin Settings [ACTIVE] (Left/Right: Switch, A: Toggle, X: Quick On/Off)"
            : "Plugin Settings (Left/Right: Focus, X: Quick On/Off)";
        ImGui::Begin(title, nullptr,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
        ImGui::TextColored(live ? ImVec4(0.35f, 0.95f, 0.45f, 1.0f) : ImVec4(0.95f, 0.80f, 0.30f, 1.0f),
                           "%s", status);
        ImGui::Separator();

        for (int i = 0; i < count; ++i) {
            const bool is_sel = focused && (i == selected);
            if (is_sel)
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.35f, 0.95f, 0.95f, 1.0f));
            ImGui::Text("%s %-26s [%s]",
                        is_sel ? ">" : " ",
                        items[i].label,
                        items[i].value ? "ON " : "OFF");
            if (is_sel)
                ImGui::PopStyleColor();
        }
        ImGui::End();
    }
};

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    mkdir("sdmc:/kaihen", 0777);
    mkdir("sdmc:/kaihen/logs", 0777);
    traceStep("1:main_start");

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    traceStep("2:pad_ok");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    traceStep("3:imgui_ok");

    mangohud::DrakoImguiRenderer renderer;
    const bool gfx_ok = renderer.initialize(
        nwindowGetDefault(), kWidth, kHeight,
        g_embedded_vsh_dksh, static_cast<uint32_t>(g_embedded_vsh_dksh_end - g_embedded_vsh_dksh),
        g_embedded_fsh_dksh, static_cast<uint32_t>(g_embedded_fsh_dksh_end - g_embedded_fsh_dksh));
    traceStep(gfx_ok ? "4:drako_ok" : "4:drako_fail");

    mangohud::HudState hud{};
    mangohud::applyPreset(hud.config, 3);
    mangohud::loadConfigFile(hud.config, "sdmc:/kaihen/mangohud.conf");
    hud.last_frame.api    = MangoHudApi_Drako3d;
    hud.last_frame.width  = kWidth;
    hud.last_frame.height = kHeight;

    Service plugin{};
    const bool has_plugin = connectPlugin(&plugin);
    traceStep(has_plugin ? "5:plugin_ok" : "5:plugin_none");

    PluginPanelState plugin_panel;
    plugin_panel.load(&plugin, has_plugin);

    mangohud::TelemetrySampler local_tel;
    if (!has_plugin)
        local_tel.initialize();
    traceStep("6:telemetry_ok");

    mangohud::GamePicker picker;
    picker.refresh();
    traceStep("7:picker_ok");

    bool focus_plugin_panel = false;
    uint64_t prev_ticks = armGetSystemTick();
    const uint64_t freq = armGetSystemTickFreq();
    uint32_t frame_num = 0;

    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 kDown = padGetButtonsDown(&pad);
        const u64 kHeld = padGetButtons(&pad);

        if (kDown & HidNpadButton_Plus)
            break;

        // L + R + DPad-Up cycles MangoHud presets (0..4)
        if ((kHeld & HidNpadButton_L) && (kHeld & HidNpadButton_R) && (kDown & HidNpadButton_Up)) {
            mangohud::applyPreset(hud.config, static_cast<uint8_t>((hud.config.preset + 1u) % 5u));
        } else {
            if (kDown & (HidNpadButton_Left | HidNpadButton_Right | HidNpadButton_ZL))
                focus_plugin_panel = !focus_plugin_panel;
            if (kDown & HidNpadButton_X)
                plugin_panel.toggleIndex(0, &plugin, has_plugin);

            if (focus_plugin_panel) {
                if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp))
                    plugin_panel.moveSelection(-1);
                if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown))
                    plugin_panel.moveSelection(+1);
                if (kDown & HidNpadButton_A)
                    plugin_panel.toggleIndex(plugin_panel.selected, &plugin, has_plugin);
            } else {
                if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp))
                    picker.moveSelection(-1);
                if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown))
                    picker.moveSelection(+1);
                if (kDown & HidNpadButton_A)
                    picker.toggle(picker.selected());
                if (kDown & HidNpadButton_Y)
                    picker.refresh();
            }
        }

        const uint64_t now = armGetSystemTick();
        const uint32_t dt_us = static_cast<uint32_t>(((now - prev_ticks) * 1000000ULL) / (freq ? freq : 19200000ULL));
        prev_ticks = now;
        hud.tracker.pushFrametimeUs(dt_us);
        hud.has_frame = true;

        if ((frame_num++ % 30u) == 0u) {
            if (has_plugin) {
                serviceDispatchOut(&plugin, MangoHudCmd_GetTelemetry, hud.telemetry);
            } else {
                local_tel.sample(hud.telemetry);
            }
            u64 used = 0, total = 0;
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            hud.last_frame.mem_used_bytes  = used;
            hud.last_frame.mem_total_bytes = total;
        }

        if (gfx_ok) {
            int slot = -1;
            if (renderer.beginFrame(&slot)) {
                io.DeltaTime = dt_us > 0 ? static_cast<float>(dt_us) * 1e-6f : (1.0f / 60.0f);
                ImGui::NewFrame();
                mangohud::renderHud(hud, static_cast<float>(kWidth), static_cast<float>(kHeight));
                picker.renderUi(static_cast<float>(kWidth), static_cast<float>(kHeight));
                plugin_panel.renderUi(focus_plugin_panel, static_cast<float>(kWidth), static_cast<float>(kHeight));
                ImGui::Render();
                renderer.renderAndPresent(slot, ImGui::GetDrawData());
            }
        } else {
            svcSleepThread(16666667LL);
        }
    }

    if (has_plugin)
        serviceClose(&plugin);
    else
        local_tel.shutdown();

    renderer.shutdown();
    ImGui::DestroyContext();
    return 0;
}
