# Switch 2 Global Overlay via `vi2.autogen` (`vi2:v` / `vi2:m2`)

- **Date:** 2026-12-07 (Live-verified on Switch 2 hardware: 2026-12-08)
- **Implementation:** `overlay/source/vi2_global_overlay.{hpp,cpp}`, `overlay/source/vi_overlay.{hpp,cpp}`, `overlay/source/plugin_main.cpp`
- **Live Hardware Status:** **Working** — `1280x720` transparent Pitch-Linear RGBA8888 global overlay on `disp@1` (`overlay`), running built-in **Ultrahand-Overlay** (`third_party/ultrahand-ounce`) + 1:1 NotoSans **MangoHud** over the Home Menu and unhooked games, with automatic handoff to `subsdk9` in-game.
  - Verified wire corrections from live bring-up:
    - `IUserQuickSession cmd 101` (`OpenDisplay`) takes **12 packed bytes** (`{ u64 name, u32 notif_idx }`, `__attribute__((packed))`), not 16 B.
    - `vi2:m2 cmd 521` (24 B) takes `{ u64 screen_name, u64 kind (=1), u64 client_id }` matching `grv cmd 101`'s `{ u64 client_id, u64 flags }`.
    - Framebuffer memory must come from `MemType_Heap` (`aligned_alloc` / `svcSetHeapSize`), never static `.bss`.
    - `vi2:m2` selector `0x8001` (priority `-31`) stays **OFF at idle** and enables (`cmd 526 mode=2`) only while the global overlay is open on non-hooked screens, dynamically refreshing `screen0` via `pm:dmnt`.
- **Target binary:** `vi2.autogen` (`0400000000000063`, main SHA-256 `44486847d5bf8a85215299f5c983ca01c17acd33ad3797c9a71513f4b4af9514`)
- **Primary evidence:**
  - `/home/miella/Documents/ns2/Documentation/SystemDump/vi2.autogen__dcd8d4fdc054e3f9388cc8f4249bd236/exefs/main`
  - `/home/miella/Documents/ns2/Documentation/ns2research/research/modules/vi2.autogen.md`
  - `/home/miella/Documents/ns2/Documentation/ns2research/evidence/modules/vi2.autogen/TIPC-COMMANDS.md`
  - `/home/miella/Documents/ns2/mangohud-ounce/overlay/source/vi_overlay.cpp`
  - `/home/miella/Documents/ns2/civ7-fs-kaihen/kaihen/docs/GOAL-notifications.md`
- **Method:** Offline static disassembly of `vi2.autogen` (decompressed NSO, `nso_flags=0x7f`) + cross-check with `ns2research` TIPC catalogs and `libounce` (`switch2/services/vi2.h`, `gsv.h`). No live console mutation.

---

## 1. Summary & Feasibility

**Yes — `vi2.autogen` exposes the exact low-level path needed to render a true system-wide (Home Menu + any game) overlay from a background `AppletType_None` plugin (`libinject-plugin.nso`) without calling `appletInitialize()` or hooking every game's swapchain.**

### Why the existing `mangohud-ounce` global experimental fails on Switch 2
- `mangohud-ounce/overlay/source/vi_overlay.cpp` (behind `vi_overlay` in `plugin_main.cpp`) uses Switch 1 `vi:m`/`vi:s` + `nwindow` + `framebufferCreate` and explicitly returns `LibnxError_IncompatSysVer` on `__SWITCH2__` when `appletGetAppletType() == AppletType_None`, because `libounce`'s `vi2Initialize()` / `framebufferCreate()` routes through `gsvInitialize()` → `appletInitialize()`, which deadlocks AM/VI from a background plugin.
- `ovl_host.cpp` + `ovl_fb.cpp` currently composite `VirtualFramebuffer` only inside hooked games via `subsdk9`.

