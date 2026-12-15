/* Core/common/synth.c — motor de sintetizador sustractivo polifónico para STM32F411
 * Autor: Steven Arley Oquendo Rave
 *
 * Cadena de audio por muestra (a 44.1 kHz):
 *   1. Hasta 6 voces DDS en paralelo (acumulador de fase de 32 bits, 4 formas de onda).
 *   2. Envolvente Attack/Release (AR) independiente por voz (evita clics).
 *   3. Mezcla escalada + Filtro Pasabajos Resonante (SVF de Chamberlin con 2x sobremuestreo).
 *   4. Limitación suave a [-1.0, +1.0] y conversión a PCM int16_t (escrito en L y R).
 */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "audio.h"
#include "synth.h"

#define SYNTH_LUT_SIZE       256U
#define SYNTH_MIDI_COUNT     128U
#define SYNTH_PI             3.14159265359f
#define SYNTH_TWO_PI         6.28318530718f
#define SYNTH_VOICE_GAIN     0.25f           /* Ganancia por voz: hasta 4 voces a tope sin clip */
#define SYNTH_OUTPUT_SCALE   24000.0f        /* Escala final a int16_t (margen seguro bajo 32767) */
#define SYNTH_INV_65536      (1.0f / 65536.0f)

/* Mini FSM de envolvente AR independiente por voz */
typedef enum {
    ENV_OFF = 0,
    ENV_ATTACK,
    ENV_SUSTAIN,
    ENV_RELEASE
} env_state_t;

typedef struct {
    uint8_t     midi_note;
    uint32_t    phase;
    uint32_t    phase_inc;
    env_state_t env_state;
    float       env_level;   /* 0.0f (silencio) .. 1.0f (máximo) */
    uint32_t    age;         /* Permite robar la voz más antigua si se ocupan las 6 */
} synth_voice_t;

/* Tablas precalculadas al arrancar en synth_init() (cero sinf/powf durante el audio) */
static float    sine_lut[SYNTH_LUT_SIZE];
static uint32_t midi_phase_inc[SYNTH_MIDI_COUNT];

/* Banco de voces polifónicas */
static synth_voice_t voices[SYNTH_MAX_VOICES];
static uint32_t      voice_age_counter = 0U;

/* Parámetros de timbre y envolvente (modificados desde UI/UART, leídos desde la ISR I2S) */
static volatile uint8_t      synth_octave     = 4U;
static volatile synth_wave_t synth_wave       = SYNTH_WAVE_SAW;
static volatile uint16_t     synth_cutoff_hz  = 2500U;
static volatile synth_res_t  synth_res        = SYNTH_RES_LOW;
static volatile uint16_t     synth_attack_ms  = 20U;
static volatile uint16_t     synth_release_ms = 250U;

/* Coeficientes derivados precalculados al cambiar un parámetro */
static volatile float env_attack_step  = 0.001f;
static volatile float env_release_step = 0.0001f;
static volatile float svf_f            = 0.18f;  /* Controla Cutoff del SVF (2x sobremuestreado) */
static volatile float svf_q            = 1.0f;   /* Controla Resonancia (1/Q) */

/* Estado interno del filtro SVF pasabajos */
static float svf_low  = 0.0f;
static float svf_band = 0.0f;

/* Nombre de la última nota disparada (para mostrar en OLED y consola) */
static char last_note_name[8] = "---";

/* Nombres cromáticos de las 12 notas */
static const char *const note_names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

/* Prototipos privados */
static float synth_eval_osc(uint32_t phase, synth_wave_t wave);
static void  synth_update_filter_coeffs(void);
static void  synth_update_env_steps(void);
static void  synth_format_note_name(uint8_t midi_note);

