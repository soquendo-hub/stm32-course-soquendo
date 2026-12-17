/* Core/common/oled.c — driver gráfico SH1106 (128x64, I2C1) con refresco incremental por página
 * Autor: Steven Arley Oquendo Rave
 *
 * NOTA TÉCNICA SH1106:
 * - A diferencia del SSD1306, la RAM interna del SH1106 tiene 132 columnas (offset = 2).
 * - Se actualiza página por página (8 páginas x 128 bytes). Enviar 1 página por turno (~3 ms
 *   a 400 kHz) mantiene el bucle principal ágil para botones (5 ms) y sin afectar al audio I2S.
 */
#include <stdio.h>
#include <string.h>
#include "i2c.h"
#include "oled.h"
#include "synth.h"
#include "drums.h"

#define OLED_ADDR_PRIMARY    (0x3CU << 1U)
#define OLED_ADDR_SECONDARY  (0x3DU << 1U)
#define OLED_I2C_TIMEOUT_MS  20U
#define SH1106_COL_OFFSET    2U            /* Offset físico de columna del controlador SH1106 */

/* Framebuffer local en RAM: 8 páginas x 128 columnas = 1024 bytes */
static uint8_t  oled_fb[OLED_PAGES * OLED_WIDTH];
static uint16_t oled_addr     = 0U;
static bool     oled_ready    = false;
static bool     oled_dirty    = false;
static uint8_t  oled_cur_page = 0U;

