/* Core/common/seq.c — secuenciador por pasos de 8 patrones x 16 semicorcheas sincronizado con DRUMS
 * Autor: Steven Arley Oquendo Rave
 *
 * Opción C (Groovebox):
 *   - 4 patrones precargados (SYNTHW, ACID, ARP, GROOVE) + 4 bancos vacíos (USER5..USER8).
 *   - Gate del 65 % del paso para que Attack, Release y Cutoff del SYNTH brillen en cada nota.
 *   - En REC ON, tocar una tecla graba la nota y auto-avanza al siguiente paso; tocar la misma
 *     nota ya grabada en ese paso la borra (REST / silencio).
 *   - Reloj sincronizado exactamente por muestras a 44.1 kHz con DRUMS (0 drift).
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "audio.h"
#include "synth.h"
#include "drums.h"
#include "seq.h"

#define SEQ_STEPS_PER_BEAT  4U
#define SEQ_GATE_PERCENT    65U   /* Duración activa de cada nota antes de Note OFF (Release) */
#define R                   SEQ_NOTE_REST

/* Patrones iniciales precargados (bancos 0..3) */
static const uint8_t preset_patterns[4][SEQ_STEPS] = {
    /* 0: SYNTHW — Arpegio hipnótico Cmaj7 (estilo Synthwave / Stranger Things) */
    { 48U, 52U, 55U, 59U, 60U, 59U, 55U, 52U, 48U, 52U, 55U, 59U, 60U, 59U, 55U, 52U },
    /* 1: ACID — Línea Acid Bass en Cm */
    { 48U, R,   48U, 60U, R,   51U, R,   55U, 48U, R,   58U, 55U, 53U, R,   51U, 55U },
    /* 2: ARP — Arpegio brillante C -> Am -> F -> G */
    { 60U, 64U, 67U, 72U, 67U, 64U, 57U, 60U, 64U, 69U, 64U, 60U, 53U, 57U, 60U, 67U },
    /* 3: GROOVE — Bajo funky sincopado en Em (combina con FUNK y DEMBOW) */
    { 52U, R,   52U, 55U, R,   57U, 59U, R,   52U, R,   62U, 59U, 57U, 55U, 52U, R   }
};

static const char *const pattern_names[SEQ_PATTERN_COUNT] = {
    "SYNTHW", "ACID", "ARP", "GROOVE", "USER5", "USER6", "USER7", "USER8"
};

static const char *const chromatic_names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

/* Almacenamiento editable en RAM de los 8 patrones x 16 pasos */
static uint8_t patterns[SEQ_PATTERN_COUNT][SEQ_STEPS];

/* Estado del secuenciador */
static volatile bool     seq_playing       = false;
static volatile bool     seq_rec           = false;
static volatile uint8_t  seq_pattern_idx   = 0U;
static volatile uint8_t  seq_edit_step     = 0U;
static volatile uint8_t  seq_play_step     = 0U;
static volatile uint32_t seq_samples_step  = 5512U;
static uint32_t          seq_sample_cnt    = 0U;
static uint8_t           seq_active_note   = SEQ_NOTE_REST;
static bool              seq_gate_open     = false;

void seq_init(void)
{
    for (uint8_t p = 0U; p < 4U; p++) {
        memcpy(patterns[p], preset_patterns[p], SEQ_STEPS);
    }
    for (uint8_t p = 4U; p < SEQ_PATTERN_COUNT; p++) {
        memset(patterns[p], SEQ_NOTE_REST, SEQ_STEPS);
    }

    seq_playing     = false;
    seq_rec         = false;
    seq_pattern_idx = 0U;
    seq_edit_step   = 0U;
    seq_play_step   = 0U;
    seq_sample_cnt  = 0U;
    seq_active_note = SEQ_NOTE_REST;
    seq_gate_open   = false;
    seq_update_bpm(drums_get_bpm());
}

