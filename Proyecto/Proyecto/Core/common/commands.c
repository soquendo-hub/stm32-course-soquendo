/* Core/common/commands.c — ejecuta los comandos de consola sin depender del transporte UART
 * Autor: Steven Arley Oquendo Rave
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "commands.h"
#include "heartbeat.h"
#include "audio.h"
#include "synth.h"
#include "drums.h"
#include "controls.h"
#include "oled.h"

#define TONE_MIN_HZ  20U
#define TONE_MAX_HZ  20000U

static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size);
static void cmd_tone(const cmd_t *cmd, char *reply, size_t size);
static void cmd_synth(const cmd_t *cmd, char *reply, size_t size);
static void cmd_drums(const cmd_t *cmd, char *reply, size_t size);
static bool parse_long(const char *text, long *value);

void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size)
{
    if ((cmd == NULL) || (reply == NULL) || (reply_size == 0U)) {
        return;
    }

    if (cmd->too_many_args) {
        (void)snprintf(reply, reply_size, "error: too many arguments");
        return;
    }

    switch (cmd->id) {
    case CMD_HELP:
        (void)snprintf(reply, reply_size,
                       "Comandos disponibles:\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s\r\n"
                       "  %-28s %s",
                       "help",                       "Muestra esta ayuda.",
                       "info",                       "Relojes, uptime, blinky, DMA I2S y OLED.",
                       "inputs",                     "Estado en vivo de 12 botones y 3 encoders.",
                       "blinky <ms>",                "Ajusta heartbeat (50..5000 ms).",
                       "tone <hz>",                  "Tono seno de prueba (0=off, 20..20000 Hz).",
                       "synth status|chord|stop",    "Estado, acorde C-E-G o soltar notas.",
                       "synth note|off <0..11>",     "Dispara o suelta tecla (0=C..11=B).",
                       "synth wave <saw|sqr|tri|sin>", "Cambia forma de onda.",
                       "synth oct|cutoff|res|attack|release", "Ajusta parametros del synth.",
                       "drums status|play|stop",     "Estado o Play/Stop de la bateria.",
                       "drums pad <0..7>|pat <0..3>", "Dispara pad o selecciona ritmo.",
                       "drums bpm|vol|pitch|kit",    "Ajusta BPM, volumen, pitch o kit.");
        break;

    case CMD_INFO:
        (void)snprintf(reply, reply_size,
                       "SYSCLK=%lu Hz | PCLK1=%lu Hz | uptime=%lu ms | blinky=%lu ms | audio_irq=%lu | oled=%s",
                       (unsigned long)HAL_RCC_GetSysClockFreq(),
                       (unsigned long)HAL_RCC_GetPCLK1Freq(),
                       (unsigned long)HAL_GetTick(),
                       (unsigned long)heartbeat_get_period(),
                       (unsigned long)audio_get_irq_count(),
                       oled_is_ready() ? "OK" : "OFF");
        break;

    case CMD_BLINKY:
        cmd_blinky(cmd, reply, reply_size);
        break;

    case CMD_TONE:
        cmd_tone(cmd, reply, reply_size);
        break;

    case CMD_SYNTH:
        cmd_synth(cmd, reply, reply_size);
        break;

    case CMD_DRUMS:
        cmd_drums(cmd, reply, reply_size);
        break;

    case CMD_INPUTS:
        (void)snprintf(reply, reply_size,
                       "KEYS=0x%03X | ENC1(TIM3)=%u SW=%u | ENC2(TIM4)=%u SW=%u | ENC3(TIM1)=%u SW=%u",
                       (unsigned int)controls_get_keys_mask(),
                       (unsigned int)controls_get_enc_raw_cnt(ENC_1),
                       controls_is_enc_sw_down(ENC_1) ? 1U : 0U,
                       (unsigned int)controls_get_enc_raw_cnt(ENC_2),
                       controls_is_enc_sw_down(ENC_2) ? 1U : 0U,
                       (unsigned int)controls_get_enc_raw_cnt(ENC_3),
                       controls_is_enc_sw_down(ENC_3) ? 1U : 0U);
        break;

    case CMD_UNKNOWN:
    default:
        (void)snprintf(reply, reply_size, "error: comando desconocido '%s' (escribe help)", cmd->name);
        break;
    }
}

static bool parse_long(const char *text, long *value)
{
    char *end = NULL;
    long parsed;

    if ((text == NULL) || (value == NULL)) {
        return false;
    }
    parsed = strtol(text, &end, 10);
    if ((end == text) || (*end != '\0')) {
        return false;
    }
    *value = parsed;
    return true;
}

static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size)
{
    long period_ms;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "uso: blinky <ms>");
        return;
    }

    if (!parse_long(cmd->argv[0], &period_ms)) {
        (void)snprintf(reply, size, "error: '%s' no es un numero valido", cmd->argv[0]);
    } else if ((period_ms < 0L) || !heartbeat_set_period((uint32_t)period_ms)) {
        (void)snprintf(reply, size, "error: blinky acepta entre %u y %u ms",
                       HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS);
    } else {
        (void)snprintf(reply, size, "ok: blinky = %ld ms", period_ms);
    }
}

static void cmd_tone(const cmd_t *cmd, char *reply, size_t size)
{
    long freq_hz;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "uso: tone <hz> (0 = silencio, %u..%u Hz)",
                       TONE_MIN_HZ, TONE_MAX_HZ);
        return;
    }

    if (!parse_long(cmd->argv[0], &freq_hz)) {
        (void)snprintf(reply, size, "error: '%s' no es un numero valido", cmd->argv[0]);
    } else if (freq_hz == 0L) {
        audio_set_test_tone(0U);
        (void)snprintf(reply, size, "ok: tono de prueba desactivado (modo synth)");
    } else if ((freq_hz < (long)TONE_MIN_HZ) || (freq_hz > (long)TONE_MAX_HZ)) {
        (void)snprintf(reply, size, "error: tone acepta 0 o entre %u y %u Hz",
                       TONE_MIN_HZ, TONE_MAX_HZ);
    } else {
        audio_set_test_tone((uint32_t)freq_hz);
        (void)snprintf(reply, size, "ok: tono seno = %ld Hz", freq_hz);
    }
}

static void cmd_synth(const cmd_t *cmd, char *reply, size_t size)
{
    long val;

    if (cmd->argc < 1U) {
        (void)snprintf(reply, size, "uso: synth <status|note|off|chord|stop|panic|wave|oct|cutoff|res|attack|release>");
        return;
    }

    /* Asegura salir del modo tono de prueba al usar comandos de síntesis */
    audio_set_test_tone(0U);

    if (strcmp(cmd->argv[0], "status") == 0) {
        (void)snprintf(reply, size,
                       "SYNTH | wave=%s | oct=%u | cutoff=%u Hz | res=%s | A=%u ms | R=%u ms | voices=%u/%u | last=%s",
                       synth_wave_name(synth_get_wave()),
                       (unsigned int)synth_get_octave(),
                       (unsigned int)synth_get_cutoff_hz(),
                       synth_res_name(synth_get_resonance()),
                       (unsigned int)synth_get_attack_ms(),
                       (unsigned int)synth_get_release_ms(),
                       (unsigned int)synth_get_active_voices(),
                       (unsigned int)SYNTH_MAX_VOICES,
                       synth_get_last_note_name());
        return;
    }

    if (strcmp(cmd->argv[0], "chord") == 0) {
        synth_key_on(0U); /* C */
        synth_key_on(4U); /* E */
        synth_key_on(7U); /* G */
        (void)snprintf(reply, size, "ok: acorde C-E-G disparado en octava %u",
                       (unsigned int)synth_get_octave());
        return;
    }

    if (strcmp(cmd->argv[0], "stop") == 0) {
        synth_all_notes_off(false);
        (void)snprintf(reply, size, "ok: todas las notas en Release");
        return;
    }

    if (strcmp(cmd->argv[0], "panic") == 0) {
        synth_all_notes_off(true);
        (void)snprintf(reply, size, "ok: silencio inmediato");
        return;
    }

    if (cmd->argc != 2U) {
        (void)snprintf(reply, size, "error: falta valor para 'synth %s'", cmd->argv[0]);
        return;
    }

    if (strcmp(cmd->argv[0], "note") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || (val > 11L)) {
            (void)snprintf(reply, size, "error: tecla debe estar entre 0 (C) y 11 (B)");
        } else {
            synth_key_on((uint8_t)val);
            (void)snprintf(reply, size, "ok: note ON %s", synth_get_last_note_name());
        }
        return;
    }

    if (strcmp(cmd->argv[0], "off") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || (val > 11L)) {
            (void)snprintf(reply, size, "error: tecla debe estar entre 0 (C) y 11 (B)");
        } else {
            synth_key_off((uint8_t)val);
            (void)snprintf(reply, size, "ok: note OFF tecla %ld", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "wave") == 0) {
        if (strcmp(cmd->argv[1], "saw") == 0) {
            synth_set_wave(SYNTH_WAVE_SAW);
        } else if (strcmp(cmd->argv[1], "sqr") == 0) {
            synth_set_wave(SYNTH_WAVE_SQUARE);
        } else if (strcmp(cmd->argv[1], "tri") == 0) {
            synth_set_wave(SYNTH_WAVE_TRIANGLE);
        } else if (strcmp(cmd->argv[1], "sin") == 0) {
            synth_set_wave(SYNTH_WAVE_SINE);
        } else {
            (void)snprintf(reply, size, "error: wave acepta saw|sqr|tri|sin");
            return;
        }
        (void)snprintf(reply, size, "ok: wave = %s", synth_wave_name(synth_get_wave()));
        return;
    }

    if (strcmp(cmd->argv[0], "res") == 0) {
        if (strcmp(cmd->argv[1], "low") == 0) {
            synth_set_resonance(SYNTH_RES_LOW);
        } else if (strcmp(cmd->argv[1], "med") == 0) {
            synth_set_resonance(SYNTH_RES_MED);
        } else if (strcmp(cmd->argv[1], "high") == 0) {
            synth_set_resonance(SYNTH_RES_HIGH);
        } else {
            (void)snprintf(reply, size, "error: res acepta low|med|high");
            return;
        }
        (void)snprintf(reply, size, "ok: res = %s", synth_res_name(synth_get_resonance()));
        return;
    }

    if (strcmp(cmd->argv[0], "oct") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !synth_set_octave((uint8_t)val)) {
            (void)snprintf(reply, size, "error: oct acepta %u..%u",
                           SYNTH_MIN_OCTAVE, SYNTH_MAX_OCTAVE);
        } else {
            (void)snprintf(reply, size, "ok: oct = %ld", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "cutoff") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !synth_set_cutoff_hz((uint16_t)val)) {
            (void)snprintf(reply, size, "error: cutoff acepta %u..%u Hz",
                           SYNTH_MIN_CUTOFF_HZ, SYNTH_MAX_CUTOFF_HZ);
        } else {
            (void)snprintf(reply, size, "ok: cutoff = %ld Hz", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "attack") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !synth_set_attack_ms((uint16_t)val)) {
            (void)snprintf(reply, size, "error: attack acepta %u..%u ms",
                           SYNTH_MIN_ATTACK_MS, SYNTH_MAX_ATTACK_MS);
        } else {
            (void)snprintf(reply, size, "ok: attack = %ld ms", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "release") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !synth_set_release_ms((uint16_t)val)) {
            (void)snprintf(reply, size, "error: release acepta %u..%u ms",
                           SYNTH_MIN_RELEASE_MS, SYNTH_MAX_RELEASE_MS);
        } else {
            (void)snprintf(reply, size, "ok: release = %ld ms", val);
        }
        return;
    }

    (void)snprintf(reply, size, "error: subcomando synth desconocido '%s'", cmd->argv[0]);
}

