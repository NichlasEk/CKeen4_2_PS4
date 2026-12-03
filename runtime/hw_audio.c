#include "hw_audio.h"
#include "hw_pit_kbd.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/*
 * Clean-room lightweight OPL2 (YM3812) + PC Speaker synthesizer at 48 kHz stereo S16.
 * Implements AdLib detection timers (port 0x388), 9 2-operator FM/additive channels,
 * 4 OPL2 waveforms, ADSR envelopes, and PC Speaker square-wave fallback.
 */

enum {
    ENV_OFF = 0,
    ENV_ATTACK,
    ENV_DECAY,
    ENV_SUSTAIN,
    ENV_RELEASE
};

typedef struct {
    double phase;
    double env;        /* 0.0 .. 1.0 */
    int env_state;
    uint8_t mult;
    uint8_t tl;        /* Total level 0..63 (attenuation) */
    uint8_t ar, dr, sl, rr;
    uint8_t ws;        /* Waveform select 0..3 */
    bool eg_typ;       /* Sustaining sound */
    double prev_out[2];
} OplOp;

typedef struct {
    OplOp op[2];       /* 0 = modulator, 1 = carrier */
    uint16_t fnum;     /* 10-bit F-Number */
    uint8_t block;     /* 3-bit octave */
    bool key_on;
    uint8_t fb;        /* Feedback 0..7 */
    bool cnt;          /* 0 = FM, 1 = additive */
} OplChan;

/* OPL2 slot offset -> (channel 0..8, op 0=mod/1=car) */
static const int8_t kSlotToChan[32] = {
    0, 1, 2, 0, 1, 2, -1, -1,
    3, 4, 5, 3, 4, 5, -1, -1,
    6, 7, 8, 6, 7, 8, -1, -1,
    -1,-1,-1,-1,-1,-1,-1,-1
};
static const int8_t kSlotToOp[32] = {
    0, 0, 0, 1, 1, 1, -1, -1,
    0, 0, 0, 1, 1, 1, -1, -1,
    0, 0, 0, 1, 1, 1, -1, -1,
    -1,-1,-1,-1,-1,-1,-1,-1
};
static const double kMultTable[16] = {
    0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0,
    8.0, 9.0, 10.0, 10.0, 12.0, 12.0, 15.0, 15.0
};

static OplChan g_ch[9];
static uint8_t g_opl_addr = 0;
static uint8_t g_opl_reg[256];
static uint8_t g_opl_status = 0;
static bool g_opl_wf_enable = false;
static uint32_t g_opl_write_count = 0;
static uint32_t g_opl_keyon_count = 0;

uint32_t audio_get_opl_writes(void) { return g_opl_write_count; }
uint32_t audio_get_opl_keyons(void) { return g_opl_keyon_count; }

/* PC Speaker */
static bool g_spk_on = false;
static double g_spk_phase = 0.0;

void audio_init(void) {
    memset(g_ch, 0, sizeof(g_ch));
    memset(g_opl_reg, 0, sizeof(g_opl_reg));
    g_opl_addr = 0;
    g_opl_status = 0;
    g_opl_wf_enable = false;
    g_spk_on = false;
    g_spk_phase = 0.0;
}

void audio_shutdown(void) {
    g_spk_on = false;
}

uint8_t audio_opl_in8(uint16_t port) {
    if (port == 0x0388) {
        return g_opl_status;
    }
    return 0xFF;
}

