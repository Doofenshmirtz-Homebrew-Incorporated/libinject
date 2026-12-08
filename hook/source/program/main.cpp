// SPDX-License-Identifier: MIT
// libinject (OunceOverlay) exlaunch-ounce subsdk9 host for Switch 2 & Switch 1
// games (NVN1, NVN2, Vulkan).
//
// Hooks NVN bootstrap & proc lookup (immune to Unity/nvnLoadCProcs self-unhooking
// and direct nvnBootstrapLoader("nvnDeviceInitialize") calls), captures HID input
// directly inside the game (so the overlay works with zero kaiHEN plugin), and
// optionally streams telemetry/config to the resident plugin when present.
#include "lib.hpp"
#include "lib/kaihen/code_write.h"
#include "lib/kaihen/libinject_client.h"
#include "builtin_mods.hpp"
#include "nvn_hud.hpp"
#include "overlay_host.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace {

using GenericFn = void (*)();
using BootstrapLoaderFn = GenericFn (*)(const char* name);
using DeviceGetProcAddrFn = GenericFn (*)(const void* device, const char* name);
using QueuePresentTextureFn = void (*)(void* queue, void* window, int texture_index);
using DeviceInitializeFn = uint8_t (*)(void* device, const void* builder);
using WindowBuilderSetDeviceFn = void (*)(void* builder, const void* device);
using WindowBuilderSetTexturesFn = void (*)(void* builder, int num_textures, void* const* textures);
using WindowInitializeFn = uint8_t (*)(void* window, const void* builder);
using QueueBuilderSetDeviceFn = void (*)(void* builder, const void* device);
using QueueInitializeFn = uint8_t (*)(void* queue, const void* builder);

uint64_t readArmTicks() {
    uint64_t ticks = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
    return ticks;
}

uint64_t readArmFreq() {
    uint64_t freq = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    return freq ? freq : 19200000ULL;
}

// State shared across Present hooks.
uint64_t g_last_ticks = 0;
uint64_t g_freq = 19200000ULL;
uint64_t g_program_id = 0;
uint64_t g_mem_used = 0;
uint64_t g_mem_total = 0;
uint32_t g_frame_counter = 0;
uint16_t g_last_width = 0;
uint16_t g_last_height = 0;
bool     g_connected = false;

// Live controller buttons captured directly from nn::hid::GetNpadState(s)
// so the overlay works standalone even when no kaiHEN plugin is running.
std::atomic<uint64_t> g_hid_buttons_accum{0};

DeviceGetProcAddrFn        g_orig_nvn_get_proc = nullptr;
DeviceInitializeFn         g_orig_nvn_dev_init = nullptr;
QueuePresentTextureFn      g_orig_nvn_present  = nullptr;
WindowBuilderSetDeviceFn   g_orig_nvn_win_set_dev = nullptr;
WindowBuilderSetTexturesFn g_orig_nvn_win_set_tex = nullptr;
WindowInitializeFn         g_orig_nvn_win_init = nullptr;
QueueBuilderSetDeviceFn    g_orig_nvn_q_set_dev = nullptr;
QueueInitializeFn          g_orig_nvn_q_init = nullptr;
MangoHudTelemetry          g_telemetry{};

DeviceGetProcAddrFn   g_orig_nvn2_get_proc = nullptr;
QueuePresentTextureFn g_orig_nvn2_present  = nullptr;

using WindowSetPresentIntervalFn = void (*)(void*, int);
WindowSetPresentIntervalFn g_orig_nvn_win_set_interval = nullptr;

std::atomic<uint32_t> g_fps_cap{0};
uint64_t              g_pace_next_tick = 0;

void paceFrameIfNeeded() {
    const uint32_t cap = g_fps_cap.load(std::memory_order_relaxed);
    if (cap == 0 || g_freq == 0) {
        g_pace_next_tick = 0;
        return;
    }
    const uint64_t frame_ticks = g_freq / static_cast<uint64_t>(cap);
    const uint64_t now = readArmTicks();
    if (g_pace_next_tick == 0 || now >= g_pace_next_tick + frame_ticks * 2u) {
        g_pace_next_tick = now + frame_ticks;
        return;
    }
    if (now < g_pace_next_tick) {
        const uint64_t rem_ticks = g_pace_next_tick - now;
        const uint64_t rem_ns = (rem_ticks * 1000000000ULL) / g_freq;
        if (rem_ns > 600000ULL) {
            svcSleepThread(static_cast<s64>(rem_ns - 500000ULL));
        }
        while (readArmTicks() < g_pace_next_tick) {
            asm volatile("yield");
        }
    }
    g_pace_next_tick += frame_ticks;
}

void hookedNvnWindowSetPresentInterval(void* window, int interval) {
    const int eff = mangohud::nvnHudFilterPresentInterval(window, interval);
    if (g_orig_nvn_win_set_interval)
        g_orig_nvn_win_set_interval(window, eff);
}