static void cmd_drums(const cmd_t *cmd, char *reply, size_t size)
{
    long val;

    if (cmd->argc < 1U) {
        (void)snprintf(reply, size, "uso: drums <status|play|stop|pad|pat|bpm|vol|pitch|kit>");
        return;
    }

    audio_set_test_tone(0U);

    if (strcmp(cmd->argv[0], "status") == 0) {
        (void)snprintf(reply, size,
                       "DRUMS | %s | BPM=%u | vol=%u%% | pitch=%u%% | kit=%s | pat=%s | step=%u/16 | last=%s",
                       drums_is_playing() ? "PLAY" : "STOP",
                       (unsigned int)drums_get_bpm(),
                       (unsigned int)drums_get_volume(),
                       (unsigned int)drums_get_pitch_pct(),
                       drums_kit_name(drums_get_kit()),
                       drums_pattern_name(drums_get_pattern()),
                       (unsigned int)(drums_get_current_step() + 1U),
                       drums_get_last_pad_name());
        return;
    }

    if (strcmp(cmd->argv[0], "play") == 0) {
        drums_set_playing(true);
        (void)snprintf(reply, size, "ok: drums PLAY (%s @ %u BPM)",
                       drums_pattern_name(drums_get_pattern()),
                       (unsigned int)drums_get_bpm());
        return;
    }

    if (strcmp(cmd->argv[0], "stop") == 0) {
        drums_set_playing(false);
        (void)snprintf(reply, size, "ok: drums STOP");
        return;
    }

    if (cmd->argc != 2U) {
        (void)snprintf(reply, size, "error: falta valor para 'drums %s'", cmd->argv[0]);
        return;
    }

    if (strcmp(cmd->argv[0], "pad") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || (val >= (long)DRUMS_PAD_COUNT)) {
            (void)snprintf(reply, size, "error: pad acepta 0..7");
        } else {
            drums_trigger((drum_pad_t)val);
            (void)snprintf(reply, size, "ok: pad %ld (%s)", val, drums_pad_name((drum_pad_t)val));
        }
        return;
    }

    if (strcmp(cmd->argv[0], "pat") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || (val >= (long)DRUMS_PATTERN_COUNT)) {
            (void)snprintf(reply, size, "error: pat acepta 0..3 (0=ROCK, 1=HOUSE, 2=FUNK, 3=DEMBOW)");
        } else {
            drums_select_pattern((uint8_t)val, true);
            (void)snprintf(reply, size, "ok: ritmo %ld (%s) PLAY", val, drums_pattern_name((uint8_t)val));
        }
        return;
    }

    if (strcmp(cmd->argv[0], "bpm") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !drums_set_bpm((uint16_t)val)) {
            (void)snprintf(reply, size, "error: bpm acepta %u..%u", DRUMS_MIN_BPM, DRUMS_MAX_BPM);
        } else {
            (void)snprintf(reply, size, "ok: bpm = %ld", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "vol") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !drums_set_volume((uint8_t)val)) {
            (void)snprintf(reply, size, "error: vol acepta 0..100");
        } else {
            (void)snprintf(reply, size, "ok: drums vol = %ld%%", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "pitch") == 0) {
        if (!parse_long(cmd->argv[1], &val) || (val < 0L) || !drums_set_pitch_pct((uint16_t)val)) {
            (void)snprintf(reply, size, "error: pitch acepta %u..%u%%",
                           DRUMS_MIN_PITCH_PCT, DRUMS_MAX_PITCH_PCT);
        } else {
            (void)snprintf(reply, size, "ok: drums pitch = %ld%%", val);
        }
        return;
    }

    if (strcmp(cmd->argv[0], "kit") == 0) {
        if (strcmp(cmd->argv[1], "elec") == 0) {
            drums_set_kit(DRUM_KIT_ELEC);
        } else if (strcmp(cmd->argv[1], "acou") == 0) {
            drums_set_kit(DRUM_KIT_ACOU);
        } else if (strcmp(cmd->argv[1], "lofi") == 0) {
            drums_set_kit(DRUM_KIT_LOFI);
        } else {
            (void)snprintf(reply, size, "error: kit acepta elec|acou|lofi");
            return;
        }
        (void)snprintf(reply, size, "ok: drums kit = %s", drums_kit_name(drums_get_kit()));
        return;
    }

    (void)snprintf(reply, size, "error: subcomando drums desconocido '%s'", cmd->argv[0]);
}
