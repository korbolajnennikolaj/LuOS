// SPDX-License-Identifier: MIT
/* Run on an x86-64 Linux host from the repository root:
 * gcc -O2 -ffreestanding -ffunction-sections -fdata-sections -Iinclude -Isrc -Ilib \
 *     tests/host/hda_redmibook_route.c -Wl,--gc-sections -o /tmp/hda-route-test && /tmp/hda-route-test
 * The linker drops unused hardware paths; no HDA device is accessed.
 */
#include "../../src/drivers/Audio/hda.c"

static struct hda_widget widgets[8] = {
    [0] = {.nid = 0x10, .type = HDA_WIDGET_AUDIO_OUT, .caps = HDA_WCAP_STEREO, .pcm_caps = 0x540, .stream_fmts = 1},
    [1] = {.nid = 0x11, .type = HDA_WIDGET_AUDIO_OUT, .caps = HDA_WCAP_STEREO, .pcm_caps = 0x540, .stream_fmts = 1},
    [6] = {.nid = 0x16, .type = HDA_WIDGET_PIN, .config = 0x03211040, .conn_count = 2, .conns = {0x10, 0x11}},
    [7] = {.nid = 0x17, .type = HDA_WIDGET_PIN, .config = 0x91170110, .conn_count = 2, .conns = {0x10, 0x11}},
};

static struct hda_codec_dev codec = {
    .vendor_id = 0x14f11f86u, .subsystem = 0x1d722209u, .first_nid = 0x10,
    .widget_count = sizeof(widgets) / sizeof(widgets[0]), .widgets = widgets,
};

int main(void) {
    struct hda_path path;
    struct hda_widget *hp = &widgets[6], *speaker = &widgets[7];

    const uint8_t hdac = hda_redmibook_preferred_dac(&codec, hp);
    if (hdac != 0x10 || !hda_find_path(&codec, hp->nid, HDA_TARGET_DAC, hdac, false, &path) ||
        path.len != 2 || path.nodes[1] != 0x10 || path.idx[0] != 0) return 1;

    const uint8_t sdac = hda_redmibook_preferred_dac(&codec, speaker);
    if (sdac != 0x11 || !hda_find_path(&codec, speaker->nid, HDA_TARGET_DAC, sdac, false, &path) ||
        path.len != 2 || path.nodes[1] != 0x11 || path.idx[0] != 1) return 2;

    codec.subsystem = 0x1d722208u;
    if (hda_redmibook_preferred_dac(&codec, speaker) != 0 ||
        !hda_find_path(&codec, speaker->nid, HDA_TARGET_DAC, 0, false, &path) ||
        path.len != 2 || path.nodes[1] != 0x10) return 3;
    codec.subsystem = 0x1d722209u;

    widgets[1].pcm_caps ^= 1;
    if (hda_redmibook_preferred_dac(&codec, speaker) != 0) return 4;
    widgets[1].pcm_caps ^= 1;

    widgets[1].caps |= HDA_WCAP_DIGITAL;
    if (hda_redmibook_preferred_dac(&codec, speaker) != 0) return 5;
    widgets[1].caps &= ~HDA_WCAP_DIGITAL;

    speaker->conn_count = 1;
    if (hda_find_path(&codec, speaker->nid, HDA_TARGET_DAC, sdac, false, &path) ||
        !hda_find_path(&codec, speaker->nid, HDA_TARGET_DAC, 0, false, &path) ||
        path.len != 2 || path.nodes[1] != 0x10) return 6;
    return 0;
}