uint32_t onPresent(MangoHudApi api) {
    const uint64_t now = readArmTicks();
    if (g_last_ticks == 0) {
        g_last_ticks = now;
        g_freq = readArmFreq();
        g_program_id = mangohudClientQueryProgramId();
        mangohudClientQueryMemory(&g_mem_used, &g_mem_total);
        if (mangohudClientConnect() == 0) {
            g_connected = true;
            mangohudClientResetSession();
            mangohudClientGetTelemetry(&g_telemetry);
        }
        return 0;
    }

    const uint64_t delta_ticks = now - g_last_ticks;
    g_last_ticks = now;
    const uint32_t dt_us = static_cast<uint32_t>((delta_ticks * 1000000ULL) / g_freq);

    // Refresh memory + hardware telemetry once every 30 frames (~1 s) to keep Present fast.
    if ((++g_frame_counter % 30u) == 0u) {
        mangohudClientQueryMemory(&g_mem_used, &g_mem_total);
        if (g_connected)
            mangohudClientGetTelemetry(&g_telemetry);
    }

    if (!g_connected && (g_frame_counter % 120u) == 0u) {
        g_connected = (mangohudClientConnect() == 0);
    }

    if (g_connected) {
        MangoHudFrameSample sample{};
        sample.timestamp_ticks = now;
        sample.program_id      = g_program_id;
        sample.mem_used_bytes  = g_mem_used;
        sample.mem_total_bytes = g_mem_total;
        sample.frametime_us    = dt_us;
        sample.width           = g_last_width;
        sample.height          = g_last_height;
        sample.api             = static_cast<uint8_t>(api);
        sample.docked          = 2;
        mangohudClientSubmitFrame(&sample);
    }
    return dt_us;
}

uint8_t hookedNvnDeviceInitialize(void* device, const void* builder) {
    const uint8_t ok = g_orig_nvn_dev_init ? g_orig_nvn_dev_init(device, builder) : 0;
    if (ok && device) {
        mangohud::nvnHudTrackDeviceInit(device);
        if (g_orig_nvn_get_proc)
            mangohud::nvnHudInitProcs(device, g_orig_nvn_get_proc);
    }
    return ok;
}

void hookedNvnWindowBuilderSetDevice(void* builder, const void* device) {
    mangohud::nvnHudTrackWindowBuilderDevice(builder, device);
    if (g_orig_nvn_win_set_dev)
        g_orig_nvn_win_set_dev(builder, device);
}

void hookedNvnWindowBuilderSetTextures(void* builder, int num_textures, void* const* textures) {
    mangohud::nvnHudTrackWindowBuilderTextures(builder, num_textures, textures);
    if (g_orig_nvn_win_set_tex)
        g_orig_nvn_win_set_tex(builder, num_textures, textures);
}

uint8_t hookedNvnWindowInitialize(void* window, const void* builder) {
    const uint8_t ok = g_orig_nvn_win_init ? g_orig_nvn_win_init(window, builder) : 0;
    if (ok)
        mangohud::nvnHudTrackWindowInit(window, builder);
    return ok;
}

void hookedNvnQueueBuilderSetDevice(void* builder, const void* device) {
    mangohud::nvnHudTrackQueueBuilderDevice(builder, device);
    if (g_orig_nvn_q_set_dev)
        g_orig_nvn_q_set_dev(builder, device);
}

uint8_t hookedNvnQueueInitialize(void* queue, const void* builder) {
    const uint8_t ok = g_orig_nvn_q_init ? g_orig_nvn_q_init(queue, builder) : 0;
    if (ok)
        mangohud::nvnHudTrackQueueInit(queue, builder);
    return ok;
}

void hookedNvnQueuePresentTexture(void* queue, void* window, int texture_index) {
    const uint32_t dt_us = onPresent(MangoHudApi_Nvn1);

    // Combine standalone in-game HID capture with optional plugin HID + Switch 2 mouse polling.
    uint64_t buttons = g_hid_buttons_accum.exchange(0, std::memory_order_relaxed);
    MangoHudMouseState mouse{};
    bool has_mouse = false;
    if (g_connected) {
        uint64_t plugin_btns = 0;
        if (mangohudClientGetButtons(&plugin_btns) == 0)
            buttons |= plugin_btns;
        if (mangohud::nvnHudMenuIsOpen() && mangohudClientGetMouse(&mouse) == 0 && mouse.active)
            has_mouse = true;
    }

    mangohud::nvnHudRender(queue, window, texture_index, dt_us, g_telemetry,
                           g_mem_used, g_mem_total, buttons,
                           has_mouse ? &mouse : nullptr,
                           &g_last_width, &g_last_height);
    paceFrameIfNeeded();
    if (g_orig_nvn_present)
        g_orig_nvn_present(queue, window, texture_index);
}

void hookedNvn2QueuePresentTexture(void* queue, void* window, int texture_index) {
    onPresent(MangoHudApi_Nvn2);
    paceFrameIfNeeded();
    if (g_orig_nvn2_present)
        g_orig_nvn2_present(queue, window, texture_index);
}

GenericFn hookedNvnDeviceGetProcAddress(const void* device, const char* name);
GenericFn hookedNvn2DeviceGetProcAddress(const void* device, const char* name);