/* Fuente compacta 5x7 en Flash para ASCII 32 (' ') .. 95 ('_') (bit 0 = fila superior) */
static const uint8_t font5x7[64][5] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00 }, /* 32 ' ' */
    { 0x00, 0x00, 0x5F, 0x00, 0x00 }, /* 33 '!' */
    { 0x00, 0x07, 0x00, 0x07, 0x00 }, /* 34 '"' */
    { 0x14, 0x7F, 0x14, 0x7F, 0x14 }, /* 35 '#' */
    { 0x24, 0x2A, 0x7F, 0x2A, 0x12 }, /* 36 '$' */
    { 0x23, 0x13, 0x08, 0x64, 0x62 }, /* 37 '%' */
    { 0x36, 0x49, 0x55, 0x22, 0x50 }, /* 38 '&' */
    { 0x00, 0x05, 0x03, 0x00, 0x00 }, /* 39 ''' */
    { 0x00, 0x1C, 0x22, 0x41, 0x00 }, /* 40 '(' */
    { 0x00, 0x41, 0x22, 0x1C, 0x00 }, /* 41 ')' */
    { 0x14, 0x08, 0x3E, 0x08, 0x14 }, /* 42 '*' */
    { 0x08, 0x08, 0x3E, 0x08, 0x08 }, /* 43 '+' */
    { 0x00, 0x50, 0x30, 0x00, 0x00 }, /* 44 ',' */
    { 0x08, 0x08, 0x08, 0x08, 0x08 }, /* 45 '-' */
    { 0x00, 0x60, 0x60, 0x00, 0x00 }, /* 46 '.' */
    { 0x20, 0x10, 0x08, 0x04, 0x02 }, /* 47 '/' */
    { 0x3E, 0x51, 0x49, 0x45, 0x3E }, /* 48 '0' */
    { 0x00, 0x42, 0x7F, 0x40, 0x00 }, /* 49 '1' */
    { 0x42, 0x61, 0x51, 0x49, 0x46 }, /* 50 '2' */
    { 0x21, 0x41, 0x45, 0x4B, 0x31 }, /* 51 '3' */
    { 0x18, 0x14, 0x12, 0x7F, 0x10 }, /* 52 '4' */
    { 0x27, 0x45, 0x45, 0x45, 0x39 }, /* 53 '5' */
    { 0x3C, 0x4A, 0x49, 0x49, 0x30 }, /* 54 '6' */
    { 0x01, 0x71, 0x09, 0x05, 0x03 }, /* 55 '7' */
    { 0x36, 0x49, 0x49, 0x49, 0x36 }, /* 56 '8' */
    { 0x06, 0x49, 0x49, 0x29, 0x1E }, /* 57 '9' */
    { 0x00, 0x36, 0x36, 0x00, 0x00 }, /* 58 ':' */
    { 0x00, 0x56, 0x36, 0x00, 0x00 }, /* 59 ';' */
    { 0x08, 0x14, 0x22, 0x41, 0x00 }, /* 60 '<' */
    { 0x14, 0x14, 0x14, 0x14, 0x14 }, /* 61 '=' */
    { 0x00, 0x41, 0x22, 0x14, 0x08 }, /* 62 '>' */
    { 0x02, 0x01, 0x51, 0x09, 0x06 }, /* 63 '?' */
    { 0x32, 0x49, 0x79, 0x41, 0x3E }, /* 64 '@' */
    { 0x7E, 0x11, 0x11, 0x11, 0x7E }, /* 65 'A' */
    { 0x7F, 0x49, 0x49, 0x49, 0x36 }, /* 66 'B' */
    { 0x3E, 0x41, 0x41, 0x41, 0x22 }, /* 67 'C' */
    { 0x7F, 0x41, 0x41, 0x22, 0x1C }, /* 68 'D' */
    { 0x7F, 0x49, 0x49, 0x49, 0x41 }, /* 69 'E' */
    { 0x7F, 0x09, 0x09, 0x09, 0x01 }, /* 70 'F' */
    { 0x3E, 0x41, 0x49, 0x49, 0x7A }, /* 71 'G' */
    { 0x7F, 0x08, 0x08, 0x08, 0x7F }, /* 72 'H' */
    { 0x00, 0x41, 0x7F, 0x41, 0x00 }, /* 73 'I' */
    { 0x20, 0x40, 0x41, 0x3F, 0x01 }, /* 74 'J' */
    { 0x7F, 0x08, 0x14, 0x22, 0x41 }, /* 75 'K' */
    { 0x7F, 0x40, 0x40, 0x40, 0x40 }, /* 76 'L' */
    { 0x7F, 0x02, 0x0C, 0x02, 0x7F }, /* 77 'M' */
    { 0x7F, 0x04, 0x08, 0x10, 0x7F }, /* 78 'N' */
    { 0x3E, 0x41, 0x41, 0x41, 0x3E }, /* 79 'O' */
    { 0x7F, 0x09, 0x09, 0x09, 0x06 }, /* 80 'P' */
    { 0x3E, 0x41, 0x51, 0x21, 0x5E }, /* 81 'Q' */
    { 0x7F, 0x09, 0x19, 0x29, 0x46 }, /* 82 'R' */
    { 0x46, 0x49, 0x49, 0x49, 0x31 }, /* 83 'S' */
    { 0x01, 0x01, 0x7F, 0x01, 0x01 }, /* 84 'T' */
    { 0x3F, 0x40, 0x40, 0x40, 0x3F }, /* 85 'U' */
    { 0x1F, 0x20, 0x40, 0x20, 0x1F }, /* 86 'V' */
    { 0x3F, 0x40, 0x38, 0x40, 0x3F }, /* 87 'W' */
    { 0x63, 0x14, 0x08, 0x14, 0x63 }, /* 88 'X' */
    { 0x07, 0x08, 0x70, 0x08, 0x07 }, /* 89 'Y' */
    { 0x61, 0x51, 0x49, 0x45, 0x43 }, /* 90 'Z' */
    { 0x00, 0x7F, 0x41, 0x41, 0x00 }, /* 91 '[' */
    { 0x02, 0x04, 0x08, 0x10, 0x20 }, /* 92 '\' */
    { 0x00, 0x41, 0x41, 0x7F, 0x00 }, /* 93 ']' */
    { 0x04, 0x02, 0x01, 0x02, 0x04 }, /* 94 '^' */
    { 0x40, 0x40, 0x40, 0x40, 0x40 }  /* 95 '_' */
};

/* Prototipos privados de bajo nivel I2C/SH1106 */
static bool    oled_send_cmds(const uint8_t *cmds, uint16_t len);
static bool    oled_send_page(uint8_t page);
static uint8_t scale_percent(uint32_t value, uint32_t min_val, uint32_t max_val);

