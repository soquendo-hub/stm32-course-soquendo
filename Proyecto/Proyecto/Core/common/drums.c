/* Core/common/drums.c — síntesis de percusión en tiempo real (8 pads, 3 kits, 4 ritmos 16-step)
 * Autor: Steven Arley Oquendo Rave
 *
 * Síntesis ligera inspirada en cajas de ritmos clásicas:
 *   - Kick / Toms : seno con caída rápida de frecuencia (pitch envelope) + decaimiento exponencial.
 *   - Snare       : cuerpo tonal + ruido blanco Xorshift32 filtrado pasa-altos.
 *   - CHH / OHH   : ruido blanco pasa-altos (con choke: CHH corta OHH).
 *   - Clap        : ruido blanco en 3 micro-ráfagas separadas ~12 ms + cola.
 *   - Crash       : ruido pasa-altos + armónicos metálicos con cola larga.
 *   - Kit LOFI    : sample-and-hold (x4) + cuantización de amplitud (efecto 8-bit).
 */
#include <math.h>
#include <stddef.h>
#include "stm32f4xx_hal.h"
#include "audio.h"
#include "drums.h"
#include "seq.h"

#define DRUMS_LUT_SIZE       256U
#define DRUMS_TWO_PI         6.28318530718f
#define DRUMS_OUTPUT_SCALE   22000.0f
#define DRUMS_STEPS_PER_MIN  4U              /* 4 semicorcheas por negra */

/* Bits de cada instrumento dentro de los patrones de 16 pasos */
#define BIT_KICK   (1U << DRUM_KICK)
#define BIT_SNARE  (1U << DRUM_SNARE)
#define BIT_CHH    (1U << DRUM_CHH)
#define BIT_OHH    (1U << DRUM_OHH)
#define BIT_TOM1   (1U << DRUM_TOM1)
#define BIT_TOM2   (1U << DRUM_TOM2)
#define BIT_CLAP   (1U << DRUM_CLAP)
#define BIT_CRASH  (1U << DRUM_CRASH)

typedef struct {
    bool     active;
    uint32_t age_samples;
    uint32_t phase;
    uint32_t phase2;         /* Segundo oscilador metálico para Crash */
    float    freq_hz;
    float    freq_end_hz;
    float    freq_decay;
    float    tone_amp;
    float    tone_decay;
    float    noise_amp;
    float    noise_decay;
    float    hp_prev;        /* Memoria del filtro pasa-altos simple (y = x - prev) */
    bool     is_clap;
    bool     is_crash;
} drum_voice_t;

/* 4 ritmos preprogramados de 16 semicorcheas (Botones 9..12) */
static const uint8_t drum_patterns[DRUMS_PATTERN_COUNT][DRUMS_STEPS] = {
    /* 0: ROCK */
    {
        BIT_KICK | BIT_CHH,  0U,         BIT_CHH,            0U,
        BIT_SNARE | BIT_CHH, 0U,         BIT_CHH,            0U,
        BIT_KICK | BIT_CHH,  0U,         BIT_KICK | BIT_CHH, 0U,
        BIT_SNARE | BIT_CHH, 0U,         BIT_OHH,            0U
    },
    /* 1: HOUSE */
    {
        BIT_KICK,            0U,         BIT_OHH,            0U,
        BIT_KICK | BIT_CLAP, 0U,         BIT_OHH,            0U,
        BIT_KICK,            0U,         BIT_OHH,            0U,
        BIT_KICK | BIT_CLAP, 0U,         BIT_OHH,            BIT_CHH
    },
    /* 2: FUNK */
    {
        BIT_KICK | BIT_CHH,  0U,         BIT_CHH,            BIT_KICK,
        BIT_SNARE | BIT_CHH, 0U,         BIT_CHH,            BIT_SNARE,
        0U,                  BIT_CHH,    BIT_KICK | BIT_CHH, 0U,
        BIT_SNARE | BIT_CHH, 0U,         BIT_OHH,            BIT_KICK
    },
    /* 3: DEMBOW */
    {
        BIT_KICK | BIT_CHH,  0U,         BIT_CHH,            BIT_SNARE,
        BIT_KICK | BIT_CHH,  0U,         BIT_SNARE | BIT_CHH, 0U,
        BIT_KICK | BIT_CHH,  0U,         BIT_CHH,            BIT_SNARE,
        BIT_KICK | BIT_CHH,  0U,         BIT_SNARE | BIT_OHH, 0U
    }
};

