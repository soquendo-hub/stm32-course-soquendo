/* Core/common/audio.h — interfaz del motor de audio I2S2 + DMA circular */
#ifndef AUDIO_H
#define AUDIO_H

#include <stdbool.h>
#include <stdint.h>

#define AUDIO_SAMPLE_RATE_HZ    44100U
#define AUDIO_HALF_FRAMES       128U    /* 128 pares L/R por mitad (~2.9 ms a 44.1 kHz) */

bool audio_init(void);
void audio_set_test_tone(uint32_t freq_hz);
uint32_t audio_get_irq_count(void);     //contador de callbacks DMA

#endif