// Central proc interceptor shared by BOTH nvnBootstrapLoader and
// nvnDeviceGetProcAddress. Crucially intercepts "nvnDeviceGetProcAddress"
// itself so Unity's nvnLoadCProcs(NULL, pfnc) and Pokemon Z-A cannot overwrite
// their global pfnc_nvnDeviceGetProcAddress with the unhooked original!
GenericFn interceptNvnProc(const char* name, GenericFn fn) {
    if (!fn || !name)
        return fn;

    if (std::strcmp(name, "nvnDeviceGetProcAddress") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnDeviceGetProcAddress))
            g_orig_nvn_get_proc = reinterpret_cast<DeviceGetProcAddrFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnDeviceGetProcAddress);
    }
    if (std::strcmp(name, "nvnDeviceInitialize") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnDeviceInitialize))
            g_orig_nvn_dev_init = reinterpret_cast<DeviceInitializeFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnDeviceInitialize);
    }
    if (std::strcmp(name, "nvnWindowBuilderSetDevice") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnWindowBuilderSetDevice))
            g_orig_nvn_win_set_dev = reinterpret_cast<WindowBuilderSetDeviceFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnWindowBuilderSetDevice);
    }
    if (std::strcmp(name, "nvnWindowBuilderSetTextures") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnWindowBuilderSetTextures))
            g_orig_nvn_win_set_tex = reinterpret_cast<WindowBuilderSetTexturesFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnWindowBuilderSetTextures);
    }
    if (std::strcmp(name, "nvnWindowInitialize") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnWindowInitialize))
            g_orig_nvn_win_init = reinterpret_cast<WindowInitializeFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnWindowInitialize);
    }
    if (std::strcmp(name, "nvnWindowSetPresentInterval") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnWindowSetPresentInterval))
            g_orig_nvn_win_set_interval = reinterpret_cast<WindowSetPresentIntervalFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnWindowSetPresentInterval);
    }
    if (std::strcmp(name, "nvnQueueBuilderSetDevice") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnQueueBuilderSetDevice))
            g_orig_nvn_q_set_dev = reinterpret_cast<QueueBuilderSetDeviceFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnQueueBuilderSetDevice);
    }
    if (std::strcmp(name, "nvnQueueInitialize") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnQueueInitialize))
            g_orig_nvn_q_init = reinterpret_cast<QueueInitializeFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnQueueInitialize);
    }
    if (std::strcmp(name, "nvnQueuePresentTexture") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvnQueuePresentTexture))
            g_orig_nvn_present = reinterpret_cast<QueuePresentTextureFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvnQueuePresentTexture);
    }
    if (std::strcmp(name, "nvn2DeviceGetProcAddress") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvn2DeviceGetProcAddress))
            g_orig_nvn2_get_proc = reinterpret_cast<DeviceGetProcAddrFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvn2DeviceGetProcAddress);
    }
    if (std::strcmp(name, "nvn2QueuePresentTexture") == 0) {
        if (fn != reinterpret_cast<GenericFn>(hookedNvn2QueuePresentTexture))
            g_orig_nvn2_present = reinterpret_cast<QueuePresentTextureFn>(fn);
        return reinterpret_cast<GenericFn>(hookedNvn2QueuePresentTexture);
    }
    return fn;
}

GenericFn hookedNvnDeviceGetProcAddress(const void* device, const char* name) {
    if (g_orig_nvn_get_proc)
        mangohud::nvnHudInitProcs(device, g_orig_nvn_get_proc);

    GenericFn fn = g_orig_nvn_get_proc ? g_orig_nvn_get_proc(device, name) : nullptr;
    return interceptNvnProc(name, fn);
}

GenericFn hookedNvn2DeviceGetProcAddress(const void* device, const char* name) {
    GenericFn fn = g_orig_nvn2_get_proc ? g_orig_nvn2_get_proc(device, name) : nullptr;
    return interceptNvnProc(name, fn);
}

constexpr int64_t kDtGnuHash = 0x6ffffef5LL;

uint32_t gnuHashStr(const char* s) {
    uint32_t h = 5381u;
    for (; *s; ++s)
        h = (h << 5) + h + static_cast<unsigned char>(*s);
    return h;
}

} // namespace

extern "C" char __module_start;

// Walks all loaded NSO code regions directly via svcQueryMemory (MemType_ModuleCodeStatic
// when loaded via nup-loader's NRO wrapper, else MemType_CodeStatic) and invokes
// fn(base, mod0) for every loaded NSO module with a valid MOD0 header.
template <typename Fn>
void forEachLoadedModule(Fn&& fn) {
    MemoryInfo self_mem{};
    u32 self_pi = 0;
    const bool is_module_code =
        R_SUCCEEDED(svcQueryMemory(&self_mem, &self_pi, reinterpret_cast<uintptr_t>(&__module_start))) &&
        ((self_mem.type & MemState_Type) == MemType_ModuleCodeStatic);
    const u32 target_type = is_module_code ? MemType_ModuleCodeStatic : MemType_CodeStatic;

    MemoryInfo meminfo{};
    u32 pageinfo = 0;
    uintptr_t addr = 0;
    while (true) {
        if (R_FAILED(svcQueryMemory(&meminfo, &pageinfo, addr)))
            break;
        const u32 memtype = meminfo.type & MemState_Type;
        if (memtype == target_type && meminfo.perm == Perm_Rx && meminfo.size >= 0x1000) {
            uintptr_t base = meminfo.addr;
            if (is_module_code) {
                if (meminfo.size < 0x2000 ||
                    *reinterpret_cast<const uint32_t*>(base + 0x10) != 0x304F524Eu) {
                    const uintptr_t next = meminfo.addr + meminfo.size;
                    if (next <= addr) break;
                    addr = next;
                    continue;
                }
                base += 0x1000;
            }
            const uint32_t mod0_off = *reinterpret_cast<const uint32_t*>(base + 4);
            if (mod0_off >= 8 && mod0_off < 0x40000000u) {
                MemoryInfo mod_mem{};
                u32 mod_page = 0;
                const uintptr_t mod_addr = base + mod0_off;
                if (R_SUCCEEDED(svcQueryMemory(&mod_mem, &mod_page, mod_addr)) &&
                    (mod_mem.perm & Perm_R) &&
                    mod_addr + sizeof(exl::util::Mod0) <= mod_mem.addr + mod_mem.size) {
                    const auto* mod0 = reinterpret_cast<const exl::util::Mod0*>(mod_addr);
                    if (mod0->m_Magic[0] == 'M' && mod0->m_Magic[1] == 'O' &&
                        mod0->m_Magic[2] == 'D' && mod0->m_Magic[3] == '0') {
                        if (!fn(base, mod0))
                            break;
                    }
                }
            }
        }
        const uintptr_t next = meminfo.addr + meminfo.size;
        if (next <= addr)
            break;
        addr = next;
    }
}

