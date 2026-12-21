#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the HDA output-mode regression with mocked codec I/O."""
import os
import tempfile
from pathlib import Path
import subprocess as sp
path='src/drivers/Audio/hda.c'
def fn(src,sig):
    start=src.index(sig)
    return src[start:src.index('\n}',start)+2]
preamble=r'''
#include <stdio.h>
#include <string.h>
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#include "hda.h"
#define LOG_INFO(...) ((void)0)
static int present, pin_writes, sense_reads;
static uint16_t speaker_ctl;
static bool speaker_eapd;
static struct hda_widget *hda_widget_get(struct hda_codec_dev *d, uint8_t n) {
    for(int i=0;i<d->widget_count;i++) if(d->widgets[i].nid==n) return &d->widgets[i];
    return 0;
}
static uint8_t hda_out_vref(uint64_t f) {(void)f;return 0;}
static bool hda_jack_confirmed(struct hda_codec_dev *d, uint8_t n) {
    d->jack_sense_count=1; d->jack_sense_nid[0]=n; d->jack_sense_state[0]=present;
    ++sense_reads; return present;
}
static uint32_t hda_verb(struct hda_codec_dev *d, uint8_t n, uint16_t v, uint16_t p) {
    (void)d;
    if(n==0x14 && v==HDA_VERB_SET_PIN_CTL) {speaker_ctl=p; ++pin_writes;}
    return 0;
}
static void hda_set_eapd(struct hda_codec_dev *d, struct hda_widget *w, bool on) {
    (void)d; if(w && w->nid==0x14) speaker_eapd=on;
}
#define CHECK(c) do { if(!(c)) { fprintf(stderr,"FAIL: %s\n", #c); return 1; } } while(0)
'''
main=r'''
int main(void) {
    struct hda_codec_dev d={0};
    struct hda_widget w[2]={{0}};
    w[0].nid=0x14; w[1].nid=0x15;
    d.widgets=w; d.widget_count=2; d.adev.priv=&d; d.hp_present=-1;
    d.dacs[0]=2; d.dac_count=1; d.out_count=2;
    d.outs[0].pin=0x14; d.outs[0].device=HDA_DEV_SPEAKER;
    d.outs[1].pin=0x15; d.outs[1].device=HDA_DEV_HP_OUT; d.outs[1].jack_sense=1;
    d.outs[1].path.len=2; d.outs[1].path.nodes[0]=0x15; d.outs[1].path.nodes[1]=2;
#ifdef HAS_DIAG
    CHECK(!strcmp(hda_output_jack_status(&d,&d.outs[1]),"not sampled"));
#endif
    present=1;
    hda_automute(&d);
    CHECK(d.hp_present==1 && !d.outs[0].enabled && !speaker_ctl && !speaker_eapd);
    CHECK(hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_ALL)==AUDIO_OK);
    CHECK(d.outs[0].enabled && (speaker_ctl&HDA_PINCTL_OUT_EN) && speaker_eapd);
    int reads=sense_reads;
    hda_automute(&d);
    CHECK(sense_reads==reads);
#ifdef HAS_DIAG
    CHECK(!strcmp(hda_output_jack_status(&d,&d.outs[1]),"not polled in all mode"));
    CHECK(sense_reads==reads);
#endif
    CHECK(hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_AUTO)==AUDIO_OK);
    CHECK(d.hp_present==1 && !d.outs[0].enabled && !speaker_ctl && !speaker_eapd);
#ifdef HAS_DIAG
    CHECK(!strcmp(hda_output_jack_status(&d,&d.outs[1]),"plugged"));
#endif
    int writes=pin_writes;
    hda_automute(&d);
    CHECK(writes==pin_writes);
    present=0;
    hda_automute(&d);
    CHECK(d.hp_present==0 && d.outs[0].enabled && speaker_eapd);
#ifdef HAS_DIAG
    CHECK(!strcmp(hda_output_jack_status(&d,&d.outs[1]),"unplugged"));
#endif
    hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_ALL);
    hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_AUTO);
    CHECK(d.hp_present==0 && d.outs[0].enabled && (speaker_ctl&HDA_PINCTL_OUT_EN));
    hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_ALL);
    present=1;
    hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_AUTO);
    CHECK(d.hp_present==1 && !d.outs[0].enabled);
    d.quirks.flags=AUDIO_HDA_Q_NO_AUTOMUTE;
    hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_ALL);
    hda_dev_set_output_mode(&d.adev,AUDIO_OUT_MODE_AUTO);
    CHECK(d.outs[0].enabled && speaker_eapd);
#ifdef HAS_DIAG
    CHECK(!strcmp(hda_output_jack_status(&d,&d.outs[1]),"automute disabled"));
#endif
    puts("unchanged-plug ALL->AUTO, unchanged unplugged, changed plug, polling, cached diagnostic and quirks pass");
    return 0;
}
'''

os.chdir(Path(__file__).resolve().parents[2])
signatures = [
    'static bool hda_output_path_active(', 'static void hda_automute(',
    'static int hda_dev_set_output_mode(', 'static const char *hda_output_jack_status(',
]
source = preamble + '\n'.join(fn(Path(path).read_text(), sig) for sig in signatures) + main
with tempfile.TemporaryDirectory() as work:
    binary = str(Path(work) / 'hda-jack-mode')
    sp.run([os.environ.get('CC', 'cc'), '-Wall', '-Wextra', '-Werror', '-Isrc/drivers/Audio',
            '-idirafter', 'src', '-idirafter', 'include', '-idirafter', 'lib', '-DHAS_DIAG',
            '-x', 'c', '-', '-o', binary], input=source, text=True, check=True)
    sp.run([binary], check=True)
