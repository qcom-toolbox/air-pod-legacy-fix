// Copyright (C) 2026 qcom-toolbox
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This program is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free Software
// Foundation, either version 3 of the License, or (at your option) any later
// version. See the LICENSE file for details.
//
// Pod Revive — makes new AirPods (AirPods 4 etc.) work on 32-bit iOS 9 (BTServer).
//
// Three fixes in BTServer, the iOS 9 Bluetooth daemon:
//  1. RTP timestamps: iOS 9 stamps A2DP media packets in milliseconds instead of
//     audio samples. Modern AirPods schedule playback from these, stay silent,
//     send Pause after ~3 s and drop off the air. We rewrite them as sample counts.
//  2. AT+XAPL: the AirPods ask "are you an Apple device?" over hands-free; iOS 9
//     says "+XAPL=iPhone,15" and the AirPods drop hands-free after 10 s waiting for
//     features it can't provide. We answer ERROR like a basic phone.
//  3. AAC timestamps get the same fix (1024 samples per frame). Creating
//     /var/mobile/Library/Preferences/PodRevive-sbc forces SBC instead.
// The codec picker and media-send hooks use fixed addresses, guarded by an exact prologue-byte check so
// unknown builds are left alone; fix 2 is a version-independent string patch.
//
// Optional mode file /var/mobile/Library/Preferences/PodRevive.txt:
//   basic  (default) – AT+XAPL / AT+IPHONEACCEV unknown → phone answers ERROR.
//   <N>              – answer as an iPhone with feature bits N (2 = battery only).
//   off              – no XAPL change (other fixes still apply).

#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <syslog.h>
#include <unistd.h>
#include <dlfcn.h>

#define LOG_PATH "/var/mobile/Library/Logs/PodRevive.log"
#define LOG(...) do { \
    syslog(LOG_WARNING, "PodRevive: " __VA_ARGS__); \
    FILE *lf = fopen(LOG_PATH, "a"); \
    if (lf) { fprintf(lf, "[%d] ", getpid()); fprintf(lf, __VA_ARGS__); fputc('\n', lf); fclose(lf); } \
} while (0)

static void *find_bytes(const char *hay, size_t hlen, const char *needle, size_t nlen) {
    if (nlen == 0 || hlen < nlen) return NULL;
    for (size_t i = 0; i + nlen <= hlen; i++)
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0) return (void *)(hay + i);
    return NULL;
}