bool oled_init(void)
{
    static const uint8_t init_seq[] = {
        0xAEU,        /* Display OFF */
        0x02U,        /* Columna baja = 2 (offset SH1106) */
        0x10U,        /* Columna alta = 0 */
        0x40U,        /* Start line = 0 */
        0xB0U,        /* Página = 0 */
        0x81U, 0xCFU, /* Contraste alto */
        0xA1U,        /* Segment remap (izq -> der) */
        0xA6U,        /* Modo normal (no invertido) */
        0xA8U, 0x3FU, /* Multiplex = 64 filas */
        0xADU, 0x8BU, /* DC-DC interno ON (SH1106) */
        0x33U,        /* Voltaje bomba de carga */
        0xC8U,        /* Escaneo COM normal (arriba -> abajo) */
        0xD3U, 0x00U, /* Display offset = 0 */
        0xD5U, 0x80U, /* Frecuencia de reloj interna */
        0xD9U, 0x1FU, /* Periodo de pre-carga */
        0xDAU, 0x12U, /* Configuración pines COM */
        0xDBU, 0x40U, /* Nivel VCOMH */
        0xAFU         /* Display ON */
    };

    oled_ready = false;

    if (HAL_I2C_IsDeviceReady(&hi2c1, OLED_ADDR_PRIMARY, 2U, OLED_I2C_TIMEOUT_MS) == HAL_OK) {
        oled_addr = OLED_ADDR_PRIMARY;
    } else if (HAL_I2C_IsDeviceReady(&hi2c1, OLED_ADDR_SECONDARY, 2U, OLED_I2C_TIMEOUT_MS) == HAL_OK) {
        oled_addr = OLED_ADDR_SECONDARY;
    } else {
        return false; /* Pantalla ausente: el sintetizador sigue operando normalmente */
    }

    if (!oled_send_cmds(init_seq, (uint16_t)(sizeof init_seq))) {
        return false;
    }

    oled_ready = true;
    oled_clear();
    for (uint8_t p = 0U; p < OLED_PAGES; p++) {
        (void)oled_send_page(p);
    }
    oled_dirty    = false;
    oled_cur_page = 0U;
    return true;
}

bool oled_is_ready(void)
{
    return oled_ready;
}

bool oled_is_flushing(void)
{
    return oled_dirty;
}

void oled_clear(void)
{
    memset(oled_fb, 0, sizeof oled_fb);
}

void oled_draw_pixel(uint8_t x, uint8_t y, bool on)
{
    if ((x >= OLED_WIDTH) || (y >= OLED_HEIGHT)) {
        return;
    }
    uint16_t idx = (uint16_t)(((uint16_t)(y >> 3U) * OLED_WIDTH) + x);
    uint8_t  bit = (uint8_t)(1U << (y & 7U));
    if (on) {
        oled_fb[idx] |= bit;
    } else {
        oled_fb[idx] &= (uint8_t)(~bit);
    }
}

void oled_draw_hline(uint8_t x, uint8_t y, uint8_t len)
{
    for (uint8_t i = 0U; i < len; i++) {
        oled_draw_pixel((uint8_t)(x + i), y, true);
    }
}

void oled_draw_vline(uint8_t x, uint8_t y, uint8_t len)
{
    for (uint8_t i = 0U; i < len; i++) {
        oled_draw_pixel(x, (uint8_t)(y + i), true);
    }
}

void oled_draw_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    if ((w < 2U) || (h < 2U)) {
        return;
    }
    oled_draw_hline(x, y, w);
    oled_draw_hline(x, (uint8_t)(y + h - 1U), w);
    oled_draw_vline(x, y, h);
    oled_draw_vline((uint8_t)(x + w - 1U), y, h);
}

void oled_fill_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on)
{
    for (uint8_t row = 0U; row < h; row++) {
        for (uint8_t col = 0U; col < w; col++) {
            oled_draw_pixel((uint8_t)(x + col), (uint8_t)(y + row), on);
        }
    }
}