// Resolves an exported symbol across all loaded game modules directly via
// each module's ELF64 DT_HASH, DT_GNU_HASH, or linear DT_SYMTAB fallback.
uintptr_t resolveGameSymbol(const char* name) {
    unsigned long h = 0;
    for (const char* p = name; *p; ++p) {
        h = (h << 4) + static_cast<unsigned char>(*p);
        const unsigned long g = h & 0xf0000000UL;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    const uint32_t gh = gnuHashStr(name);

    uintptr_t found = 0;
    forEachLoadedModule([&](uintptr_t base, const exl::util::Mod0* mod0) -> bool {
        const Elf_Dyn* dyn = mod0->GetDynamic();
        if (!dyn)
            return true;

        const uint32_t* hash_tbl = nullptr;
        const uint32_t* gnu_hash = nullptr;
        const Elf_Sym* symtab = nullptr;
        const char* strtab = nullptr;
        for (const Elf_Dyn* d = dyn; d->d_tag != DT_NULL; ++d) {
            if (d->d_tag == DT_HASH)
                hash_tbl = reinterpret_cast<const uint32_t*>(base + d->d_un.d_ptr);
            else if (d->d_tag == kDtGnuHash)
                gnu_hash = reinterpret_cast<const uint32_t*>(base + d->d_un.d_ptr);
            else if (d->d_tag == DT_SYMTAB)
                symtab = reinterpret_cast<const Elf_Sym*>(base + d->d_un.d_ptr);
            else if (d->d_tag == DT_STRTAB)
                strtab = reinterpret_cast<const char*>(base + d->d_un.d_ptr);
        }
        if (!symtab || !strtab)
            return true;

        if (hash_tbl) {
            const uint32_t nbucket = hash_tbl[0];
            const uint32_t nchain  = hash_tbl[1];
            if (nbucket == 0 || nchain == 0)
                return true;
            const uint32_t* buckets = hash_tbl + 2;
            const uint32_t* chains  = buckets + nbucket;

            for (uint32_t si = buckets[h % nbucket]; si != 0 && si < nchain; si = chains[si]) {
                const Elf_Sym& sym = symtab[si];
                if (sym.st_shndx == SHN_UNDEF || sym.st_shndx == SHN_COMMON || sym.st_value == 0)
                    continue;
                if (std::strcmp(name, strtab + sym.st_name) == 0) {
                    found = base + sym.st_value;
                    return false;
                }
            }
        } else if (gnu_hash) {
            const uint32_t nbuckets  = gnu_hash[0];
            const uint32_t symoffset = gnu_hash[1];
            const uint32_t bloom_sz  = gnu_hash[2];
            const uint32_t bloom_sh  = gnu_hash[3];
            if (nbuckets == 0 || bloom_sz == 0)
                return true;
            const uint64_t* bloom   = reinterpret_cast<const uint64_t*>(gnu_hash + 4);
            const uint32_t* buckets = reinterpret_cast<const uint32_t*>(bloom + bloom_sz);
            const uint32_t* chains  = buckets + nbuckets;

            const uint64_t word = bloom[(gh / 64u) % bloom_sz];
            const uint64_t mask = (1ULL << (gh % 64u)) | (1ULL << ((gh >> bloom_sh) % 64u));
            if ((word & mask) != mask)
                return true;

            uint32_t si = buckets[gh % nbuckets];
            if (si < symoffset)
                return true;
            for (;; ++si) {
                const uint32_t ch = chains[si - symoffset];
                if (((ch ^ gh) & ~1u) == 0) {
                    const Elf_Sym& sym = symtab[si];
                    if (sym.st_shndx != SHN_UNDEF && sym.st_shndx != SHN_COMMON && sym.st_value != 0 &&
                        std::strcmp(name, strtab + sym.st_name) == 0) {
                        found = base + sym.st_value;
                        return false;
                    }
                }
                if (ch & 1u)
                    break;
            }
        } else if (reinterpret_cast<uintptr_t>(strtab) > reinterpret_cast<uintptr_t>(symtab)) {
            const size_t max_syms =
                (reinterpret_cast<uintptr_t>(strtab) - reinterpret_cast<uintptr_t>(symtab)) / sizeof(Elf_Sym);
            for (size_t si = 1; si < max_syms; ++si) {
                const Elf_Sym& sym = symtab[si];
                if (sym.st_shndx == SHN_UNDEF || sym.st_shndx == SHN_COMMON || sym.st_value == 0)
                    continue;
                if (std::strcmp(name, strtab + sym.st_name) == 0) {
                    found = base + sym.st_value;
                    return false;
                }
            }
        }
        return true;
    });
    return found;
}

HOOK_DEFINE_TRAMPOLINE(HookNvnBootstrapLoader) {
    static GenericFn Callback(const char* name) {
        GenericFn fn = Orig(name);
        return interceptNvnProc(name, fn);
    }
};

HOOK_DEFINE_TRAMPOLINE(HookNvn2BootstrapLoader) {
    static GenericFn Callback(const char* name) {
        GenericFn fn = Orig(name);
        return interceptNvnProc(name, fn);
    }
};

HOOK_DEFINE_TRAMPOLINE(HookVkQueuePresentKhr) {
    static int Callback(void* queue, const void* present_info) {
        onPresent(MangoHudApi_Vulkan);
        return Orig(queue, present_info);
    }
};

// Scans all loaded modules' dynamic symbol tables and logs up to max_logs
// matching Present/Bootstrap/NVN symbol names to the plugin log.
void dumpGraphicsSymbols(int max_logs) {
    int logged = 0;
    int mod_idx = 0;
    forEachLoadedModule([&](uintptr_t base, const exl::util::Mod0* mod0) -> bool {
        const int idx = mod_idx++;
        const Elf_Dyn* dyn = mod0->GetDynamic();
        if (!dyn)
            return true;

        const uint32_t* hash_tbl = nullptr;
        const Elf_Sym* symtab = nullptr;
        const char* strtab = nullptr;
        for (const Elf_Dyn* d = dyn; d->d_tag != DT_NULL; ++d) {
            if (d->d_tag == DT_HASH)
                hash_tbl = reinterpret_cast<const uint32_t*>(base + d->d_un.d_ptr);
            else if (d->d_tag == DT_SYMTAB)
                symtab = reinterpret_cast<const Elf_Sym*>(base + d->d_un.d_ptr);
            else if (d->d_tag == DT_STRTAB)
                strtab = reinterpret_cast<const char*>(base + d->d_un.d_ptr);
        }
        if (!symtab || !strtab)
            return true;
        size_t nsyms = 0;
        if (hash_tbl)
            nsyms = hash_tbl[1];
        else if (reinterpret_cast<uintptr_t>(strtab) > reinterpret_cast<uintptr_t>(symtab))
            nsyms = (reinterpret_cast<uintptr_t>(strtab) - reinterpret_cast<uintptr_t>(symtab)) / sizeof(Elf_Sym);

        char info_line[64];
        std::snprintf(info_line, sizeof(info_line), "mod%d: nsyms=%u hash=%d",
                      idx, static_cast<unsigned>(nsyms), hash_tbl ? 1 : 0);
        mangohudClientLog(info_line);

        for (size_t si = 1; si < nsyms && logged < max_logs; ++si) {
            const Elf_Sym& sym = symtab[si];
            if (sym.st_shndx == SHN_UNDEF || sym.st_shndx == SHN_COMMON || sym.st_value == 0)
                continue;
            const char* nm = strtab + sym.st_name;
            if (!nm || !nm[0])
                continue;
            if (std::strstr(nm, "Present") || std::strstr(nm, "Bootstrap") ||
                std::strstr(nm, "nvnQueue") || std::strstr(nm, "nvn2") ||
                std::strstr(nm, "vkQueue")) {
                mangohudClientLog(nm);
                ++logged;
            }
        }
        return logged < max_logs;
    });
}

HOOK_DEFINE_TRAMPOLINE(HookDirectNvnPresent) {
    static void Callback(void* queue, void* window, int texture_index) {
        onPresent(MangoHudApi_Nvn1);
        Orig(queue, window, texture_index);
    }
};

HOOK_DEFINE_TRAMPOLINE(HookDirectNvn2Present) {
    static void Callback(void* queue, void* window, int texture_index) {
        onPresent(MangoHudApi_Nvn2);
        Orig(queue, window, texture_index);
    }
};

struct NpadCommonState {
    int64_t  sampling_number;
    uint64_t buttons;
    int32_t  stick_lx;
    int32_t  stick_ly;
    int32_t  stick_rx;
    int32_t  stick_ry;
    uint32_t attributes;
};

std::atomic<bool> g_swallow_until_release{false};
uint32_t          g_hid_hooks_installed = 0;

inline void captureAndSwallowNpad(void* raw_state, bool capture_sample) {
    if (!raw_state)
        return;
    auto* st = static_cast<NpadCommonState*>(raw_state);
    if (capture_sample && (st->attributes & 1u) != 0u) {
        g_hid_buttons_accum.fetch_or(st->buttons, std::memory_order_relaxed);
    }
    bool swallow = false;
    if (mangohud::nvnHudMenuIsOpen()) {
        g_swallow_until_release.store(true, std::memory_order_relaxed);
        swallow = true;
    } else if (g_swallow_until_release.load(std::memory_order_relaxed)) {
        if ((st->buttons & 0xFFFFULL) == 0u) {
            g_swallow_until_release.store(false, std::memory_order_relaxed);
        } else {
            swallow = true;
        }
    }
    if (!swallow)
        return;
    st->buttons  = 0;
    st->stick_lx = 0;
    st->stick_ly = 0;
    st->stick_rx = 0;
    st->stick_ry = 0;
}

#define DEFINE_NPAD_STATE_HOOK(HookName)                                    \
    HOOK_DEFINE_TRAMPOLINE(HookName) {                                      \
        static void Callback(void* out_state, const uint32_t* npad_id) {    \
            Orig(out_state, npad_id);                                       \
            captureAndSwallowNpad(out_state, true);                         \
        }                                                                   \
    }

#define DEFINE_NPAD_STATES_HOOK(HookName, StrideBytes)                      \
    HOOK_DEFINE_TRAMPOLINE(HookName) {                                      \
        static int Callback(void* out_states, int count, const uint32_t* id) { \
            const int n = Orig(out_states, count, id);                      \
            if (out_states && n > 0) {                                      \
                auto* base = static_cast<uint8_t*>(out_states);             \
                for (int i = 0; i < n; ++i)                                 \
                    captureAndSwallowNpad(base + static_cast<size_t>(i) * (StrideBytes), i == 0); \
            }                                                               \
            return n;                                                       \
        }                                                                   \
    }

#define DEFINE_NPAD_DETAIL_STATES_HOOK(HookName, StrideBytes)               \
    HOOK_DEFINE_TRAMPOLINE(HookName) {                                      \
        static uint64_t Callback(int* out_count, void* out_states, int count, const uint32_t* id) { \
            const uint64_t ret = Orig(out_count, out_states, count, id);    \
            const int n = (out_count && *out_count > 0) ? *out_count : 0;   \
            if (out_states && n > 0) {                                      \
                auto* base = static_cast<uint8_t*>(out_states);             \
                for (int i = 0; i < n; ++i)                                 \
                    captureAndSwallowNpad(base + static_cast<size_t>(i) * (StrideBytes), i == 0); \
            }                                                               \
            return ret;                                                     \
        }                                                                   \
    }

DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadFullKey,   0x28);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadHandheld,  0x28);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadJoyDual,   0x28);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadJoyLeft,   0x28);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadJoyRight,  0x28);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadGc,        0x30);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadSystemExt, 0x28);
DEFINE_NPAD_DETAIL_STATES_HOOK(HookDetailGetNpadSystem,    0x28);