void audio_opl_out8(uint16_t port, uint8_t val) {
    if (port == 0x0388) {
        g_opl_addr = val;
        return;
    }
    if (port != 0x0389) return;
    g_opl_write_count++;

    uint8_t reg = g_opl_addr;
    g_opl_reg[reg] = val;

    if (reg == 0x01) {
        g_opl_wf_enable = (val & 0x20u) != 0;
        return;
    }
    if (reg == 0x04) {
        /* Timer control (critical for SD_DetectAdLib!) */
        if (val & 0x80u) {
            g_opl_status = 0x00;
        } else {
            if ((val & 0x01u) && !(val & 0x40u)) g_opl_status |= 0xC0u; /* Timer 1 expired + IRQ */
            if ((val & 0x02u) && !(val & 0x20u)) g_opl_status |= 0xA0u; /* Timer 2 expired + IRQ */
        }
        return;
    }

    if (reg >= 0x20 && reg <= 0xF5) {
        uint8_t base = reg & 0xE0u;
        uint8_t slot = reg & 0x1Fu;
        if (base == 0x20 || base == 0x40 || base == 0x60 || base == 0x80 || base == 0xE0) {
            int8_t ch = kSlotToChan[slot];
            int8_t opi = kSlotToOp[slot];
            if (ch < 0 || opi < 0) return;
            OplOp *o = &g_ch[ch].op[opi];
            if (base == 0x20) {
                o->eg_typ = (val & 0x20u) != 0;
                o->mult = val & 0x0Fu;
            } else if (base == 0x40) {
                o->tl = val & 0x3Fu;
            } else if (base == 0x60) {
                o->ar = (val >> 4) & 0x0Fu;
                o->dr = val & 0x0Fu;
            } else if (base == 0x80) {
                o->sl = (val >> 4) & 0x0Fu;
                o->rr = val & 0x0Fu;
            } else if (base == 0xE0) {
                o->ws = g_opl_wf_enable ? (val & 0x03u) : 0;
            }
            return;
        }
        if (reg >= 0xA0 && reg <= 0xA8) {
            int ch = reg - 0xA0;
            g_ch[ch].fnum = (g_ch[ch].fnum & 0x0300u) | val;
            return;
        }
        if (reg >= 0xB0 && reg <= 0xB8) {
            int ch = reg - 0xB0;
            g_ch[ch].fnum = (g_ch[ch].fnum & 0x00FFu) | (((uint16_t)(val & 0x03u)) << 8);
            g_ch[ch].block = (val >> 2) & 0x07u;
            bool new_on = (val & 0x20u) != 0;
            if (new_on && !g_ch[ch].key_on) {
                g_opl_keyon_count++;
                for (int i = 0; i < 2; i++) {
                    g_ch[ch].op[i].env_state = ENV_ATTACK;
                    g_ch[ch].op[i].phase = 0.0;
                }
            } else if (!new_on && g_ch[ch].key_on) {
                for (int i = 0; i < 2; i++) {
                    if (g_ch[ch].op[i].env_state != ENV_OFF) {
                        g_ch[ch].op[i].env_state = ENV_RELEASE;
                    }
                }
            }
            g_ch[ch].key_on = new_on;
            return;
        }
        if (reg >= 0xC0 && reg <= 0xC8) {
            int ch = reg - 0xC0;
            g_ch[ch].fb = (val >> 1) & 0x07u;
            g_ch[ch].cnt = (val & 0x01u) != 0;
            return;
        }
    }
}

void audio_speaker_out61(uint8_t val) {
    g_spk_on = (val & 0x03u) == 0x03u;
}

static inline double opl_wave(double ph, uint8_t ws) {
    /* ph in [0, 1) */
    ph -= floor(ph);
    switch (ws & 3u) {
    case 0: return sin(ph * 2.0 * M_PI);
    case 1: return (ph < 0.5) ? sin(ph * 2.0 * M_PI) : 0.0;
    case 2: return fabs(sin(ph * 2.0 * M_PI));
    case 3: return (ph < 0.25 || (ph >= 0.5 && ph < 0.75)) ? fabs(sin(ph * 2.0 * M_PI)) : 0.0;
    }
    return 0.0;
}

static inline double rate_step(uint8_t r, bool is_attack) {
    if (r == 0) return 0.0;
    if (r >= 15) return is_attack ? 1.0 : 0.5;
    double secs = (is_attack ? 2.8 : 11.0) / (double)(1u << r);
    return 1.0 / (secs * (double)AUDIO_SAMPLE_RATE);
}