void oled_draw_bar(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t percent)
{
    if ((w < 4U) || (h < 4U)) {
        return;
    }
    if (percent > 100U) {
        percent = 100U;
    }
    oled_draw_rect(x, y, w, h);
    uint8_t inner_w = (uint8_t)(w - 4U);
    uint8_t fill_w  = (uint8_t)(((uint32_t)inner_w * percent) / 100U);
    if (fill_w > 0U) {
        oled_fill_rect((uint8_t)(x + 2U), (uint8_t)(y + 2U), fill_w, (uint8_t)(h - 4U), true);
    }
}

void oled_draw_text(uint8_t x, uint8_t y, const char *text)
{
    if (text == NULL) {
        return;
    }

    uint8_t cursor_x = x;
    while (*text != '\0') {
        char c = *text++;
        if ((c >= 'a') && (c <= 'z')) {
            c = (char)(c - ('a' - 'A')); /* Convierte minúsculas a mayúsculas */
        }
        if ((c < ' ') || (c > '_')) {
            c = '?';
        }
        const uint8_t *glyph = font5x7[(uint8_t)(c - ' ')];
        for (uint8_t col = 0U; col < 5U; col++) {
            uint8_t bits = glyph[col];
            for (uint8_t row = 0U; row < 7U; row++) {
                if ((bits & (uint8_t)(1U << row)) != 0U) {
                    oled_draw_pixel((uint8_t)(cursor_x + col), (uint8_t)(y + row), true);
                }
            }
        }
        cursor_x = (uint8_t)(cursor_x + 6U); /* 5 px de carácter + 1 px de espacio */
        if (cursor_x >= OLED_WIDTH) {
            break;
        }
    }
}

void oled_mark_dirty(void)
{
    oled_dirty    = true;
    oled_cur_page = 0U;
}

bool oled_flush_step(void)
{
    if (!oled_ready || !oled_dirty) {
        return false;
    }

    (void)oled_send_page(oled_cur_page);
    oled_cur_page++;
    if (oled_cur_page >= OLED_PAGES) {
        oled_cur_page = 0U;
        oled_dirty    = false;
        return false;
    }
    return true;
}

void oled_render_synth(uint8_t page, uint8_t octave,
                       const char *wave_name, uint8_t wave_idx,
                       uint16_t cutoff_hz, const char *res_name,
                       uint16_t attack_ms, uint16_t release_ms,
                       const char *last_note, uint8_t active_voices,
                       uint8_t max_voices)
{
    char buf[24];

    oled_clear();

    /* 1. Barra superior (0..13 px): [SYNTH] Oct:4 P:1/2 */
    (void)snprintf(buf, sizeof buf, "[SYNTH] OCT:%u P:%u/2",
                   (unsigned int)octave, (unsigned int)page);
    oled_draw_text(2U, 3U, buf);
    oled_draw_hline(0U, 13U, OLED_WIDTH);

    /* Separador vertical entre Enc 2 (izq) y Enc 3 (der) */
    oled_draw_vline(63U, 14U, 38U);

    if (page == 1U) {
        /* Mitad izquierda (Enc 2): Forma de Onda */
        oled_draw_text(2U, 17U, "WAVE");
        oled_draw_text(2U, 27U, (wave_name != NULL) ? wave_name : "---");
        oled_draw_bar(2U, 39U, 58U, 10U, (uint8_t)(((uint32_t)(wave_idx + 1U) * 100U) / 4U));

        /* Mitad derecha (Enc 3): Cutoff + Resonancia */
        (void)snprintf(buf, sizeof buf, "CUT R:%s", (res_name != NULL) ? res_name : "-");
        oled_draw_text(66U, 17U, buf);
        (void)snprintf(buf, sizeof buf, "%uHZ", (unsigned int)cutoff_hz);
        oled_draw_text(66U, 27U, buf);
        oled_draw_bar(66U, 39U, 60U, 10U,
                      scale_percent(cutoff_hz, SYNTH_MIN_CUTOFF_HZ, SYNTH_MAX_CUTOFF_HZ));
    } else {
        /* Mitad izquierda (Enc 2): Attack */
        oled_draw_text(2U, 17U, "ATTACK");
        (void)snprintf(buf, sizeof buf, "%uMS", (unsigned int)attack_ms);
        oled_draw_text(2U, 27U, buf);
        oled_draw_bar(2U, 39U, 58U, 10U,
                      scale_percent(attack_ms, SYNTH_MIN_ATTACK_MS, SYNTH_MAX_ATTACK_MS));

        /* Mitad derecha (Enc 3): Release */
        oled_draw_text(66U, 17U, "RELEASE");
        (void)snprintf(buf, sizeof buf, "%uMS", (unsigned int)release_ms);
        oled_draw_text(66U, 27U, buf);
        oled_draw_bar(66U, 39U, 60U, 10U,
                      scale_percent(release_ms, SYNTH_MIN_RELEASE_MS, SYNTH_MAX_RELEASE_MS));
    }

    /* Franja inferior (52..63 px): última nota y voces activas */
    oled_draw_hline(0U, 52U, OLED_WIDTH);
    (void)snprintf(buf, sizeof buf, "NOTE:%-4s VOZ:%u/%u",
                   (last_note != NULL) ? last_note : "---",
                   (unsigned int)active_voices,
                   (unsigned int)max_voices);
    oled_draw_text(2U, 55U, buf);

    oled_mark_dirty();
}