DEFINE_NPAD_STATE_HOOK(HookGetNpadFullKey);
DEFINE_NPAD_STATE_HOOK(HookGetNpadHandheld);
DEFINE_NPAD_STATE_HOOK(HookGetNpadJoyDual);
DEFINE_NPAD_STATE_HOOK(HookGetNpadJoyLeft);
DEFINE_NPAD_STATE_HOOK(HookGetNpadJoyRight);
DEFINE_NPAD_STATE_HOOK(HookGetNpadGc);
DEFINE_NPAD_STATE_HOOK(HookGetNpadSystemExt);
DEFINE_NPAD_STATES_HOOK(HookGetNpadFullKeyStates,   0x28);
DEFINE_NPAD_STATES_HOOK(HookGetNpadHandheldStates,  0x28);
DEFINE_NPAD_STATES_HOOK(HookGetNpadJoyDualStates,   0x28);
DEFINE_NPAD_STATES_HOOK(HookGetNpadJoyLeftStates,   0x28);
DEFINE_NPAD_STATES_HOOK(HookGetNpadJoyRightStates,  0x28);
DEFINE_NPAD_STATES_HOOK(HookGetNpadGcStates,        0x30);
DEFINE_NPAD_STATES_HOOK(HookGetNpadSystemExtStates, 0x28);

