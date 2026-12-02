/* Interfaz de adquisición joystick X/Y con ADC1, TIM3 TRGO y DMA2. */
#ifndef _ADC_H_
#define _ADC_H_

#include <stdbool.h>
#include <stdint.h>

#define ADC_CAPTURE_SAMPLES 512U

bool adc_init(void);
bool adc_start_capture(void);
bool adc_capture_is_busy(void);
bool adc_capture_data_pending(void);
bool adc_capture_is_done(void);
bool adc_process_capture(void);
uint32_t adc_get_rate_khz(void);
bool adc_set_rate_khz(uint32_t rate_khz);
bool adc_get_sample(uint16_t index, uint16_t *x_value, uint16_t *y_value);
bool adc_read_xy_once(uint16_t *x_value, uint16_t *y_value);
void adc_set_csv_sending(bool sending);
bool adc_is_csv_sending(void);

#endif /* _ADC_H_ */