void seq_update_bpm(uint16_t bpm)
{
    if (bpm == 0U) {
        return;
    }
    seq_samples_step = (AUDIO_SAMPLE_RATE_HZ * 60U) / ((uint32_t)bpm * SEQ_STEPS_PER_BEAT);
}

void seq_get_clock_phase(uint8_t *step_out, uint32_t *sample_cnt_out)
{
    __disable_irq();
    if (step_out != NULL) {
        *step_out = seq_play_step;
    }
    if (sample_cnt_out != NULL) {
        *sample_cnt_out = seq_sample_cnt;
    }
    __enable_irq();
}

void seq_set_playing(bool playing)
{
    uint8_t  sync_step = 0U;
    uint32_t sync_cnt  = 0U;
    bool     drums_running = drums_is_playing();

    if (playing && drums_running) {
        /* Alinea exactamente al paso y muestra vigente de DRUMS */
        drums_get_clock_phase(&sync_step, &sync_cnt);
    }

    __disable_irq();
    if (playing && !seq_playing) {
        seq_play_step   = drums_running ? (uint8_t)(sync_step % SEQ_STEPS) : 0U;
        seq_sample_cnt  = (drums_running && (sync_cnt < seq_samples_step)) ? sync_cnt : 0U;
        seq_active_note = SEQ_NOTE_REST;
        seq_gate_open   = false;
        seq_playing     = true;
    } else if (!playing && seq_playing) {
        seq_playing = false;
        if (seq_gate_open && (seq_active_note != SEQ_NOTE_REST)) {
            uint8_t note_to_stop = seq_active_note;
            seq_active_note = SEQ_NOTE_REST;
            seq_gate_open   = false;
            __enable_irq();
            synth_note_off(note_to_stop);
            return;
        }
    }
    __enable_irq();
}

void seq_toggle_play(void)
{
    seq_set_playing(!seq_playing);
}

bool seq_is_playing(void)
{
    return seq_playing;
}

/*
 * Corre dentro del callback DMA de audio (justo antes de synth_render()) para disparar
 * y soltar notas con precisión de muestra (44.1 kHz) y cero latencia de bloque.
 */
void seq_process_block(uint16_t frames)
{
    if (!seq_playing) {
        return;
    }

    uint32_t sps  = seq_samples_step;
    uint32_t gate = (sps * SEQ_GATE_PERCENT) / 100U;
    if (gate < 1U) {
        gate = 1U;
    }

    for (uint16_t n = 0U; n < frames; n++) {
        if (seq_sample_cnt == 0U) {
            /* Inicio de paso: soltar nota anterior si seguía abierta y disparar la nueva */
            if (seq_gate_open && (seq_active_note != SEQ_NOTE_REST)) {
                synth_note_off(seq_active_note);
                seq_gate_open   = false;
                seq_active_note = SEQ_NOTE_REST;
            }

            uint8_t note = patterns[seq_pattern_idx][seq_play_step];
            if (note != SEQ_NOTE_REST) {
                synth_note_on(note);
                seq_active_note = note;
                seq_gate_open   = true;
            }
        } else if ((seq_sample_cnt == gate) && seq_gate_open) {
            /* Fin del gate (65 %): pasar la nota a Release para oír la cola del SYNTH */
            if (seq_active_note != SEQ_NOTE_REST) {
                synth_note_off(seq_active_note);
            }
            seq_gate_open   = false;
            seq_active_note = SEQ_NOTE_REST;
        }

        seq_sample_cnt++;
        if (seq_sample_cnt >= sps) {
            seq_sample_cnt = 0U;
            seq_play_step  = (uint8_t)((seq_play_step + 1U) % SEQ_STEPS);
        }
    }
}

bool seq_set_pattern(uint8_t pattern_idx)
{
    if (pattern_idx >= SEQ_PATTERN_COUNT) {
        return false;
    }
    seq_pattern_idx = pattern_idx;
    return true;
}