### Why `vi2.autogen` unblocks it
- Previous HEN SM proxy probes (`kaihen/programs/hen-settings/source/main.c` + `kaihen/docs/GOAL-notifications.md`) already showed that HEN's retained FS SM session opens **`vi2:v`**, **`vi2:m1`**, and **`vi2:m2`** with result `0`.
- `vi2:v` (`IGrvisorRoot` → `IGrvisorSession`) lets a client:
  1. Spawn its own **`IUserQuickSession`** (same interface wrapped by `libounce/include/switch2/services/vi2.h`),
  2. Bind its own process handle (`CUR_PROCESS_HANDLE`) to `vi2.autogen`'s **embedded `/dev/nvmap` driver** and pin CPU-backed RAM directly into the Display Engine SMMU via `svcMapDeviceAddressSpaceByForce` (`svc #0x59`) — **no external `nvdrv`, `nvservices`, or `gsv` session required**,
  3. Register pitch-linear scanout images (`image_id`) directly onto that `IUserQuickSession` slot, and
  4. Present onto dedicated **hardware overlay display planes** (`screen1`, `screen2`, `#depovl0`, `#depovl1`) without touching the game's `screen0` / `default` / `player0` plane.

---

## 2. `vi2:v` (`IGrvisorRoot` → `IGrvisorSession`) Direct Path

TIPC framing: HIPC wire type = `command_id + 16`, no `SFCI`/`SFCO` header, raw payload immediately follows header/special/handles.

### 2.1 Opening `IGrvisorSession` (`vi2:v` cmd `1`)
- Request header: `0x0000000100000011`, `u32 selector` at TLS `+0x08`.
- Reply header: `0x8000000100000011`, special `0x20` at `+0x08`, moved `IGrvisorSession` handle at `+0x0c`, `Result` at `+0x10`.
- Accepted selectors: **`1, 3, 4, 7`** (selector `0` fails with `0x1872`).
- `gsv1`, `gsv3`, `gsv4` declare `vi2:v` (roles 1, 3, 4); **selector `7` is the primary candidate for an unoccupied slot** (needs live open/close verification).

### 2.2 `IGrvisorSession` Command Map (Dispatcher `0x106d80`)

Disassembled directly from `vi2.autogen`:

| Cmd | Impl offset | Wire input | Wire output | Recovered behavior |
|---:|---|---|---|---|
| `101` | `0x108060` | 16 B (`u64, u64`, first `u64` nonzero) | moved `IUserQuickSession` + `u32 slot` (`0..7`) | Allocates one of 8 `IUserQuickSession` slots (`[this+0x508 + slot*8]`). Requires `[this+0x568] == 1` (session live; returns `0xe72` otherwise). |
| `102` | `0x109220` | 4 B (`u32 slot`) | none | Destroys `IUserQuickSession` slot. |
| `201` | `0x10a6c0` | 160 B (see §2.4) | none | Registers scanout image(s) for `slot` (`0..7`) using `nvmap_handle` from cmd `303`/`323`. |
| `202` | `0x10af00` | 8 B | none | Unregisters image(s). |
| `203` | `0x10afa0` | 160 B | none | Alternate image registration variant. |
| `204` | `0x10b6a0` | 8 B | none | Alternate image unregistration variant. |
| `301` | `0x10de50` | 0 B + **1 COPY handle** (`Process` handle, e.g. `CUR_PROCESS_HANDLE` = `0xFFFF8001`) | none | Constructs an embedded `vi2` NV driver client (`0x340a50` → `0x3404c0`, vtable `0x41b710`, perm mask `0x40000`, storing the copied `Process` handle at `[ctx+4]`), opens `vi2`'s internal **`"/dev/nvmap"`** (`0x36748a` via `0x340ce0`), stores fd at `[this+0x580]`, sets `[this+0x569] = 1`. Duplicate returns `0x1272`. |
| `303` | `0x10e0f0` | 16 B (`u64 cpu_addr`, `u64 size`) | 4 B (`u32 nvmap_handle`) | Validates both `addr` and `size` are page-aligned (`& 0xfff == 0`) and `>= 0x1000`. Requires `[this+0x569] == 1`. Calls `0xc8fd0`: `NVMAP_IOC_CREATE` (`0xc90f0`) + `NVMAP_IOC_ALLOC` (`0xc0200104`, `flags=1`, `align=0x1000`, `addr=cpu_addr`), which maps the caller's process memory into the Display Engine SMMU via `svc #0x59` (`MapDeviceAddressSpaceByForce` at `0x34e620`). Returns `u32 nvmap_handle`. |
| `304` | `0x10e200` | 4 B (`u32 nvmap_handle`) | none | Sends `NVMAP_IOC_FREE` (`0xc0180105`) on stored `/dev/nvmap` fd. |
| `321` | `0x10e2b0` | 12 B (`u64 key` nonzero, `u8 mode < 2`) + **1 COPY handle** (`Process` handle) | none | Multi-client keyed embedded `/dev/nvmap` registration (pool at `[this+0x588]`, stride `0x20`). |
| `322` | `0x10ea10` | 8 B (`u64 key`) | none | Unregisters keyed `/dev/nvmap` client. |
| `323` | `0x10eb30` | 24 B (`u64 key`, `u64 cpu_addr`, `u64 size`) | 4 B (`u32 nvmap_handle`) | Same `0xc8fd0` `CREATE` + `ALLOC` on keyed `/dev/nvmap` client. |
| `324` | `0x10ecb0` | 12 B (`u64 key`, `u32 nvmap_handle`) | none | `NVMAP_IOC_FREE` on keyed `/dev/nvmap` client. |
| `405` | `0x10edc0` | 8 B (`u64 size`, page-aligned) + **1 COPY handle** | 3 MOVE handles | GSV revmem setup (`0x914a0 -> 0x93480`). Not required for cmd `101` or `301`/`303`. |