void installHidBlockHooks() {
    uint32_t count = 0;

    // Prefer nn::hid::detail::GetNpadStates(int*, T*, int, const u32&): catches both
    // public nn::hid::GetNpadState(s) wrappers and inlined SDK calls in game binaries.
    auto hookPair = [&count](const char* detail_sym, auto detail_install,
                             const char* state_sym, auto state_install,
                             const char* states_sym, auto states_install) {
        if (const uintptr_t da = resolveGameSymbol(detail_sym)) {
            detail_install(da);
            ++count;
            return;
        }
        if (state_sym) {
            if (const uintptr_t a = resolveGameSymbol(state_sym)) {
                state_install(a);
                ++count;
            }
        }
        if (states_sym) {
            if (const uintptr_t a = resolveGameSymbol(states_sym)) {
                states_install(a);
                ++count;
            }
        }
    };

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadFullKeyStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadFullKey::InstallAtPtr(a); },
             "_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj",
             [](uintptr_t a) { HookGetNpadFullKey::InstallAtPtr(a); },
             "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj",
             [](uintptr_t a) { HookGetNpadFullKeyStates::InstallAtPtr(a); });

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_17NpadHandheldStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadHandheld::InstallAtPtr(a); },
             "_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj",
             [](uintptr_t a) { HookGetNpadHandheld::InstallAtPtr(a); },
             "_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj",
             [](uintptr_t a) { HookGetNpadHandheldStates::InstallAtPtr(a); });

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadJoyDualStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadJoyDual::InstallAtPtr(a); },
             "_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj",
             [](uintptr_t a) { HookGetNpadJoyDual::InstallAtPtr(a); },
             "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj",
             [](uintptr_t a) { HookGetNpadJoyDualStates::InstallAtPtr(a); });

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadJoyLeftStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadJoyLeft::InstallAtPtr(a); },
             "_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj",
             [](uintptr_t a) { HookGetNpadJoyLeft::InstallAtPtr(a); },
             "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyLeftStateEiRKj",
             [](uintptr_t a) { HookGetNpadJoyLeftStates::InstallAtPtr(a); });

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_17NpadJoyRightStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadJoyRight::InstallAtPtr(a); },
             "_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj",
             [](uintptr_t a) { HookGetNpadJoyRight::InstallAtPtr(a); },
             "_ZN2nn3hid13GetNpadStatesEPNS0_17NpadJoyRightStateEiRKj",
             [](uintptr_t a) { HookGetNpadJoyRightStates::InstallAtPtr(a); });

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_11NpadGcStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadGc::InstallAtPtr(a); },
             "_ZN2nn3hid12GetNpadStateEPNS0_11NpadGcStateERKj",
             [](uintptr_t a) { HookGetNpadGc::InstallAtPtr(a); },
             "_ZN2nn3hid13GetNpadStatesEPNS0_11NpadGcStateEiRKj",
             [](uintptr_t a) { HookGetNpadGcStates::InstallAtPtr(a); });

    hookPair("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_6system18NpadSystemExtStateEiRKj",
             [](uintptr_t a) { HookDetailGetNpadSystemExt::InstallAtPtr(a); },
             "_ZN2nn3hid6system12GetNpadStateEPNS1_18NpadSystemExtStateERKj",
             [](uintptr_t a) { HookGetNpadSystemExt::InstallAtPtr(a); },
             "_ZN2nn3hid6system13GetNpadStatesEPNS1_18NpadSystemExtStateEiRKj",
             [](uintptr_t a) { HookGetNpadSystemExtStates::InstallAtPtr(a); });

    if (const uintptr_t da = resolveGameSymbol("_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_6system15NpadSystemStateEiRKj")) {
        HookDetailGetNpadSystem::InstallAtPtr(da);
        ++count;
    }

    g_hid_hooks_installed = count;
}