static int write_bytes(void *dst, const void *src, size_t len) {
    vm_address_t page = (vm_address_t)dst & ~(vm_address_t)(PAGE_SIZE - 1);
    vm_size_t size = ((vm_address_t)dst + len) - page;
    kern_return_t kr = vm_protect(mach_task_self(), page, size, FALSE,
                                  VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
    if (kr != KERN_SUCCESS) { LOG("vm_protect RW failed: %d", kr); return 0; }
    memcpy(dst, src, len);
    vm_protect(mach_task_self(), page, size, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
    return 1;
}

// Replace every exact occurrence of `from` (len bytes) with `to` (same len) in the image.
static int patch_all(const char *base, size_t len, const char *from, const char *to, size_t n) {
    int count = 0;
    const char *p = base, *end = base + len;
    char *hit;
    while ((hit = find_bytes(p, end - p, from, n))) {
        if (write_bytes(hit, to, n)) count++;
        p = hit + n;
    }
    return count;
}

static void text_segment(const char **base, size_t *len) {
    const struct mach_header *mh = _dyld_get_image_header(0);
    intptr_t slide = _dyld_get_image_vmaddr_slide(0);
    *base = NULL; *len = 0;
    const char *cmd = (const char *)mh + (mh->magic == MH_MAGIC_64 ? sizeof(struct mach_header_64)
                                                                   : sizeof(struct mach_header));
    for (uint32_t i = 0; i < mh->ncmds; i++) {
        const struct load_command *lc = (const struct load_command *)cmd;
        if (lc->cmd == LC_SEGMENT) {
            const struct segment_command *sc = (const void *)lc;
            if (!strcmp(sc->segname, "__TEXT")) { *base = (const char *)(sc->vmaddr + slide); *len = sc->vmsize; return; }
        }
#ifdef LC_SEGMENT_64
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *sc = (const void *)lc;
            if (!strcmp(sc->segname, "__TEXT")) { *base = (const char *)(sc->vmaddr + slide); *len = sc->vmsize; return; }
        }
#endif
        cmd += lc->cmdsize;
    }
}

// ---- Force SBC -------------------------------------------------------------
// Old iOS streams AAC that new AirPods can't decode (silence or garbled audio,
// then the AirPods drop off the air). Basic phones only do SBC, so do that too.
// A2dpStreamConfig's codec picker returns 2 (AAC), 0xff (vendor) or 0 (SBC).
// Located by exact prologue bytes, so other builds are left alone.

#include <substrate.h>

struct codec_site { uintptr_t vmaddr; unsigned char prologue[12]; };
static const struct codec_site kSites[] = {
    // iOS 9.3.5 (13G36) BTServer armv7, MobileBluetooth-99.1
    { 0xb9c68, { 0x90,0xb5,0x01,0xaf,0x04,0x46,0x94,0xf8,0xb4,0x00,0x00,0x28 } },
};

static int g_allow_aac = 1;   // off if /var/mobile/Library/Preferences/PodRevive-sbc exists
static uint8_t (*orig_pick_codec)(void *self);
static uint8_t hook_pick_codec(void *self) {
    uint8_t codec = orig_pick_codec(self);
    if (codec == 2 && g_allow_aac) {
        static int logged;
        if (!logged) { logged = 1; LOG("codec picker chose AAC, keeping AAC"); }
        return codec;
    }
    if (codec == 2) {
        static int logged;
        if (!logged) { logged = 1; LOG("codec picker chose AAC, using SBC instead"); }
        return 0;
    }
    return codec;
}

// ---- Fix RTP timestamps ----------------------------------------------------
// iOS 9 BTServer writes media RTP timestamps in milliseconds (internal µs clock
// / 1000). A2DP expects sample counts; modern AirPods schedule playback from
// them, hear ~1/44 speed time, go silent, pause and drop off. Rewrite them.
// AVDTP media send: (uint16 handle, media_hdr *h); h[0..11] = RTP header,
// h[12] = SBC frame count, *(u32*)(h+0x18) = payload len, *(u8**)(h+0x1c) = payload.

static const struct codec_site kSendSites[] = {
    // iOS 9.3.5 (13G36) BTServer armv7
    { 0x266a4, { 0xf0,0xb5,0x03,0xaf,0x2d,0xe9,0x00,0x05,0x82,0xb0,0x0c,0x46 } },
};

static int (*orig_media_send)(unsigned handle, uint8_t *h);
static uint16_t g_last_seq; static uint32_t g_last_ts; static int g_have_ts; static int g_logged;

static void put_ts(uint8_t *h, uint32_t samples) {
    static uint32_t next_ts;
    uint16_t seq = (uint16_t)(h[2] << 8 | h[3]);
    uint32_t ts;
    if (g_have_ts && seq == g_last_seq) {
        ts = g_last_ts;                          // retry of the same packet
    } else {
        ts = next_ts;                            // this packet starts here
        next_ts += samples;                      // next one starts after our samples
        g_have_ts = 1;
    }
    g_last_seq = seq; g_last_ts = ts;
    h[4] = ts >> 24; h[5] = ts >> 16; h[6] = ts >> 8; h[7] = ts;
}

static int hook_media_send(unsigned handle, uint8_t *h) {
    if (!h || (h[0] & 0xc0) != 0x80) return orig_media_send(handle, h);
    const uint8_t *data = *(const uint8_t **)(h + 0x1c);
    uint32_t len = *(const uint32_t *)(h + 0x18);
    if (data && len >= 4 && data[0] == 0x9c) {               // SBC
        unsigned blocks = 4 * (((data[1] >> 4) & 3) + 1);
        unsigned subbands = (data[1] & 1) ? 8 : 4;
        unsigned frames = h[12] & 0x0f;
        put_ts(h, frames * blocks * subbands);
        if (!g_logged) { g_logged = 1; LOG("RTP fix active: %u samples/packet", frames * blocks * subbands); }
    } else if (data && len > 0) {                            // AAC (LATM): 1024 samples per frame
        put_ts(h, 1024);
        if (!g_logged) { g_logged = 1; LOG("RTP fix active (AAC): 1024 samples/packet"); }
    }
    return orig_media_send(handle, h);
}

static void fix_rtp(void) {
    intptr_t slide = _dyld_get_image_vmaddr_slide(0);
    for (size_t i = 0; i < sizeof kSendSites / sizeof kSendSites[0]; i++) {
        unsigned char *fn = (unsigned char *)(kSendSites[i].vmaddr + slide);
        if (memcmp(fn, kSendSites[i].prologue, sizeof kSendSites[i].prologue) != 0) continue;
        MSHookFunction((void *)((uintptr_t)fn | 1), (void *)hook_media_send, (void **)&orig_media_send);
        LOG("RTP timestamp hook installed at 0x%lx", (unsigned long)kSendSites[i].vmaddr);
        return;
    }
    LOG("RTP fix: no known BTServer build matched");
}

static void force_sbc(void) {
    intptr_t slide = _dyld_get_image_vmaddr_slide(0);
    for (size_t i = 0; i < sizeof kSites / sizeof kSites[0]; i++) {
        unsigned char *fn = (unsigned char *)(kSites[i].vmaddr + slide);
        if (memcmp(fn, kSites[i].prologue, sizeof kSites[i].prologue) != 0) continue;
        MSHookFunction((void *)((uintptr_t)fn | 1), (void *)hook_pick_codec, (void **)&orig_pick_codec);
        LOG("codec hook installed at 0x%lx (%s)", (unsigned long)kSites[i].vmaddr, g_allow_aac ? "AAC allowed" : "forcing SBC");
        return;
    }
    LOG("codec hook: no known BTServer build matched");
}

__attribute__((constructor)) static void init(void) {
    LOG("loaded into %s", getprogname());

    // cynject dlclose()s the library after its constructor runs; pin ourselves
    // so the hook target stays mapped.
    Dl_info info;
    if (dladdr((void *)&init, &info) && info.dli_fname) {
        void *self = dlopen(info.dli_fname, RTLD_NOW | RTLD_NODELETE);
        LOG("pinned %s: %s", info.dli_fname, self ? "ok" : dlerror());
    }
    char mode[32] = "basic";
    FILE *f = fopen("/var/mobile/Library/Preferences/PodRevive.txt", "r");
    if (f) {
        if (fgets(mode, sizeof mode, f)) mode[strcspn(mode, " \r\n")] = 0;
        fclose(f);
    }
    g_allow_aac = access("/var/mobile/Library/Preferences/PodRevive-sbc", F_OK) != 0;
    if (!strcmp(getprogname(), "BTServer")) { force_sbc(); fix_rtp(); }

    if (!strcmp(mode, "off")) { LOG("XAPL mode off, handshake left as is"); return; }

    const char *base; size_t len;
    text_segment(&base, &len);
    if (!base) { LOG("no __TEXT segment"); return; }

    if (!strcmp(mode, "basic")) {
        // AT command table entries (NUL-delimited). Renaming them makes the
        // commands unknown, so the hands-free stack replies ERROR.
        int a = patch_all(base, len, "\0+XAPL\0", "\0+XAPQ\0", 7);
        int b = patch_all(base, len, "\0+IPHONEACCEV\0", "\0+IPHONEACCEQ\0", 14);
        LOG("basic-phone mode: patched XAPL=%d IPHONEACCEV=%d", a, b);
        return;
    }

    // Numeric mode: rewrite "+XAPL=iPhone,<digits>" replies to the chosen bits.
    long bits = strtol(mode, NULL, 10);
    const char *prefix = "+XAPL=iPhone,";
    size_t plen = strlen(prefix);
    int n = 0;
    const char *p = base, *end = base + len;
    char *hit;
    while ((hit = find_bytes(p, end - p, prefix, plen))) {
        char *digits = hit + plen;
        size_t dl = 0;
        while (digits + dl < end && digits[dl] >= '0' && digits[dl] <= '9') dl++;
        if (dl && digits[dl] == 0) {
            char buf[8] = {0};
            snprintf(buf, sizeof buf, "%ld", bits);
            if (strlen(buf) <= dl) {
                char repl[8] = {0};
                memcpy(repl, buf, strlen(buf)); // pad remainder with NULs
                if (write_bytes(digits, repl, dl)) n++;
            }
        }
        p = digits + dl;
    }
    LOG("iPhone,%ld mode: patched %d reply strings", bits, n);
}