void synth_init(void)
{
    /* 1. Precalcular tabla de seno normalizada [-1.0, +1.0] */
    for (uint32_t i = 0U; i < SYNTH_LUT_SIZE; i++) {
        float angle = (SYNTH_TWO_PI * (float)i) / (float)SYNTH_LUT_SIZE;
        sine_lut[i] = sinf(angle);
    }

    /* 2. Precalcular phase_inc para todas las notas MIDI (0..127), con A4 (69) = 440 Hz */
    for (uint32_t midi = 0U; midi < SYNTH_MIDI_COUNT; midi++) {
        float semitones = (float)((int32_t)midi - 69);
        float freq_hz = 440.0f * powf(2.0f, semitones / 12.0f);
        double inc = ((double)freq_hz * 4294967296.0) / (double)AUDIO_SAMPLE_RATE_HZ;
        midi_phase_inc[midi] = (uint32_t)inc;
    }

    /* 3. Limpiar banco de voces y estado del filtro */
    for (uint32_t i = 0U; i < SYNTH_MAX_VOICES; i++) {
        voices[i].midi_note = 0U;
        voices[i].phase     = 0U;
        voices[i].phase_inc = 0U;
        voices[i].env_state = ENV_OFF;
        voices[i].env_level = 0.0f;
        voices[i].age       = 0U;
    }
    svf_low  = 0.0f;
    svf_band = 0.0f;

    /* 4. Aplicar parámetros por defecto (Sierra, Oct 4, Cutoff 2500 Hz, Res Baja, A=20 ms, R=250 ms) */
    synth_octave     = 4U;
    synth_wave       = SYNTH_WAVE_SAW;
    synth_cutoff_hz  = 2500U;
    synth_res        = SYNTH_RES_LOW;
    synth_attack_ms  = 20U;
    synth_release_ms = 250U;
    synth_update_filter_coeffs();
    synth_update_env_steps();
}

void synth_note_on(uint8_t midi_note)
{
    uint32_t chosen = 0U;
    bool found = false;

    if (midi_note >= SYNTH_MIDI_COUNT) {
        return;
    }

    synth_format_note_name(midi_note);

    /* Sección crítica breve: evita que la ISR I2S lea la voz a medio escribir */
    __disable_irq();

    /* 1. Si esa nota ya tiene una voz asignada, la reutilizamos (evita duplicados) */
    for (uint32_t i = 0U; i < SYNTH_MAX_VOICES; i++) {
        if ((voices[i].env_state != ENV_OFF) && (voices[i].midi_note == midi_note)) {
            chosen = i;
            found = true;
            break;
        }
    }

    /* 2. Si no estaba activa, buscamos una voz libre (ENV_OFF) */
    if (!found) {
        for (uint32_t i = 0U; i < SYNTH_MAX_VOICES; i++) {
            if (voices[i].env_state == ENV_OFF) {
                chosen = i;
                found = true;
                break;
            }
        }
    }

    /* 3. Si las 6 voces están ocupadas, robamos la más antigua */
    if (!found) {
        uint32_t oldest_age = voices[0].age;
        chosen = 0U;
        for (uint32_t i = 1U; i < SYNTH_MAX_VOICES; i++) {
            if (voices[i].age < oldest_age) {
                oldest_age = voices[i].age;
                chosen = i;
            }
        }
    }

    voice_age_counter++;
    voices[chosen].midi_note = midi_note;
    voices[chosen].phase_inc = midi_phase_inc[midi_note];
    if (voices[chosen].env_state == ENV_OFF) {
        voices[chosen].phase = 0U;
    }
    voices[chosen].env_state = ENV_ATTACK;
    voices[chosen].age       = voice_age_counter;

    __enable_irq();
}

void synth_note_off(uint8_t midi_note)
{
    __disable_irq();
    for (uint32_t i = 0U; i < SYNTH_MAX_VOICES; i++) {
        if ((voices[i].env_state != ENV_OFF) && (voices[i].midi_note == midi_note)) {
            voices[i].env_state = ENV_RELEASE;
        }
    }
    __enable_irq();
}

void synth_key_on(uint8_t key_index)
{
    if (key_index < 12U) {
        /* MIDI 60 = C4 -> (octava + 1) * 12 + semitono */
        uint8_t midi = (uint8_t)(((synth_octave + 1U) * 12U) + key_index);
        synth_note_on(midi);
    }
}

void synth_key_off(uint8_t key_index)
{
    if (key_index < 12U) {
        uint8_t midi = (uint8_t)(((synth_octave + 1U) * 12U) + key_index);
        synth_note_off(midi);
    }
}

void synth_all_notes_off(bool hard)
{
    __disable_irq();
    for (uint32_t i = 0U; i < SYNTH_MAX_VOICES; i++) {
        if (hard) {
            voices[i].env_state = ENV_OFF;
            voices[i].env_level = 0.0f;
        } else if (voices[i].env_state != ENV_OFF) {
            voices[i].env_state = ENV_RELEASE;
        }
    }
    if (hard) {
        svf_low  = 0.0f;
        svf_band = 0.0f;
    }
    __enable_irq();
}