static const char *const pattern_names[DRUMS_PATTERN_COUNT] = {
    "ROCK", "HOUSE", "FUNK", "DEMBOW"
};

static const char *const pad_names[DRUMS_PAD_COUNT] = {
    "KICK", "SNARE", "CHH", "OHH", "TOM1", "TOM2", "CLAP", "CRASH"
};

/* Tabla de seno y voces activas */
static float        drum_sine_lut[DRUMS_LUT_SIZE];
static drum_voice_t voices[DRUMS_PAD_COUNT];
static uint32_t     rng_state = 0xA5A55A5AU;

/* Estado del efecto Lo-Fi (sample-and-hold) */
static uint8_t lofi_hold_cnt = 0U;
static float   lofi_held_val = 0.0f;

/* Parámetros de usuario (modificados desde UI/UART, leídos desde la ISR I2S) */
static volatile uint16_t   drum_bpm          = 120U;
static volatile uint8_t    drum_volume_pct   = 80U;
static volatile uint16_t   drum_pitch_pct    = 100U;
static volatile drum_kit_t drum_kit          = DRUM_KIT_ELEC;
static volatile bool       drum_playing      = false;
static volatile uint8_t    drum_pattern_idx  = 0U;
static volatile uint8_t    drum_current_step = 0U;
static volatile uint32_t   samples_per_step  = 5512U;
static uint32_t            step_sample_cnt   = 0U;
static volatile drum_pad_t last_pad          = DRUM_KICK;
static volatile bool       has_triggered     = false;

/* Prototipos privados */
static float fast_noise(void);
static float decay_from_ms(float ms);
static void  drums_trigger_internal(drum_pad_t pad);
static void  drums_update_tempo(void);

void drums_init(void)
{
    for (uint32_t i = 0U; i < DRUMS_LUT_SIZE; i++) {
        float angle = (DRUMS_TWO_PI * (float)i) / (float)DRUMS_LUT_SIZE;
        drum_sine_lut[i] = sinf(angle);
    }

    for (uint32_t i = 0U; i < DRUMS_PAD_COUNT; i++) {
        voices[i].active = false;
    }

    drum_bpm          = 120U;
    drum_volume_pct   = 80U;
    drum_pitch_pct    = 100U;
    drum_kit          = DRUM_KIT_ELEC;
    drum_playing      = false;
    drum_pattern_idx  = 0U;
    drum_current_step = 0U;
    step_sample_cnt   = 0U;
    has_triggered     = false;
    lofi_hold_cnt     = 0U;
    lofi_held_val     = 0.0f;
    drums_update_tempo();
}

void drums_trigger(drum_pad_t pad)
{
    if ((uint32_t)pad >= DRUMS_PAD_COUNT) {
        return;
    }

    __disable_irq();
    drums_trigger_internal(pad);
    __enable_irq();
}

void drums_select_pattern(uint8_t pattern_idx, bool auto_play)
{
    uint8_t  sync_step = 0U;
    uint32_t sync_cnt  = 0U;
    bool     seq_running = seq_is_playing();

    if (pattern_idx >= DRUMS_PATTERN_COUNT) {
        return;
    }
    if (auto_play && seq_running) {
        seq_get_clock_phase(&sync_step, &sync_cnt);
    }

    __disable_irq();
    drum_pattern_idx = pattern_idx;
    if (auto_play) {
        if (seq_running) {
            drum_current_step = (uint8_t)(sync_step % DRUMS_STEPS);
            step_sample_cnt   = (sync_cnt < samples_per_step) ? sync_cnt : 0U;
        } else {
            drum_current_step = 0U;
            step_sample_cnt   = 0U;
        }
        drum_playing = true;
    }
    __enable_irq();
}