### 2.3 Key Finding on `301`/`303`: Self-Contained CPU-RAM → Display SMMU Mapping
Tracing `0x10de50 -> 0x340a50 -> 0x3404c0 -> 0x340ce0` and `0x34e5e0 -> 0x598` (`svc #0x59`) confirmed:
1. `vi2.autogen` embeds its own `/dev/nvmap` driver (vtable `0x41b710`, `Open = 0x340ce0`, `Ioctl = 0x341380`) — it does **not** issue IPC to `nvdrv` / `nvservices`.
2. Cmd `301`'s copied handle is stored as the **process handle** (`[x1, #448]` at `0x34e60c`) and passed directly to **`svc #0x59` (`MapDeviceAddressSpaceByForce`)** at `0x34e620`.
3. `0xc8fd0` (`cmd 303`) executes `NVMAP_IOC_CREATE` + `NVMAP_IOC_ALLOC(flags=1, align=0x1000, addr=cpu_addr)`, pinning the caller's own CPU RAM directly into VI2's Display Engine SMMU and returning a `u32 nvmap_handle`.

**Result:** `vi2:v` is **100% self-contained** — a background plugin only needs `vi2:v` and its own `CUR_PROCESS_HANDLE` (`0xFFFF8001`), with zero dependency on `nvdrv`, `gsv1`/`gsv3`, or `appletInitialize()`.

### 2.4 `IGrvisorSession` cmd `201` (`0x10a6c0`) & `ImageDesc128` Layout (Decoded)
Parsed at `0x106e08..0x106ef0` and validated at `0x10a6e4..0x10a7a0`:

| Raw offset | Size | Type | Validation / Meaning |
|---:|---:|---|---|
| `+0x00` | 4 | `u32` | `user_quick_slot` (`<= 7`, indexes `[this+0x508 + slot*8]`) |
| `+0x04` | 4 | `u32` | `base_image_id` (must be nonzero; images registered as `base_image_id + i`) |
| `+0x08` | 128 | `ImageDesc128` | Parsed by `0x110e00` / `0x1110f0` / `0x111450` / `0x1694c0` |
| `+0x88` | 1 | `u8` | `count` / sub-index (`< 8`, padded to `+0x8c`) |
| `+0x8c` | 4 | `u32` | `nvmap_handle` (must be nonzero; from cmd `303`/`323`) |
| `+0x90` | 16 | `u64[2]` | `range_start`, `range_end` (`range_end >= range_start` and bit 63 of `range_end == 0`) |