void oled_render_drums(uint16_t bpm, bool playing,
                       uint8_t volume_pct, uint16_t pitch_pct,
                       const char *kit_name, const char *pattern_name,
                       uint8_t step_idx, const char *last_pad)
{
    char buf[24];

    oled_clear();

    /* 1. Barra superior (0..13 px): [DRUMS] 120BPM PLY */
    (void)snprintf(buf, sizeof buf, "[DRUMS] %3uBPM %s",
                   (unsigned int)bpm, playing ? "PLY" : "STP");
    oled_draw_text(2U, 3U, buf);
    oled_draw_hline(0U, 13U, OLED_WIDTH);

    /* Separador vertical entre Enc 2 (izq) y Enc 3 (der) */
    oled_draw_vline(63U, 14U, 38U);

    /* Mitad izquierda (Enc 2): Volumen + Play/Stop */
    oled_draw_text(2U, 17U, "VOL");
    (void)snprintf(buf, sizeof buf, "%u%%", (unsigned int)volume_pct);
    oled_draw_text(2U, 27U, buf);
    oled_draw_bar(2U, 39U, 58U, 10U, volume_pct);

    /* Mitad derecha (Enc 3): Pitch + Kit */
    (void)snprintf(buf, sizeof buf, "PIT %s", (kit_name != NULL) ? kit_name : "-");
    oled_draw_text(66U, 17U, buf);
    (void)snprintf(buf, sizeof buf, "%u%%", (unsigned int)pitch_pct);
    oled_draw_text(66U, 27U, buf);
    oled_draw_bar(66U, 39U, 60U, 10U,
                  scale_percent(pitch_pct, DRUMS_MIN_PITCH_PCT, DRUMS_MAX_PITCH_PCT));

    /* Franja inferior (52..63 px): último pad + ritmo + paso actual (01..16) */
    oled_draw_hline(0U, 52U, OLED_WIDTH);
    (void)snprintf(buf, sizeof buf, "%-5s %-6s S%02u",
                   (last_pad != NULL) ? last_pad : "---",
                   (pattern_name != NULL) ? pattern_name : "---",
                   (unsigned int)(step_idx + 1U));
    oled_draw_text(2U, 55U, buf);

    oled_mark_dirty();
}

