// SPDX-License-Identifier: MIT
// Runtime glue for standalone drop-in libinject overlay modules (/kaihen/modules/*.nso).
// Compiles freestanding (-nostdlib) so overlays never pull in newlib _sbrk/_impure_ptr
// and have only ONE dynamic import: weak libinjectGetApi.
#include "../../include/libinject.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// Horizon rtld stores its ModuleObject here (referenced by MOD0 in crt0.s).
__attribute__((visibility("hidden"), aligned(16)))
uint8_t libinjectModuleObject[0x400];

// Weakly imported from libinject's subsdk9. If libinject is not loaded in this
// game, rtld resolves this to NULL and the game still boots cleanly.
extern const LibInjectApi* libinjectGetApi(uint32_t abi_version) __attribute__((weak));

// Implemented by the overlay module (either libinjectModMain or ounceOverlayModMain).
// Hidden visibility ensures sibling /kaihen/modules/*.nso files never collide in rtld!
extern void libinjectModMain(const LibInjectApi* api) __attribute__((weak, visibility("hidden")));
extern void ounceOverlayModMain(const OunceOverlayApi* api) __attribute__((weak, visibility("hidden")));

__attribute__((visibility("hidden")))
void libinjectModuleInit(void) {
    if (!libinjectGetApi)
        return;
    const LibInjectApi* api = libinjectGetApi(LIBINJECT_ABI_VERSION);
    if (!api)
        return;
    if (libinjectModMain)
        libinjectModMain(api);
    else if (ounceOverlayModMain)
        ounceOverlayModMain(api);
}

// --- Minimal freestanding libc helpers (hidden so they never collide with game SDK) ---

__attribute__((visibility("hidden")))
void* memset(void* dst, int ch, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)ch;
    return dst;
}

__attribute__((visibility("hidden")))
void* memcpy(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

__attribute__((visibility("hidden")))
size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void putCh(char* out, size_t cap, size_t* pos, char c) {
    if (*pos + 1 < cap) out[*pos] = c;
    ++(*pos);
}

static void putUInt(char* out, size_t cap, size_t* pos, uint64_t v, int base, bool upper) {
    char tmp[24];
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int n = 0;
    do {
        tmp[n++] = digits[v % (uint64_t)base];
        v /= (uint64_t)base;
    } while (v && n < 24);
    while (n > 0) putCh(out, cap, pos, tmp[--n]);
}

__attribute__((visibility("hidden")))
int vsnprintf(char* out, size_t cap, const char* fmt, va_list ap) {
    size_t pos = 0;
    for (const char* p = fmt; p && *p; ++p) {
        if (*p != '%') {
            putCh(out, cap, &pos, *p);
            continue;
        }
        ++p;
        int prec = -1;
        if (*p == '.') {
            ++p;
            prec = 0;
            while (*p >= '0' && *p <= '9') {
                prec = prec * 10 + (*p - '0');
                ++p;
            }
        }
        int longs = 0;
        while (*p == 'l') { ++longs; ++p; }
        switch (*p) {
        case '%':
            putCh(out, cap, &pos, '%');
            break;
        case 's': {
            const char* s = va_arg(ap, const char*);
            if (!s) s = "(null)";
            for (size_t i = 0; s[i]; ++i) putCh(out, cap, &pos, s[i]);
            break;
        }
        case 'd':
        case 'i': {
            int64_t v = longs >= 2 ? va_arg(ap, long long)
                      : longs == 1 ? va_arg(ap, long)
                                   : va_arg(ap, int);
            if (v < 0) {
                putCh(out, cap, &pos, '-');
                putUInt(out, cap, &pos, (uint64_t)(-(v + 1)) + 1u, 10, false);
            } else {
                putUInt(out, cap, &pos, (uint64_t)v, 10, false);
            }
            break;
        }
        case 'u': {
            uint64_t v = longs >= 2 ? va_arg(ap, unsigned long long)
                       : longs == 1 ? va_arg(ap, unsigned long)
                                    : va_arg(ap, unsigned int);
            putUInt(out, cap, &pos, v, 10, false);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t v = longs >= 2 ? va_arg(ap, unsigned long long)
                       : longs == 1 ? va_arg(ap, unsigned long)
                                    : va_arg(ap, unsigned int);
            putUInt(out, cap, &pos, v, 16, *p == 'X');
            break;
        }
        case 'f': {
            double dv = va_arg(ap, double);
            if (dv < 0.0) {
                putCh(out, cap, &pos, '-');
                dv = -dv;
            }
            const int d = (prec < 0) ? 2 : (prec > 6 ? 6 : prec);
            uint64_t scale = 1;
            for (int i = 0; i < d; ++i) scale *= 10u;
            const uint64_t scaled = (uint64_t)(dv * (double)scale + 0.5);
            putUInt(out, cap, &pos, scaled / scale, 10, false);
            if (d > 0) {
                putCh(out, cap, &pos, '.');
                uint64_t frac = scaled % scale;
                uint64_t div = scale / 10u;
                for (int i = 0; i < d; ++i) {
                    putCh(out, cap, &pos, (char)('0' + (frac / div) % 10u));
                    div = div > 1u ? div / 10u : 1u;
                }
            }
            break;
        }
        default:
            putCh(out, cap, &pos, '%');
            if (*p) putCh(out, cap, &pos, *p);
            break;
        }
    }
    if (cap > 0)
        out[pos < cap ? pos : (cap - 1)] = '\0';
    return (int)pos;
}

__attribute__((visibility("hidden")))
int snprintf(char* out, size_t cap, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return n;
}