Decoded `ImageDesc128` modes (`0x110e00`, `0x1110f0`, `0x111450`, `0x1694c0`):
- **Mode A (`byte[0] == 2` — structured descriptor):**
  - `+0x00` (`u64`):
    - `bits [7:0]` = `0x02`
    - `bits [15:8]`: low 2 bits = `0` (standard); bits `[5:2]` validated against mask `0x173` (`0, 1, 4, 5, 6, 8`), byte `<= 0xbf` (`0` is valid)
    - `bits [31:16]`: `0` (standard)
    - `bits [47:32]`: **`width - 1`**
    - `bits [63:48]`: **`height - 1`** (verified at `0x1695d4: lsr x17, x9, #48; add x18, x17, #1`)
  - `+0x08` (`u32`, `u32`): `base_offset`, `image_stride` (`plane_addr = base_offset + i * image_stride + plane_offset`, `0x111538`)
  - `+0x18`, `+0x28`, `+0x38`: **Three 16-byte plane descriptors (`plane[0..2]`):**
    - `byte[0] == 0`: unused plane (zero).
    - **`byte[0] == 1` — Native Pitch-Linear (`0x111130..0x11119c`, `0x169600..0x169618`):**
      - `qword 0`: `1 | (pixel_fmt << 8) | (comp_flags << 16) | (plane_byte_offset << 32)`
        - `pixel_fmt` (`bits [15:8]`): `<= 0x17`, mask `0x00ff007f` (`0..6`, `16..23`)
        - `comp_flags` (`bits [19:16]`): `<= 0xd`, mask `0x327b` (`0, 1, 3, 4, 5, 6, 9, 12, 13`)
      - `qword 1`: `pitch_bytes` in low 32 bits (shifted to bits `[63:32]` internally at `0x111198`); size computed at `0x169608..0x169614` as **`align_up(pitch_bytes * height, 1024)`**.
    - **`byte[0] == 8` or `9` — Block-Linear (`PlatformBlock`):**
      - `qword 1`: `block_height_log2` (`<= 5`, `8 << block_height_log2` rows per block at `0x169628`).
- **Mode B (`byte[0] == 0x80` — 64-byte raw pass-through):**
  - Copies `[desc + 0x40 .. +0x7f]` verbatim as the normalized 64-byte descriptor and computes plane sizes in `0x1694c0`.

*(Only the exact `pixel_fmt` enum value for `RGBA8888` within `{0..6, 16..23}` remains to be confirmed before first live present.)*

---

## 3. VI2 Display Routing & Hardware Overlay Planes

Disassembling `IUserQuickSession` endpoint lookup (`0xed9a0..0xedbb4`) revealed the static **40-entry display routing table at `0x38b398`** (stride `0x4b0`) and the **plane authorization table at `0x38a938`** (stride `0x38`).

### 3.1 Display → Endpoint → Hardware Plane Table (`0x38b398`, stride `0x4b0`)

| Table slot | Display name(s) (`vi2OpenDisplay`) | Endpoint (`vi2SelectLayer`) | Target compositor plane(s) |
|---:|---|---|---|
| 1 | `"default"` | `"default"` | `screen0`, `trans0`, `capture0`, `player0`, `rtc0`, `app0` |
| 2 | `"cpyrght"` | `"default"` | `capture3` |
| 3 | `"full"` | `"default"` | `screen0`, `trans0`, `capture0/1`, `player0..3`, `rtc0..2` |
| **4** | **`"overlay"`**, **`"overlay1"`** | **`"default"`** | **`screen1`** |
| **5** | **`"overlay0"`**, **`"overlay2"`**, **`"test"`** | **`"default"`** | **`screen2`** |
| 6–11 | `"adraw:s0..s2"`, `"adraw:c0..c1"`, `"adraw:i0"` | `"default"` | `screen0` / `screen1` / `screen2` / `capture*` |
| 12–14 | `"player1"`..`"player3"` | `"default"` | `player1`..`player3` |
| 15–30 | `"chat0"`..`"chat15"` | `"default"` | `chat0`..`chat15` |
| 31 | `"chvcam"` | `"default"` | `chvcam` |
| **38** | **`"#ovl0"`** | **`"default"`** | **`#depovl0`** |
| **39** | **`"#ovl1"`** | **`"default"`** | **`#depovl1`** |