void oled_render_seq(uint16_t bpm, bool playing, bool rec,
                     uint8_t pat_idx, const char *pat_name,
                     uint8_t edit_step, uint8_t play_step,
                     uint16_t step_mask, const char *edit_note_str)
{
    char buf[24];

    oled_clear();

    /* 1. Barra superior (0..13 px): [SEQ] 120BPM PLY REC */
    (void)snprintf(buf, sizeof buf, "[SEQ] %3u %s %s",
                   (unsigned int)bpm,
                   playing ? "PLY" : "STP",
                   rec ? "REC" : "   ");
    oled_draw_text(2U, 3U, buf);
    oled_draw_hline(0U, 13U, OLED_WIDTH);

    /* 2. Info Patrón (izq) y Paso seleccionado (der) */
    (void)snprintf(buf, sizeof buf, "PAT:%u/8", (unsigned int)(pat_idx + 1U));
    oled_draw_text(2U, 16U, buf);
    oled_draw_text(2U, 25U, (pat_name != NULL) ? pat_name : "---");

    oled_draw_vline(63U, 14U, 20U);

    (void)snprintf(buf, sizeof buf, "STP:%02u/16", (unsigned int)(edit_step + 1U));
    oled_draw_text(66U, 16U, buf);
    (void)snprintf(buf, sizeof buf, "NOT:%s", (edit_note_str != NULL) ? edit_note_str : "---");
    oled_draw_text(66U, 25U, buf);

    /* 3. Grilla visual de 16 pasos (16 x 8 px = 128 px exactos) */
    for (uint8_t s = 0U; s < 16U; s++) {
        uint8_t x = (uint8_t)(s * 8U);
        bool has_note = ((step_mask & (uint16_t)(1U << s)) != 0U);

        /* Cursor superior de reproducción corriendo en vivo */
        if (playing && (s == play_step)) {
            oled_fill_rect(x, 36U, 7U, 2U, true);
        }

        /* Caja del paso: rellena si tiene nota, solo borde si es silencio */
        oled_draw_rect(x, 39U, 7U, 11U);
        if (has_note) {
            oled_fill_rect((uint8_t)(x + 2U), 41U, 3U, 7U, true);
        }

        /* Marcador inferior del paso seleccionado para editar (Enc 3) */
        if (s == edit_step) {
            oled_fill_rect(x, 52U, 7U, 2U, true);
        }
    }

    /* 4. Franja de ayuda inferior */
    oled_draw_text(2U, 56U, rec ? "REC:ON  KEY=GRAB/BORR" : "REC:OFF E3SW=REC");

    oled_mark_dirty();
}

/* ---- Funciones privadas I2C / SH1106 ---- */

static bool oled_send_cmds(const uint8_t *cmds, uint16_t len)
{
    uint8_t packet[32];

    if ((cmds == NULL) || (len == 0U) || (len >= sizeof packet)) {
        return false;
    }
    packet[0] = 0x00U; /* Byte de control I2C: flujo de comandos */
    memcpy(&packet[1], cmds, len);
    return HAL_I2C_Master_Transmit(&hi2c1, oled_addr, packet, (uint16_t)(len + 1U),
                                   OLED_I2C_TIMEOUT_MS) == HAL_OK;
}

static bool oled_send_page(uint8_t page)
{
    uint8_t cmd_pkt[4];
    uint8_t data_pkt[1U + OLED_WIDTH];

    cmd_pkt[0] = 0x00U;
    cmd_pkt[1] = (uint8_t)(0xB0U | (page & 0x07U));            /* Selecciona página 0..7 */
    cmd_pkt[2] = (uint8_t)(0x00U | (SH1106_COL_OFFSET & 0x0FU)); /* Columna baja (offset=2) */
    cmd_pkt[3] = (uint8_t)(0x10U | (SH1106_COL_OFFSET >> 4U));   /* Columna alta = 0 */
    if (HAL_I2C_Master_Transmit(&hi2c1, oled_addr, cmd_pkt, sizeof cmd_pkt,
                                OLED_I2C_TIMEOUT_MS) != HAL_OK) {
        return false;
    }

    data_pkt[0] = 0x40U; /* Byte de control I2C: flujo de datos gráficos */
    memcpy(&data_pkt[1], &oled_fb[(uint16_t)page * OLED_WIDTH], OLED_WIDTH);
    return HAL_I2C_Master_Transmit(&hi2c1, oled_addr, data_pkt, sizeof data_pkt,
                                   OLED_I2C_TIMEOUT_MS) == HAL_OK;
}

static uint8_t scale_percent(uint32_t value, uint32_t min_val, uint32_t max_val)
{
    if (value <= min_val) {
        return 0U;
    }
    if (value >= max_val) {
        return 100U;
    }
    return (uint8_t)(((value - min_val) * 100U) / (max_val - min_val));
}
