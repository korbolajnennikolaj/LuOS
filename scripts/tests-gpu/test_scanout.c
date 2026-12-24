/* SPDX-License-Identifier: MIT */
/* Test real Limine framebuffer claim/copy/restore/retarget code against
 * padded in-memory framebuffers; only privileged IRQ/logging is replaced. */
#include <assert.h>
#include <stdio.h>
#include "host_irq.h"
#include "drivers/Video/limine_video_driver.c"

void logger_printf(enum logger_level_t level, const char *caller, const char *format, ...) {
    (void)level; (void)caller; (void)format;
}

#define W 64
#define H 64
#define P (W + 4)
static _Alignas(16) uint32_t first[P * H];
static _Alignas(16) uint32_t second[P * H];
static uint32_t original[P * H], expected[P * H];

int main(void) {
    uint64_t cookie = 123, other = 123;
    uint32_t width = 0, height = 0, damage[4];
    assert(limine_video_claim_scanout(&cookie, &width, &height) == LIMINE_SCANOUT_UNAVAILABLE);
    assert(cookie == 0);
    assert(limine_video_attach(first, W, H, P * 4));
    assert(limine_video_take_damage(damage));
    for (unsigned i = 0; i < P * H; ++i) first[i] = 0x7f000000u + i;
    memcpy(original, first, sizeof(first));
    assert(limine_video_claim_scanout(&cookie, &width, &height) == LIMINE_SCANOUT_OK);
    assert(cookie && width == W && height == H);
    assert(limine_video_scanout_alive(cookie));
    assert(limine_video_claim_scanout(&other, &width, &height) == LIMINE_SCANOUT_BUSY && other == 0);
    assert(limine_video_blit_row(0, 0, (const uint8_t *)original, 1, 1) == 1);
    uint8_t *console = NULL;
    assert(limine_video_fb_info(&console, NULL, NULL, NULL));
    assert(console != (uint8_t *)first && memcmp(console, original, sizeof(first)) == 0);

    /* RGBA input with padded stride and bottom-up rows. */
    const uint32_t src[] = {0xff332211, 0xff665544, 0xdeadbeef, 0xff998877, 0xffccbbaa, 0xdeadcafe};
    memcpy(expected, original, sizeof(first));
    expected[0] = 0xff778899; expected[1] = 0xffaabbcc;
    expected[P] = 0xff112233; expected[P + 1] = 0xff445566;
    assert(!limine_video_present_pixels(cookie, src, 2, 2, 1, false, true));
    assert(!limine_video_present_pixels(cookie + 1, src, 2, 2, 3, false, true));
    assert(!limine_video_present_pixels(cookie, src, W + 1, 2, W + 1, false, true));
    assert(memcmp(first, original, sizeof(first)) == 0);
    assert(limine_video_present_pixels(cookie, src, 2, 2, 3, false, true));
    assert(memcmp(first, expected, sizeof(first)) == 0);
    assert(limine_video_take_damage(damage) && damage[0] == 0 && damage[1] == 0 && damage[2] == 2 && damage[3] == 2);

    /* BGRA direct and top-down with stride. */
    expected[0] = src[0]; expected[1] = src[1]; expected[P] = src[3]; expected[P + 1] = src[4];
    assert(limine_video_present_pixels(cookie, src, 2, 2, 3, true, false));
    assert(memcmp(first, expected, sizeof(first)) == 0);
    /* Existing wrapper with packed rows, bottom-up. */
    const uint32_t packed[] = {1, 2, 3, 4};
    expected[0] = 3; expected[1] = 4; expected[P] = 1; expected[P + 1] = 2;
    assert(limine_video_present_bgra(cookie, packed, 2, 2, true));
    assert(memcmp(first, expected, sizeof(first)) == 0);

    /* Real terminal drawing clears the diverted console, not scanout. */
    cursor_enabled = false;
    limine_video_clear(0xff55aa33);
    assert(memcmp(first, expected, sizeof(first)) == 0);
    memcpy(original, console, sizeof(first));
    assert(original[0] == 0xff55aa33 && original[W] == 0xff55aa33);
    limine_video_release_scanout(cookie + 1);
    assert(limine_video_scanout_alive(cookie));
    limine_video_release_scanout(cookie);
    assert(!limine_video_scanout_alive(cookie));
    assert(memcmp(first, original, sizeof(first)) == 0);
    assert(limine_video_fb_info(&console, NULL, NULL, NULL) && console == (uint8_t *)first);
    assert(limine_video_take_damage(damage) && damage[2] == W && damage[3] == H);
    assert(!limine_video_present_pixels(cookie, src, 2, 2, 3, true, false));

    /* Retarget invalidates old token. Neither stale copy nor stale release
     * may alter the new owner or either old/new framebuffer. */
    assert(limine_video_claim_scanout(&cookie, &width, &height) == LIMINE_SCANOUT_OK);
    assert(limine_video_present_bgra(cookie, packed, 2, 2, false));
    memcpy(expected, first, sizeof(first));
    assert(limine_video_attach(second, W, H, P * 4));
    assert(!limine_video_scanout_alive(cookie));
    assert(limine_video_claim_scanout(&other, &width, &height) == LIMINE_SCANOUT_OK && other != cookie);
    memcpy(original, second, sizeof(second));
    assert(!limine_video_present_bgra(cookie, packed, 2, 2, false));
    limine_video_release_scanout(cookie);
    assert(limine_video_scanout_alive(other));
    assert(memcmp(first, expected, sizeof(first)) == 0);
    assert(memcmp(second, original, sizeof(second)) == 0);
    limine_video_release_scanout(other);

    video_headless = true;
    assert(limine_video_claim_scanout(&cookie, &width, &height) == LIMINE_SCANOUT_UNAVAILABLE && cookie == 0);
    video_headless = false;
    scanout_serial = UINT64_MAX;
    assert(limine_video_claim_scanout(&cookie, &width, &height) == LIMINE_SCANOUT_UNAVAILABLE && cookie == 0);
    puts("PASS scanout claim, padded RGBA/BGRA, restore, stale retarget, unavailable");
    return 0;
}
