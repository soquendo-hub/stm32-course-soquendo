/* Interfaz de adquisición analógica X/Y (PA0/PA1) con ADC1 a 12 bits, disparo por TIM3 TRGO y DMA2 Stream0. */
#ifndef _ADC_H_
#define _ADC_H_

#include <stdbool.h> /* Define bool para las funciones de estado y control */
#include <stdint.h>  /* Define uint16_t (muestras de 12 bits) y uint32_t (frecuencia en kHz) */

#define ADC_CAPTURE_SAMPLES 512U /*  512 muestras por cada uno de los 2 canales */

/* Configura ADC1 (12 bits, Scan X/Y, trigger TIM3_TRGO), DMA2_Stream0 y TIM3 (20 kHz por defecto + monitor PC9) */
bool adc_init(void);

/* Inicia una captura DMA de 512 pares X/Y (1024 halfwords intercalados) disparados por TIM3_TRGO */
bool adc_start_capture(void);

/* Retorna true mientras DMA2_Stream0 está llenando adc_dma_buf[] */
bool adc_capture_is_busy(void);

/* Retorna true cuando la ISR de DMA terminó y falta separar X/Y en el hilo principal (FSM) */
bool adc_capture_data_pending(void);

/* Retorna true cuando adc_x[512] y adc_y[512] ya están separados y listos para ADC SEND */
bool adc_capture_is_done(void);

/* Separa el buffer intercalado [X0,Y0,X1,Y1,...] en dos arreglos independientes adc_x[512] y adc_y[512] */
bool adc_process_capture(void);

/* Devuelve la frecuencia de muestreo actual configurada en TIM3 (10..40 kHz) */
uint32_t adc_get_rate_khz(void);

/* Cambia el ARR de TIM3 para ajustar la frecuencia de muestreo entre 10 y 40 kHz (y actualiza el PWM de PC9) */
bool adc_set_rate_khz(uint32_t rate_khz);

/* Lee de forma segura el par (X, Y) en la posición index (0..511) de la última captura completada */
bool adc_get_sample(uint16_t index, uint16_t *x_value, uint16_t *y_value);

/* Toma una única pareja X/Y por DMA disparada por TIM3 para refrescar la LCD y el servo en tiempo real */
bool adc_read_xy_once(uint16_t *x_value, uint16_t *y_value);

/* Bloquea nuevas capturas mientras app_loop() está transmitiendo las 512 filas CSV por UART */
void adc_set_csv_sending(bool sending);

/* Consulta si los arreglos adc_x/adc_y están reservados para un envío CSV en curso */
bool adc_is_csv_sending(void);

#endif /* _ADC_H_ */