### 3.2 Hardware Plane Stacks (`0x387b78` and `0x38a188`, stride `0xa8`)
- Main display stack (`0x387b78`): `[screen0, screen1, screen2]` (base + 2 overlay planes).
- Secondary / dedicated overlay stack (`0x38a188`): `[screen0, #depovl0, #depovl1]`.

### 3.3 `vi2:m2` Manager Selector Authorization (`0x38a938`, stride `0x38`)
Every plane entry lists the **`vi2:m2` (`TISystemSession<2>`) selectors** permitted to control it:
- **`screen0`, `screen1`, `screen2`, `#depovl0`, `#depovl1`**: **3 authorized selectors — `4` (`adraw`), `1`, and `0x8001`**.
- `chat0..chat15`, `chvcam`: selector `8`.
- `app0`: selector `1`.

**Implication:** Even while `adraw` holds `vi2:m2` selector `4`, **`vi2:m2` selector `0x8001` (or `1`)** is authorized in VI2's own table to manage `screen1`, `screen2`, `#depovl0`, and `#depovl1` (e.g. if a plane needs to be enabled or positioned via `TISystemSession<2>`).

---

## 4. Other `vi2.autogen` Services (Ruled Out / Secondary)

- **`disp:s` / `disp:ev` / `disp:omm` (CMIF):** Display/accessibility/HDR settings only (not a compositor).
- **`vi2:m1` (`TISystemSession<1>`, selector `5`):** Used by `fatal` (`cmds 1401–1481`) to draw a 960×544 error screen without GSV. Selector `5` is idle normally, but this path is expected to be an exclusive fatal takeover rather than an alpha-blended overlay over running games.

---

## 5. Live Probe Implemented & Next Steps

1. **Non-destructive live probe implemented & built (`mangohud-ounce/overlay/source/vi2_probe.{hpp,cpp}` → `build/libinject-plugin.nso`):**
   - Triggered when `VI Overlay (Experimental)` (`vi_overlay=1`) is enabled in `ounce-hbmenu` (toggling OFF→ON re-runs cleanly; never runs on boot when `vi_overlay=0`).
   - Logs to `sdmc:/kaihen/logs/libinject-plugin.log` under `[vi2-probe]`:
     - `vi2:v` cmd `1` (tries selector `7` first, then `1/3/4`) → `cmd 0` echo → `cmd 101` (`IUserQuickSession` + slot) → `uqs cmd 0` echo → `cmd 102` destroy.
     - `IGrvisorSession` cmd `301` (`CUR_PROCESS_HANDLE`) → `cmd 303` (4 KiB aligned `g_probe_page` → `nvmap_handle`) → `cmd 304` free.
     - `vi2:m2` cmd `1` for unused selectors `{0x8001, 1, 8, 16}` (skips `4` = `adraw`).
     - Informational SM check for `gsv:s3`, `gsv:m`, `adraw:a`.
2. **After hardware probe log confirms `vi2:v` + `cmd 101` + `cmd 301/303` succeed:**
   - Pin down the exact `RGBA8888` `pixel_fmt` index in `{0..6, 16..23}` and test presenting to `"overlay"` (`screen1`), `"test"`/`"overlay2"` (`screen2`), and `"#ovl0"` (`#depovl0`) to see which plane alpha-blends cleanly above Home Menu + games.
   - Replace the Switch 1 `ViOverlay` backend in `mangohud-ounce/overlay/source/vi_overlay.cpp` with the native `vi2:v` backend and optionally route `ovl_host`'s `VirtualFramebuffer` into the same VI2 layer for global MangoHud + Ultrahand/`.ovl` rendering.

---

## Live Hardware Probe Results (2026-12-08)

