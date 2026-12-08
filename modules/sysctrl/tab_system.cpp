// SPDX-License-Identifier: MIT
#include "sysctrl_state.hpp"

namespace sysctrl {

namespace {

constexpr uint32_t kLfsAttach    = 1u << 0;
constexpr uint32_t kLfsLibinject = 1u << 1;
constexpr uint32_t kLfsDropin    = 1u << 2;

void runPluginBtn(const LibInjectApi* api, const char* name, uint32_t action, const char* verb) {
    if (api->ctrl.plugin_action && api->ctrl.plugin_action(name, action)) {
        snprintf(g.svc_status, sizeof(g.svc_status), "%s %s: OK", verb, name);
    } else {
        snprintf(g.svc_status, sizeof(g.svc_status), "%s %s: failed", verb, name);
    }
}

void drawPluginRow(const LibInjectApi* api, const char* label, const char* name,
                   const char* b_start, const char* b_stop, const char* b_restart) {
    api->ui.text("%s", label);
    api->ui.same_line(145.0f, 8.0f);
    if (api->ui.small_button(b_start))
        runPluginBtn(api, name, OUNCE_PLUGIN_START, "Start");
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button(b_stop))
        runPluginBtn(api, name, OUNCE_PLUGIN_STOP, "Stop");
    api->ui.same_line(0.0f, 6.0f);
    if (api->ui.small_button(b_restart))
        runPluginBtn(api, name, OUNCE_PLUGIN_RESTART, "Restart");
}

void drawPowerButton(const LibInjectApi* api, const char* label, int action_id) {
    if (g.power_confirm_action == action_id) {
        char confirm_lbl[48];
        snprintf(confirm_lbl, sizeof(confirm_lbl), "Confirm %s?", label);
        if (api->ui.small_button(confirm_lbl)) {
            g.power_confirm_action = -1;
            if (api->ctrl.power_action && api->ctrl.power_action(static_cast<uint32_t>(action_id))) {
                snprintf(g.svc_status, sizeof(g.svc_status), "Power action '%s' sent", label);
            } else {
                snprintf(g.svc_status, sizeof(g.svc_status), "Power action '%s' failed", label);
            }
        }
        api->ui.same_line(0.0f, 6.0f);
        if (api->ui.small_button("Cancel##pwr")) {
            g.power_confirm_action = -1;
        }
    } else {
        if (api->ui.small_button(label)) {
            g.power_confirm_action = action_id;
        }
    }
}

} // namespace

void drawSystemTab(const LibInjectApi* api) {
    // --- Display Brightness (lbl) ---
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "Display Brightness (lbl)");
    api->ui.separator();

    if (!g.brightness_loaded) {
        float val = 0.5f;
        if (api->ctrl.get_brightness && api->ctrl.get_brightness(&val)) {
            g.brightness = val;
        }
        g.brightness_loaded = true;
    }

    int pct = static_cast<int>(g.brightness * 100.0f + 0.5f);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (api->ui.slider_int("Brightness %", &pct, 0, 100)) {
        g.brightness = static_cast<float>(pct) / 100.0f;
        if (api->ctrl.set_brightness && api->ctrl.set_brightness(g.brightness)) {
            snprintf(g.svc_status, sizeof(g.svc_status), "Brightness set to %d%%", pct);
        } else {
            scCopy(g.svc_status, sizeof(g.svc_status), "Brightness update failed");
        }
    }

    // --- HEN Plugins ---
    api->ui.spacing();
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "kaiHEN Plugins");
    api->ui.separator();
    drawPluginRow(api, "FTP (ftpd)",    "ftpd",             "Start##ftp", "Stop##ftp", "Restart##ftp");
    drawPluginRow(api, "nupvfs",        "nupvfs",           "Start##nup", "Stop##nup", "Restart##nup");
    drawPluginRow(api, "libinject-plg", "libinject-plugin", "Start##li",  "Stop##li",  "Restart##li");

    // --- kaiHEN LayeredFS [modules] ---
    api->ui.spacing();
    api->ui.text_colored(0.55f, 0.85f, 1.0f, 1.0f, "kaiHEN LayeredFS (kaihen.ini)");
    api->ui.separator();

    if (!g.lfs_loaded) {
        uint32_t mask = 0;
        if (api->ctrl.get_layeredfs_modules && api->ctrl.get_layeredfs_modules(&mask)) {
            g.lfs_mask = mask;
        }
        g.lfs_loaded = true;
    }

    bool b_attach    = (g.lfs_mask & kLfsAttach) != 0;
    bool b_libinject = (g.lfs_mask & kLfsLibinject) != 0;
    bool b_dropin    = (g.lfs_mask & kLfsDropin) != 0;
    bool changed = false;

    if (api->ui.checkbox("attach", &b_attach)) changed = true;
    api->ui.same_line(120.0f, 8.0f);
    if (api->ui.checkbox("libinject", &b_libinject)) changed = true;
    api->ui.same_line(250.0f, 8.0f);
    if (api->ui.checkbox("dropin", &b_dropin)) changed = true;

    if (changed) {
        uint32_t nm = 0;
        if (b_attach)    nm |= kLfsAttach;
        if (b_libinject) nm |= kLfsLibinject;
        if (b_dropin)    nm |= kLfsDropin;
        g.lfs_mask = nm;
        if (api->ctrl.set_layeredfs_modules && api->ctrl.set_layeredfs_modules(nm)) {
            scCopy(g.svc_status, sizeof(g.svc_status), "Saved kaihen.ini [modules]");
        } else {
            scCopy(g.svc_status, sizeof(g.svc_status), "Failed to save kaihen.ini");
        }
    }

    // --- Power Control (spsm, 2-step confirmation) ---
    api->ui.spacing();
    api->ui.text_colored(1.0f, 0.65f, 0.35f, 1.0f, "Power (spsm - 2-step confirm)");
    api->ui.separator();

    drawPowerButton(api, "Sleep",    OUNCE_POWER_SLEEP);
    api->ui.same_line(0.0f, 8.0f);
    drawPowerButton(api, "Reboot",   OUNCE_POWER_REBOOT);
    api->ui.same_line(0.0f, 8.0f);
    drawPowerButton(api, "Shutdown", OUNCE_POWER_SHUTDOWN);

    if (g.svc_status[0]) {
        api->ui.spacing();
        api->ui.text_disabled("%s", g.svc_status);
    }
}

} // namespace sysctrl