struct CachedModInfo {
    uintptr_t base;
    uint32_t  nsyms;
    bool      has_hash;
};

constexpr uint32_t kMaxCachedMods = 16;
CachedModInfo g_cached_mods[kMaxCachedMods]{};
uint32_t      g_cached_mod_count = 0;

void snapshotLoadedModules() {
    g_cached_mod_count = 0;
    forEachLoadedModule([](uintptr_t base, const exl::util::Mod0* mod0) -> bool {
        if (g_cached_mod_count >= kMaxCachedMods)
            return false;
        const Elf_Dyn* dyn = mod0->GetDynamic();
        const uint32_t* hash_tbl = nullptr;
        const Elf_Sym* symtab = nullptr;
        const char* strtab = nullptr;
        if (dyn) {
            for (const Elf_Dyn* d = dyn; d->d_tag != DT_NULL; ++d) {
                if (d->d_tag == DT_HASH)
                    hash_tbl = reinterpret_cast<const uint32_t*>(base + d->d_un.d_ptr);
                else if (d->d_tag == DT_SYMTAB)
                    symtab = reinterpret_cast<const Elf_Sym*>(base + d->d_un.d_ptr);
                else if (d->d_tag == DT_STRTAB)
                    strtab = reinterpret_cast<const char*>(base + d->d_un.d_ptr);
            }
        }
        uint32_t nsyms = 0;
        if (hash_tbl)
            nsyms = hash_tbl[1];
        else if (symtab && strtab && reinterpret_cast<uintptr_t>(strtab) > reinterpret_cast<uintptr_t>(symtab))
            nsyms = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(strtab) - reinterpret_cast<uintptr_t>(symtab)) / sizeof(Elf_Sym));

        g_cached_mods[g_cached_mod_count++] = { base, nsyms, hash_tbl != nullptr };
        return true;
    });
}

uint32_t hostGetModCount() { return g_cached_mod_count; }
bool hostGetModInfo(uint32_t idx, uintptr_t* out_base, uint32_t* out_nsyms, bool* out_has_hash) {
    if (idx >= g_cached_mod_count) return false;
    if (out_base)     *out_base     = g_cached_mods[idx].base;
    if (out_nsyms)    *out_nsyms    = g_cached_mods[idx].nsyms;
    if (out_has_hash) *out_has_hash = g_cached_mods[idx].has_hash;
    return true;
}

uint32_t hostWriteCode(uintptr_t addr, const void* data, size_t size) {
    ExlCodeWrite w{ addr, data, size };
    return exlWriteCode(&w, 1);
}

void hostLogLine(const char* line) {
    if (line && g_connected)
        mangohudClientLog(line);
}