uint8_t seq_get_pattern(void)   { return seq_pattern_idx; }
uint8_t seq_get_edit_step(void) { return seq_edit_step; }
uint8_t seq_get_play_step(void) { return seq_play_step; }
bool    seq_is_rec(void)        { return seq_rec; }

void seq_set_edit_step(uint8_t step_idx)
{
    if (step_idx < SEQ_STEPS) {
        seq_edit_step = step_idx;
    }
}

void seq_move_edit_step(int16_t delta)
{
    int32_t next = ((int32_t)seq_edit_step + (int32_t)delta) % (int32_t)SEQ_STEPS;
    if (next < 0) {
        next += (int32_t)SEQ_STEPS;
    }
    seq_edit_step = (uint8_t)next;
}

void seq_set_rec(bool rec)
{
    seq_rec = rec;
}

void seq_toggle_rec(void)
{
    seq_rec = !seq_rec;
}

bool seq_record_midi_at_edit(uint8_t midi_note)
{
    uint8_t pat  = seq_pattern_idx;
    uint8_t step = seq_edit_step;

    if (midi_note >= 128U) {
        return false;
    }

    /* Si ya estaba esa misma nota en este paso, la borra (REST) sin avanzar */
    if (patterns[pat][step] == midi_note) {
        patterns[pat][step] = SEQ_NOTE_REST;
        return false;
    }

    patterns[pat][step] = midi_note;
    seq_edit_step = (uint8_t)((step + 1U) % SEQ_STEPS); /* Auto-avance */
    return true;
}

bool seq_set_step_note(uint8_t pattern_idx, uint8_t step_idx, uint8_t midi_note)
{
    if ((pattern_idx >= SEQ_PATTERN_COUNT) || (step_idx >= SEQ_STEPS)) {
        return false;
    }
    if ((midi_note >= 128U) && (midi_note != SEQ_NOTE_REST)) {
        return false;
    }
    patterns[pattern_idx][step_idx] = midi_note;
    return true;
}

void seq_clear_step(uint8_t step_idx)
{
    if (step_idx < SEQ_STEPS) {
        patterns[seq_pattern_idx][step_idx] = SEQ_NOTE_REST;
    }
}

void seq_clear_pattern(uint8_t pattern_idx)
{
    if (pattern_idx < SEQ_PATTERN_COUNT) {
        memset(patterns[pattern_idx], SEQ_NOTE_REST, SEQ_STEPS);
    }
}

uint8_t seq_get_step_note(uint8_t pattern_idx, uint8_t step_idx)
{
    if ((pattern_idx >= SEQ_PATTERN_COUNT) || (step_idx >= SEQ_STEPS)) {
        return SEQ_NOTE_REST;
    }
    return patterns[pattern_idx][step_idx];
}

uint16_t seq_get_pattern_mask(uint8_t pattern_idx)
{
    uint16_t mask = 0U;

    if (pattern_idx >= SEQ_PATTERN_COUNT) {
        return 0U;
    }
    for (uint8_t s = 0U; s < SEQ_STEPS; s++) {
        if (patterns[pattern_idx][s] != SEQ_NOTE_REST) {
            mask |= (uint16_t)(1U << s);
        }
    }
    return mask;
}

const char *seq_pattern_name(uint8_t pattern_idx)
{
    if (pattern_idx >= SEQ_PATTERN_COUNT) {
        return "---";
    }
    return pattern_names[pattern_idx];
}

void seq_format_note(uint8_t midi_note, char *buf, uint32_t size)
{
    if ((buf == NULL) || (size == 0U)) {
        return;
    }
    if ((midi_note == SEQ_NOTE_REST) || (midi_note >= 128U)) {
        (void)snprintf(buf, size, "---");
        return;
    }
    int octave = ((int)midi_note / 12) - 1;
    uint8_t semitone = (uint8_t)(midi_note % 12U);
    (void)snprintf(buf, size, "%s%d", chromatic_names[semitone], octave);
}