void drums_set_playing(bool playing)
{
    uint8_t  sync_step = 0U;
    uint32_t sync_cnt  = 0U;
    bool     seq_running = seq_is_playing();

    if (playing && seq_running) {
        seq_get_clock_phase(&sync_step, &sync_cnt);
    }

    __disable_irq();
    if (playing && !drum_playing) {
        if (seq_running) {
            drum_current_step = (uint8_t)(sync_step % DRUMS_STEPS);
            step_sample_cnt   = (sync_cnt < samples_per_step) ? sync_cnt : 0U;
        } else {
            drum_current_step = 0U;
            step_sample_cnt   = 0U;
        }
    }
    drum_playing = playing;
    __enable_irq();
}

void drums_toggle_play(void)
{
    drums_set_playing(!drum_playing);
}

/*
 * Motor de percusión llamado desde audio.c justo después de synth_render().
 * Suma la mezcla de los 8 pads (y del ritmo automático si está activo) sobre dst[].
 */
void drums_mix_add(int16_t *dst, uint16_t frames)
{
    float      vol  = (float)drum_volume_pct * 0.01f;
    drum_kit_t kit  = drum_kit;
    uint32_t   sps  = samples_per_step;

    for (uint16_t n = 0U; n < frames; n++) {
        /* 1. Reloj de ritmos automáticos exacto a 44.1 kHz */
        if (drum_playing) {
            if (step_sample_cnt == 0U) {
                uint8_t mask = drum_patterns[drum_pattern_idx][drum_current_step];
                for (uint8_t p = 0U; p < DRUMS_PAD_COUNT; p++) {
                    if ((mask & (uint8_t)(1U << p)) != 0U) {
                        drums_trigger_internal((drum_pad_t)p);
                    }
                }
            }
            step_sample_cnt++;
            if (step_sample_cnt >= sps) {
                step_sample_cnt = 0U;
                drum_current_step = (uint8_t)((drum_current_step + 1U) % DRUMS_STEPS);
            }
        }

        /* 2. Sintetizar todos los pads activos */
        float mix = 0.0f;
        for (uint32_t i = 0U; i < DRUMS_PAD_COUNT; i++) {
            drum_voice_t *v = &voices[i];
            if (!v->active) {
                continue;
            }

            float sample = 0.0f;

            /* Componente tonal con caída exponencial de frecuencia (Kick, Toms, Snare) */
            if (v->tone_amp > 0.001f) {
                uint32_t inc = (uint32_t)((v->freq_hz * 4294967296.0f) / (float)AUDIO_SAMPLE_RATE_HZ);
                sample += drum_sine_lut[v->phase >> 24U] * v->tone_amp;
                v->phase += inc;

                v->freq_hz = v->freq_end_hz + ((v->freq_hz - v->freq_end_hz) * v->freq_decay);
                v->tone_amp *= v->tone_decay;
            }

            /* Componente de ruido filtrado (Snare, Hi-Hats, Clap, Crash) */
            if (v->noise_amp > 0.001f) {
                float raw = fast_noise();
                float hp  = raw - v->hp_prev; /* Filtro pasa-altos de 1er orden */
                v->hp_prev = raw;

                float env = v->noise_amp;
                if (v->is_clap) {
                    /* 3 micro-palmas separadas ~12 ms (530 muestras) antes de la cola */
                    uint32_t age = v->age_samples;
                    if (age < 1590U) {
                        uint32_t mod = age % 530U;
                        env *= (mod < 160U) ? 1.0f : 0.15f;
                    }
                } else if (v->is_crash) {
                    /* Toque metálico sutil con 2 ondas cuadradas disonantes */
                    float m1 = (v->phase < 0x80000000U) ? 0.25f : -0.25f;
                    float m2 = (v->phase2 < 0x80000000U) ? 0.25f : -0.25f;
                    v->phase  += 30800000U; /* ~316 Hz */
                    v->phase2 += 52900000U; /* ~543 Hz */
                    hp = (hp * 0.7f) + ((m1 + m2) * 0.3f);
                }

                sample += hp * env;
                v->noise_amp *= v->noise_decay;
            }

            v->age_samples++;
            if ((v->tone_amp <= 0.001f) && (v->noise_amp <= 0.001f)) {
                v->active = false;
            }

            mix += sample;
        }

        /* 3. Aplicar volumen y efecto Lo-Fi (si está seleccionado el kit LOFI) */
        mix *= vol * 0.55f;
        if (kit == DRUM_KIT_LOFI) {
            if (lofi_hold_cnt == 0U) {
                /* Cuantización retro a ~5 bits + reducción de tasa x4 */
                float q = (float)((int32_t)(mix * 16.0f)) * (1.0f / 16.0f);
                lofi_held_val = q;
            }
            lofi_hold_cnt = (uint8_t)((lofi_hold_cnt + 1U) & 3U);
            mix = lofi_held_val;
        }

        /* 4. Sumar con saturación limpia al audio ya generado por synth_render() */
        if (mix > 1.0f) {
            mix = 1.0f;
        } else if (mix < -1.0f) {
            mix = -1.0f;
        }

        int32_t sum = (int32_t)dst[2U * n] + (int32_t)(mix * DRUMS_OUTPUT_SCALE);
        if (sum > 32767) {
            sum = 32767;
        } else if (sum < -32767) {
            sum = -32767;
        }
        dst[2U * n]        = (int16_t)sum;
        dst[(2U * n) + 1U] = (int16_t)sum;
    }
}