/*
 * Núcleo DSP llamado desde los callbacks DMA de audio.c (prioridad 1).
 * Procesa 'frames' muestras (128 frames ≈ 2.9 ms) con la FPU del Cortex-M4.
 */
void synth_render(int16_t *dst, uint16_t frames)
{
    synth_wave_t wave = synth_wave;
    float a_step      = env_attack_step;
    float r_step      = env_release_step;
    float f           = svf_f;
    float q           = svf_q;

    for (uint16_t n = 0U; n < frames; n++) {
        float mix = 0.0f;

        /* 1. Evaluar todas las voces activas (DDS + envolvente AR) */
        for (uint32_t v = 0U; v < SYNTH_MAX_VOICES; v++) {
            synth_voice_t *voice = &voices[v];
            if (voice->env_state == ENV_OFF) {
                continue;
            }

            /* Avanzar envolvente AR */
            switch (voice->env_state) {
            case ENV_ATTACK:
                voice->env_level += a_step;
                if (voice->env_level >= 1.0f) {
                    voice->env_level = 1.0f;
                    voice->env_state = ENV_SUSTAIN;
                }
                break;

            case ENV_SUSTAIN:
                break;

            case ENV_RELEASE:
                voice->env_level -= r_step;
                if (voice->env_level <= 0.0f) {
                    voice->env_level = 0.0f;
                    voice->env_state = ENV_OFF;
                    continue;
                }
                break;

            case ENV_OFF:
            default:
                continue;
            }

            /* Evaluar oscilador DDS y avanzar acumulador de fase de 32 bits */
            float osc = synth_eval_osc(voice->phase, wave);
            voice->phase += voice->phase_inc;

            mix += osc * voice->env_level;
        }

        /* Escalar la suma de voces para mantener holgura (headroom) */
        mix *= SYNTH_VOICE_GAIN;

        /* 2. Filtro Pasabajos Resonante (SVF de Chamberlin con 2x sobremuestreo para estabilidad) */
        float high;
        svf_low  += f * svf_band;
        high      = mix - svf_low - (q * svf_band);
        svf_band += f * high;

        svf_low  += f * svf_band;
        high      = mix - svf_low - (q * svf_band);
        svf_band += f * high;

        float out = svf_low;

        /* 3. Limitación a [-1.0, +1.0] y conversión a PCM 16 bits con signo */
        if (out > 1.0f) {
            out = 1.0f;
        } else if (out < -1.0f) {
            out = -1.0f;
        }

        int16_t pcm = (int16_t)(out * SYNTH_OUTPUT_SCALE);
        dst[2U * n]        = pcm; /* Canal Izquierdo (L) */
        dst[(2U * n) + 1U] = pcm; /* Canal Derecho (R) */
    }
}

/* ---- Setters y Getters de parámetros ---- */

bool synth_set_octave(uint8_t octave)
{
    if ((octave < SYNTH_MIN_OCTAVE) || (octave > SYNTH_MAX_OCTAVE)) {
        return false;
    }
    synth_octave = octave;
    return true;
}

void synth_set_wave(synth_wave_t wave)
{
    if (wave < SYNTH_WAVE_COUNT) {
        synth_wave = wave;
    }
}

bool synth_set_cutoff_hz(uint16_t cutoff_hz)
{
    if ((cutoff_hz < SYNTH_MIN_CUTOFF_HZ) || (cutoff_hz > SYNTH_MAX_CUTOFF_HZ)) {
        return false;
    }
    synth_cutoff_hz = cutoff_hz;
    synth_update_filter_coeffs();
    return true;
}

void synth_set_resonance(synth_res_t res)
{
    if (res < SYNTH_RES_COUNT) {
        synth_res = res;
        synth_update_filter_coeffs();
    }
}

bool synth_set_attack_ms(uint16_t attack_ms)
{
    if ((attack_ms < SYNTH_MIN_ATTACK_MS) || (attack_ms > SYNTH_MAX_ATTACK_MS)) {
        return false;
    }
    synth_attack_ms = attack_ms;
    synth_update_env_steps();
    return true;
}