bool hostPluginAction(const char* name, uint32_t action) {
    return name && name[0] && mangohudClientRunPluginAction(name, action) == 0;
}

int32_t hostSdListDir(const char* path, uint32_t offset,
                      OunceSdDirEntry* out_entries, uint32_t max_entries,
                      uint32_t* out_total) {
    static_assert(sizeof(OunceSdDirEntry) == sizeof(MangoHudSdDirEntry), "SdDirEntry layout match");
    return mangohudClientSdListDir(
        path, offset, reinterpret_cast<MangoHudSdDirEntry*>(out_entries), max_entries, out_total);
}

void hostSetFpsCap(uint32_t fps) {
    if (fps > 240u) fps = 240u;
    g_fps_cap.store(fps, std::memory_order_relaxed);
}

uint32_t hostGetFpsCap() {
    return g_fps_cap.load(std::memory_order_relaxed);
}

extern "C" void exl_main(void* x0, void* x1) {
    (void)x0;
    (void)x1;
    exl::hook::Initialize();
    snapshotLoadedModules();
    installHidBlockHooks();

    // Connect early (optional) so modules can load persisted INI settings if plugin is running.
    if (mangohudClientConnect() == 0)
        g_connected = true;

    ounce_overlay::HostCallbacks cbs{};
    cbs.resolve_symbol   = resolveGameSymbol;
    cbs.write_code       = hostWriteCode;
    cbs.log_line         = hostLogLine;
    cbs.get_module_count = hostGetModCount;
    cbs.get_module_info  = hostGetModInfo;
    cbs.cfg_get_int      = mangohudClientCfgGetInt;
    cbs.cfg_set_int      = mangohudClientCfgSetInt;
    cbs.set_clock_mhz         = mangohudClientSetClockMhz;
    cbs.get_brightness        = mangohudClientGetBrightness;
    cbs.set_brightness        = mangohudClientSetBrightness;
    cbs.power_action          = mangohudClientPowerAction;
    cbs.plugin_action         = hostPluginAction;
    cbs.get_layeredfs_modules = mangohudClientGetLayeredFsModules;
    cbs.set_layeredfs_modules = mangohudClientSetLayeredFsModules;
    cbs.sd_list_dir           = hostSdListDir;
    cbs.sd_read_text          = mangohudClientSdReadText;
    cbs.set_fps_cap           = hostSetFpsCap;
    cbs.get_fps_cap           = hostGetFpsCap;
    cbs.set_present_interval  = mangohud::nvnHudSetPresentIntervalOverride;
    cbs.get_present_interval  = mangohud::nvnHudGetPresentIntervalOverride;
    cbs.get_window_crop       = mangohud::nvnHudGetLastCrop;
    ounce_overlay::hostInit(cbs);
    ounce_overlay::registerBuiltinEntries(ounce_overlay::hostGetApi(), true);

    const uint16_t mod_count = static_cast<uint16_t>(g_cached_mod_count);

    uint16_t hook_mask = 0;
    if (const uintptr_t addr = resolveGameSymbol("nvnBootstrapLoader")) {
        HookNvnBootstrapLoader::InstallAtPtr(addr);
        hook_mask |= 1u;
    }
    if (const uintptr_t addr = resolveGameSymbol("nvn2BootstrapLoader")) {
        HookNvn2BootstrapLoader::InstallAtPtr(addr);
        hook_mask |= 2u;
    }
    if ((hook_mask & 3u) == 0) {
        if (const uintptr_t addr = resolveGameSymbol("vkQueuePresentKHR")) {
            HookVkQueuePresentKhr::InstallAtPtr(addr);
            hook_mask |= 4u;
        }
        if (const uintptr_t addr = resolveGameSymbol("nvnQueuePresentTexture")) {
            HookDirectNvnPresent::InstallAtPtr(addr);
            hook_mask |= 8u;
        }
        if (const uintptr_t addr = resolveGameSymbol("nvn2QueuePresentTexture")) {
            HookDirectNvn2Present::InstallAtPtr(addr);
            hook_mask |= 16u;
        }
    }

    if (const OunceOverlayApi* api = ounce_overlay::hostGetApi()) {
        api->sys.log("libinject", "Booted: hooks=0x%x hid=%u mods=%u plugin=%d",
                     static_cast<unsigned>(hook_mask), static_cast<unsigned>(g_hid_hooks_installed),
                     static_cast<unsigned>(mod_count), g_connected ? 1 : 0);
    }

    // Send an immediate init ping (frametime_us == 0) to the optional resident plugin.
    if (g_connected || mangohudClientConnect() == 0) {
        g_connected = true;
        MangoHudFrameSample ping{};
        ping.timestamp_ticks = readArmTicks();
        ping.program_id      = mangohudClientQueryProgramId();
        ping.frametime_us    = 0;
        ping.width           = hook_mask;
        ping.height          = mod_count;
        ping.api             = static_cast<uint8_t>(MangoHudApi_Unknown);
        mangohudClientSubmitFrame(&ping);
        if (hook_mask == 0)
            dumpGraphicsSymbols(24);
    }
}

extern "C" NORETURN void exl_exception_entry() {
    EXL_ABORT("libinject exlaunch exception handler called!");
}