/* ---- Setters y Getters ---- */

bool drums_set_bpm(uint16_t bpm)
{
    if ((bpm < DRUMS_MIN_BPM) || (bpm > DRUMS_MAX_BPM)) {
        return false;
    }
    drum_bpm = bpm;
    drums_update_tempo();
    seq_update_bpm(bpm);
    return true;
}

bool drums_set_volume(uint8_t volume_pct)
{
    if (volume_pct > 100U) {
        return false;
    }
    drum_volume_pct = volume_pct;
    return true;
}

bool drums_set_pitch_pct(uint16_t pitch_pct)
{
    if ((pitch_pct < DRUMS_MIN_PITCH_PCT) || (pitch_pct > DRUMS_MAX_PITCH_PCT)) {
        return false;
    }
    drum_pitch_pct = pitch_pct;
    return true;
}

void drums_set_kit(drum_kit_t kit)
{
    if (kit < DRUM_KIT_COUNT) {
        drum_kit = kit;
    }
}

uint16_t   drums_get_bpm(void)          { return drum_bpm; }
uint8_t    drums_get_volume(void)       { return drum_volume_pct; }
uint16_t   drums_get_pitch_pct(void)    { return drum_pitch_pct; }
drum_kit_t drums_get_kit(void)          { return drum_kit; }
bool       drums_is_playing(void)       { return drum_playing; }
uint8_t    drums_get_pattern(void)      { return drum_pattern_idx; }
uint8_t    drums_get_current_step(void) { return drum_current_step; }

void drums_get_clock_phase(uint8_t *step_out, uint32_t *sample_cnt_out)
{
    __disable_irq();
    if (step_out != NULL) {
        *step_out = drum_current_step;
    }
    if (sample_cnt_out != NULL) {
        *sample_cnt_out = step_sample_cnt;
    }
    __enable_irq();
}

void drums_sync_start(uint8_t step, uint32_t sample_cnt)
{
    __disable_irq();
    drum_current_step = (uint8_t)(step % DRUMS_STEPS);
    step_sample_cnt   = (sample_cnt < samples_per_step) ? sample_cnt : 0U;
    drum_playing      = true;
    __enable_irq();
}

const char *drums_kit_name(drum_kit_t kit)
{
    switch (kit) {
    case DRUM_KIT_ELEC: return "ELEC";
    case DRUM_KIT_ACOU: return "ACOU";
    case DRUM_KIT_LOFI: return "LOFI";
    case DRUM_KIT_COUNT:
    default:            return "?";
    }
}

const char *drums_pattern_name(uint8_t pattern_idx)
{
    if (pattern_idx >= DRUMS_PATTERN_COUNT) {
        return "---";
    }
    return pattern_names[pattern_idx];
}

const char *drums_pad_name(drum_pad_t pad)
{
    if ((uint32_t)pad >= DRUMS_PAD_COUNT) {
        return "---";
    }
    return pad_names[pad];
}

const char *drums_get_last_pad_name(void)
{
    if (!has_triggered) {
        return "---";
    }
    return pad_names[last_pad];
}

/* ---- Funciones privadas ---- */