static inline double step_op_env(OplOp *o) {
    double sl_level = (o->sl == 15) ? 0.0 : pow(10.0, -(double)o->sl * 3.0 / 20.0);
    switch (o->env_state) {
    case ENV_OFF:
        o->env = 0.0;
        break;
    case ENV_ATTACK:
        o->env += rate_step(o->ar, true);
        if (o->env >= 1.0) {
            o->env = 1.0;
            o->env_state = ENV_DECAY;
        }
        break;
    case ENV_DECAY:
        o->env -= rate_step(o->dr, false);
        if (o->env <= sl_level) {
            o->env = sl_level;
            o->env_state = o->eg_typ ? ENV_SUSTAIN : ENV_RELEASE;
        }
        break;
    case ENV_SUSTAIN:
        o->env = sl_level;
        break;
    case ENV_RELEASE:
        o->env -= rate_step(o->rr, false);
        if (o->env <= 0.0005) {
            o->env = 0.0;
            o->env_state = ENV_OFF;
        }
        break;
    }
    double tl_gain = pow(10.0, -(double)o->tl * 0.75 / 20.0);
    return o->env * tl_gain;
}

void audio_mix_stereo_s16(int16_t *out_lr, size_t num_frames) {
    const double inv_sr = 1.0 / (double)AUDIO_SAMPLE_RATE;
    uint16_t spk_div = pit_get_ch2_divisor();
    double spk_inc = (spk_div > 0) ? (1193182.0 / (double)spk_div) * inv_sr : 0.0;

    for (size_t i = 0; i < num_frames; i++) {
        double mix = 0.0;

        for (int c = 0; c < 9; c++) {
            OplChan *ch = &g_ch[c];
            if (ch->op[0].env_state == ENV_OFF && ch->op[1].env_state == ENV_OFF) continue;

            double base_freq = ((double)ch->fnum * 49716.0 / (double)(1 << (20 - ch->block)));
            double inc0 = base_freq * kMultTable[ch->op[0].mult] * inv_sr;
            double inc1 = base_freq * kMultTable[ch->op[1].mult] * inv_sr;

            double env0 = step_op_env(&ch->op[0]);
            double env1 = step_op_env(&ch->op[1]);

            double fb_mod = 0.0;
            if (ch->fb > 0) {
                double fb_scale = (double)(1u << (ch->fb - 1)) / 32.0;
                fb_mod = (ch->op[0].prev_out[0] + ch->op[0].prev_out[1]) * 0.5 * fb_scale;
            }
            double mod_out = opl_wave(ch->op[0].phase + fb_mod, ch->op[0].ws) * env0;
            ch->op[0].prev_out[1] = ch->op[0].prev_out[0];
            ch->op[0].prev_out[0] = mod_out;

            double car_out;
            if (ch->cnt) {
                car_out = (mod_out + opl_wave(ch->op[1].phase, ch->op[1].ws) * env1) * 0.5;
            } else {
                car_out = opl_wave(ch->op[1].phase + mod_out * 1.5, ch->op[1].ws) * env1;
            }

            ch->op[0].phase += inc0;
            if (ch->op[0].phase >= 1.0) ch->op[0].phase -= floor(ch->op[0].phase);
            ch->op[1].phase += inc1;
            if (ch->op[1].phase >= 1.0) ch->op[1].phase -= floor(ch->op[1].phase);

            mix += car_out;
        }

        if (g_spk_on && spk_inc > 0.0) {
            g_spk_phase += spk_inc;
            if (g_spk_phase >= 1.0) g_spk_phase -= floor(g_spk_phase);
            mix += (g_spk_phase < 0.5 ? 0.15 : -0.15);
        }

        double scaled = mix * 9500.0;
        if (scaled > 32767.0) scaled = 32767.0;
        if (scaled < -32768.0) scaled = -32768.0;
        int16_t s = (int16_t)scaled;
        out_lr[i * 2 + 0] = s;
        out_lr[i * 2 + 1] = s;
    }
}