bool synth_set_release_ms(uint16_t release_ms)
{
    if ((release_ms < SYNTH_MIN_RELEASE_MS) || (release_ms > SYNTH_MAX_RELEASE_MS)) {
        return false;
    }
    synth_release_ms = release_ms;
    synth_update_env_steps();
    return true;
}

uint8_t synth_get_octave(void)      { return synth_octave; }
synth_wave_t synth_get_wave(void)   { return synth_wave; }
uint16_t synth_get_cutoff_hz(void)  { return synth_cutoff_hz; }
synth_res_t synth_get_resonance(void) { return synth_res; }
uint16_t synth_get_attack_ms(void)  { return synth_attack_ms; }
uint16_t synth_get_release_ms(void) { return synth_release_ms; }

uint8_t synth_get_active_voices(void)
{
    uint8_t count = 0U;
    for (uint32_t i = 0U; i < SYNTH_MAX_VOICES; i++) {
        if (voices[i].env_state != ENV_OFF) {
            count++;
        }
    }
    return count;
}

const char *synth_wave_name(synth_wave_t wave)
{
    switch (wave) {
    case SYNTH_WAVE_SAW:      return "SAW";
    case SYNTH_WAVE_SQUARE:   return "SQR";
    case SYNTH_WAVE_TRIANGLE: return "TRI";
    case SYNTH_WAVE_SINE:     return "SIN";
    case SYNTH_WAVE_COUNT:
    default:                  return "?";
    }
}

const char *synth_res_name(synth_res_t res)
{
    switch (res) {
    case SYNTH_RES_LOW:   return "LOW";
    case SYNTH_RES_MED:   return "MED";
    case SYNTH_RES_HIGH:  return "HIGH";
    case SYNTH_RES_COUNT:
    default:              return "?";
    }
}

const char *synth_get_last_note_name(void)
{
    return last_note_name;
}

/* ---- Funciones privadas ---- */

/* Evalúa las 4 formas de onda en [-1.0, +1.0] usando únicamente el acumulador phase de 32 bits */
static float synth_eval_osc(uint32_t phase, synth_wave_t wave)
{
    switch (wave) {
    case SYNTH_WAVE_SAW: {
        float p = (float)(phase >> 16U) * SYNTH_INV_65536;
        return (2.0f * p) - 1.0f;
    }
    case SYNTH_WAVE_SQUARE:
        return (phase < 0x80000000U) ? 1.0f : -1.0f;

    case SYNTH_WAVE_TRIANGLE: {
        float p = (float)(phase >> 16U) * SYNTH_INV_65536;
        if (p < 0.5f) {
            return (4.0f * p) - 1.0f;
        }
        return 3.0f - (4.0f * p);
    }
    case SYNTH_WAVE_SINE:
        return sine_lut[phase >> 24U];

    case SYNTH_WAVE_COUNT:
    default:
        return 0.0f;
    }
}

/* Recalcula f (Cutoff con 2x oversampling -> fs_eff = 88200 Hz) y q (amortiguamiento de resonancia) */
static void synth_update_filter_coeffs(void)
{
    float fs_2x = 2.0f * (float)AUDIO_SAMPLE_RATE_HZ;
    svf_f = 2.0f * sinf((SYNTH_PI * (float)synth_cutoff_hz) / fs_2x);

    switch (synth_res) {
    case SYNTH_RES_LOW:  svf_q = 1.00f; break;
    case SYNTH_RES_MED:  svf_q = 0.45f; break;
    case SYNTH_RES_HIGH: svf_q = 0.22f; break;
    case SYNTH_RES_COUNT:
    default:             svf_q = 1.00f; break;
    }
}

/* Convierte tiempos de Attack y Release (ms) en incremento/decremento por muestra */
static void synth_update_env_steps(void)
{
    float attack_samples  = ((float)synth_attack_ms  * (float)AUDIO_SAMPLE_RATE_HZ) / 1000.0f;
    float release_samples = ((float)synth_release_ms * (float)AUDIO_SAMPLE_RATE_HZ) / 1000.0f;

    env_attack_step  = 1.0f / attack_samples;
    env_release_step = 1.0f / release_samples;
}

static void synth_format_note_name(uint8_t midi_note)
{
    int octave = ((int)midi_note / 12) - 1;
    uint8_t semitone = (uint8_t)(midi_note % 12U);
    (void)snprintf(last_note_name, sizeof last_note_name, "%s%d", note_names[semitone], octave);
}
