// SPDX-License-Identifier: MIT
/* Run on an x86-64 Linux host from the repository root:
 * gcc -O2 -ffreestanding -ffunction-sections -fdata-sections -Iinclude -Isrc -Ilib \
 *     tests/host/hda_vref.c -Wl,--gc-sections -o /tmp/hda-vref-test && /tmp/hda-vref-test
 * Include the driver to exercise its private selectors without exposing a kernel
 * API. The linker drops unused hardware paths; no HDA device is accessed.
 */
#include "../../src/drivers/Audio/hda.c"

int main(void) {
    /* Raw GET_PARAMETER(pin caps) and expected SET_PIN_CTL payloads are
     * independent HDA wire values, not expressions using the masks under test. */
    static const struct {
        uint32_t caps;
        uint64_t quirks;
        bool mic;
        uint8_t expected;
    } cases[] = {
        {0x1324, 0, true,  0x21}, /* Hi-Z + 50% + 80%, external mic */
        {0x0120, 0, true,  0x20}, /* Hi-Z only */
        {0x0220, 0, true,  0x21}, /* 50% */
        {0x0420, 0, true,  0x22}, /* ground */
        {0x0820, 0, true,  0x20}, /* reserved bit is not a bias */
        {0x1020, 0, true,  0x24}, /* 80% */
        {0x2020, 0, true,  0x25}, /* 100% */
        {0x1324, 0, false, 0x20}, /* line input: no implicit bias */
        {0x1324, AUDIO_HDA_Q_IVREF80,  true, 0x24},
        {0x1324, AUDIO_HDA_Q_IVREF100, true, 0x20}, /* unsupported override */
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct hda_widget pin = {.pincap = cases[i].caps};
        uint8_t ctl = HDA_PINCTL_IN_EN | hda_in_vref(&pin, cases[i].quirks, cases[i].mic);
        if (ctl != cases[i].expected) return (int)i + 1;
    }
    if ((HDA_PINCTL_OUT_EN | hda_out_vref(AUDIO_HDA_Q_OVREF50)) != 0x41) return 11;
    if ((HDA_PINCTL_OUT_EN | hda_out_vref(AUDIO_HDA_Q_OVREF80)) != 0x44) return 12;
    if ((HDA_PINCTL_OUT_EN | hda_out_vref(AUDIO_HDA_Q_OVREF100)) != 0x45) return 13;
    return 0;
}