Tested on Switch 2 via `libinject-plugin.nso` (`AppletType_None`, HEN's retained SM session):

- `sm('vi2:v')` -> `0x00000000`
- `vi2:v cmd1(sel=7)` -> `0x00000000` (unoccupied `IGrvisorSession`)
- `grv(sel=7) cmd0` echo -> `0x00000000` (`0x1122334455667788`)
- `grv cmd101` (`IUserQuickSession`, `slot=0`) -> `0x00000000`, echo `0xcafebabe12345678`
- `grv cmd102` (destroy `slot=0`) -> `0x00000000`
- `grv cmd301(CUR_PROCESS_HANDLE)` -> `0x00000000` on first bind; `0x00001272` (`Module 114, Desc 9 = AlreadyInitialized`) on subsequent binds within the same boot (persists on selector 7 unless unbound)
- `grv cmd303(nvmap alloc)` -> `0x00000000` (`nvmap_h=0x1354`, CPU RAM pinned directly into Display Engine SMMU via `vi2.autogen`'s embedded `/dev/nvmap`)
- `grv cmd304(nvmap free)` -> `0x00000000`
- `sm('vi2:m2')` -> `0x00000000`; `sel=0x8001` -> `0x00000000`; `sel=0x10` -> `0x00000000`; `sel=0x1` / `sel=0x8` -> `0x00001272` (already in use)
- `sm('gsv:s3')` -> `0x00000000`; `sm('gsv:m')` -> `0x00000615`; `sm('adraw:a')` -> `0x00000000`

### Verified `ImageDesc128` Pitch-Linear `A8B8G8R8` (RGBA8888) Encoding

From `vi2.autogen` `0x110e00`, `0x1110f0`, `0x111450`, `0x1694c0`, `0x182df0` (debug strings), `0x186090` (color format mapper), and `0x4267b8` (NvDisplay format table):

- Header `+0x00` (`u64`): `0x02 | (0x04 << 8) | ((width - 1) << 32) | ((height - 1) << 48)` (Mode A, RGB color family `1` in bits `[5:2]` of byte 1)
- Offsets `+0x08`: `u32 base_offset`, `u32 image_stride` (`offset[i] = base_offset + i * image_stride`)
- Plane 0 `+0x18` (`u64` q0): `0xE4030601` (`Kind=1` PitchLinear, `Components=6`, `SampleFormat=3` UNORM8, swizzle `0xE4` = RGBA -> NvDisplay `A8B8G8R8`, 4 Bpp)
- Plane 0 `+0x20` (`u64` q1): `pitch_bytes` in low 32 bits
- `grv cmd 201` (160 B, verified at `0x106ed4`/`0x10a6c0`/`0x1838f8`): `u32 slot`, `u32 base_image_id`, `u8 desc[128]`, `u8 flags (<8)`, `u8 pad[3]`, `u32 count`, `u64 base_addr = (nvmap_handle << 32) | 0`, `u64 end_addr = (nvmap_handle << 32) | size`

### Verified `IUserQuickSession` TIPC Commands

Extracted from `libounce` `vi2.o` (TIPC tag = `cmd + 16`):
- Init: `cmd 3` (event slot count), `cmd 1` (notification limit), `cmd 11` (configure notifications -> copy event handle)
- Display: `cmd 101` `OpenDisplay(u64 name, u32 notif_idx)`, `cmd 102` `CloseDisplay(u64 name)`
- Layer: `cmd 201` `CreateLayer(u64 token, u32 destroy_notif, u32 avail_notif)`, `cmd 202` `CloseLayer(u64 token)`
- Attach/Select: `cmd 251` `AttachLayer(u64 token, u64 display)`, `cmd 252` `DetachLayer(u64 token)`, `cmd 111` `SelectLayer(u64 display, u64 endpoint, u64 token)`, `cmd 112` `ClearLayerSelection(u64 display, u64 endpoint)`
- Present: `cmd 229` `PresentLayer(96 B: token, slot, pad3, image_id, Vi2PresentOptions[64], Vi2Dependency[16]) -> (u64 avail_slots, Vi2Dependency release)`


---

## Live Bring-Up Milestones (2026-12-08)

### 1. `grv cmd 241` + Keyed Process Binding (`cmds 321..324`) + `MemType_Heap`
- **`grv cmd 201` vs `cmd 241`:** `cmd 201` (160 B) does not import the `nvmap` handle into `/dev/nvmap-vm%d`, returning `0x272` on `AddFb2`. `grv cmd 241` (172 B / `0x2b` words, `vi2.autogen` `0x10ce20`, also what `gsv1` exclusively uses at `0x4a2f0`) calls `0x20ff40` (`NVMAP_IOC_FROM_ID` `0xc0100117`) on `nvmap_id` first, then registers the Pitch-Linear RGBA8888 images with NvDisplay `AddFb2` (`0x334230`):
  - `{ u32 slot, u32 base_image_id, u8 image_desc[128], u8 flags (<8), u8 pad[3], u32 count, u64 base_addr, u64 end_addr, u32 nvmap_id, u64 extra }` (`__attribute__((packed))`, 172 B)
  - `base_addr = (nvmap_handle << 32) | 0`, `end_addr = (nvmap_handle << 32) | (total_size - 1)`
- **`MemType_Heap` requirement & `vi2.autogen` `0xc8fd0` bug:** `svcMapDeviceAddressSpaceByForce` rejects static `.bss` (`MemType_CodeMutable`) and requires heap memory (`std::aligned_alloc(0x1000, size)` from `svcSetHeapSize`). On `NVMAP_IOC_ALLOC` failure, `0xc8fd0` frees the handle via `0xc91d0` (`NVMAP_IOC_FREE`) yet still returns `rc = 0` with the freed handle — causing `cmd 241` to fail with `0x272`.
- **Keyed multi-client process binding (`cmds 321..324`):** `cmd 301` has no unbind and stays pinned to a dead process across plugin reloads (`0x1272`). Using `cmd 322(key)` (unbind) → `cmd 321(key, mode=0, CUR_PROCESS_HANDLE)` (12 B packed) → `cmd 323(key, heap_addr, size)` → `cmd 324(key, handle)` (12 B packed) works cleanly across every reload.
- **Verified live:** `cmd 321 = 0`, `cmd 101 = 0`, `cmd 323 = 0`, `cmd 241 (PL 512x160 fam=1) = 0`, `uqs cmd 3/1/11 = 0`.

### 2. `IUserQuickSession::OpenDisplay` (12 B Packed) & `PresentLayer` Live
- `uqs cmd 101` (`OpenDisplay`) expects **3 words (12 B)** `{ u64 name, u32 notif_idx }` (`__attribute__((packed))`); trailing struct padding (16 B) returns `0xf601` (`InvalidSize`).
- Once packed, `OpenDisplay`, `CreateLayer`, `AttachLayer`, `SelectLayer`, and `PresentLayer` all returned `0x00000000` on `"overlay"`, `"#ovl0"`, and `"test"`.

### 3. Display Routing via `vi2:m2` Selector `0x8001`
- Hardware plane table (`0x387b68`, stride `0xA8`): `disp@0` ← `screen0` (`default`), `disp@1` ← `screen1` (`overlay`/`overlay1`), `disp@2` ← `screen2` (`overlay0`/`overlay2`/`test`).
- At idle, `am` (`vi2:m2` selector `0x1`) leaves `screen1`/`screen2`/`#depovl0` unrouted (`PresentLayer` returns `avail = 0xfffffffe → 0xfffffffc` without releasing slot 0).
- `vi2:m2` screen permission table (`0x38a900`, stride `0x38`) grants selector **`0x8001`** (priority `-31` in `0x11ed20`, highest in the system, and openable with `rc = 0`) access to `screen0`, `screen1`, `screen2`, and `#depovl0`:
  - `cmd 521` (`0x219 - 0x10`, 24 B): `{ u64 screen_name, u64 display_name, u64 endpoint_name }` — route `screen0 -> ("default","default")`, `screen1 -> ("overlay","default")`, `screen2 -> ("test","default")`.
  - `cmd 526` (`0x21e - 0x10`, 4 B): `{ u8 mode, u8 pad[3] }` — `mode = 2` enables the session, `mode = 1` disables it and restores `am`'s routing.