/* Ruido blanco pseudoaleatorio uniforme [-1.0, +1.0] mediante Xorshift32 */
static float fast_noise(void)
{
    uint32_t x = rng_state;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    rng_state = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

/* Coeficiente multiplicativo por muestra para caer a 1 % (-40 dB) en 'ms' milisegundos */
static float decay_from_ms(float ms)
{
    float samples = (ms * (float)AUDIO_SAMPLE_RATE_HZ) / 1000.0f;
    if (samples < 1.0f) {
        samples = 1.0f;
    }
    return expf(-4.60517f / samples);
}

/* Configura la envolvente y síntesis del pad según el Pitch y el Kit activo */
static void drums_trigger_internal(drum_pad_t pad)
{
    drum_voice_t *v = &voices[pad];
    float pitch = (float)drum_pitch_pct * 0.01f;
    float tight = (drum_kit == DRUM_KIT_ACOU) ? 0.72f : 1.0f; /* Kit acústico = colas más cortas */

    v->active      = true;
    v->age_samples = 0U;
    v->phase       = 0U;
    v->phase2      = 0U;
    v->tone_amp    = 0.0f;
    v->tone_decay  = 0.99f;
    v->noise_amp   = 0.0f;
    v->noise_decay = 0.99f;
    v->freq_hz     = 100.0f;
    v->freq_end_hz = 50.0f;
    v->freq_decay  = 0.99f;
    v->hp_prev     = 0.0f;
    v->is_clap     = false;
    v->is_crash    = false;

    last_pad      = pad;
    has_triggered = true;

    switch (pad) {
    case DRUM_KICK:
        v->freq_hz     = ((drum_kit == DRUM_KIT_ACOU) ? 130.0f : 165.0f) * pitch;
        v->freq_end_hz = ((drum_kit == DRUM_KIT_ACOU) ? 55.0f  : 46.0f)  * pitch;
        v->freq_decay  = decay_from_ms(32.0f * tight);
        v->tone_amp    = 1.0f;
        v->tone_decay  = decay_from_ms(260.0f * tight);
        break;

    case DRUM_SNARE:
        v->freq_hz     = 220.0f * pitch;
        v->freq_end_hz = 135.0f * pitch;
        v->freq_decay  = decay_from_ms(25.0f);
        v->tone_amp    = (drum_kit == DRUM_KIT_ACOU) ? 0.75f : 0.55f;
        v->tone_decay  = decay_from_ms(90.0f * tight);
        v->noise_amp   = 0.60f;
        v->noise_decay = decay_from_ms(160.0f * tight);
        break;

    case DRUM_CHH:
        /* Choke: un Hi-Hat cerrado silencia inmediatamente al abierto */
        voices[DRUM_OHH].active = false;
        v->noise_amp   = 0.45f;
        v->noise_decay = decay_from_ms(38.0f * tight);
        break;

    case DRUM_OHH:
        v->noise_amp   = 0.45f;
        v->noise_decay = decay_from_ms(260.0f * tight);
        break;

    case DRUM_TOM1:
        v->freq_hz     = 260.0f * pitch;
        v->freq_end_hz = 130.0f * pitch;
        v->freq_decay  = decay_from_ms(40.0f);
        v->tone_amp    = 0.85f;
        v->tone_decay  = decay_from_ms(190.0f * tight);
        break;

    case DRUM_TOM2:
        v->freq_hz     = 185.0f * pitch;
        v->freq_end_hz = 92.0f * pitch;
        v->freq_decay  = decay_from_ms(45.0f);
        v->tone_amp    = 0.85f;
        v->tone_decay  = decay_from_ms(220.0f * tight);
        break;

    case DRUM_CLAP:
        v->noise_amp   = 0.65f;
        v->noise_decay = decay_from_ms(175.0f * tight);
        v->is_clap     = true;
        break;

    case DRUM_CRASH:
        v->noise_amp   = 0.55f;
        v->noise_decay = decay_from_ms(620.0f * tight);
        v->is_crash    = true;
        break;

    default:
        v->active = false;
        break;
    }
}

/* samples_per_step = (44100 * 60) / (BPM * 4) = 661500 / BPM */
static void drums_update_tempo(void)
{
    samples_per_step = (AUDIO_SAMPLE_RATE_HZ * 60U) / ((uint32_t)drum_bpm * DRUMS_STEPS_PER_MIN);
}
