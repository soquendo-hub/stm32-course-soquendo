/* Interfaz del reloj de tiempo real DS1307 conectado al bus I2C1. */
#ifndef _RTC_H_
#define _RTC_H_

#include <stdbool.h>
#include <stdint.h>

typedef struct
{
	uint8_t seconds;
	uint8_t minutes;
	uint8_t hours;
	uint8_t weekday;
	uint8_t day;
	uint8_t month;
	uint8_t year;
} rtc_datetime_t;

bool rtc_init(void);
bool rtc_is_ready(void);
bool rtc_set_date(uint8_t day, uint8_t month, uint8_t year);
bool rtc_set_time(uint8_t hours, uint8_t minutes, uint8_t seconds);
bool rtc_get_datetime(rtc_datetime_t *datetime);

uint8_t dec_to_bcd(uint8_t value);
uint8_t bcd_to_dec(uint8_t value);

#endif /* _RTC_H_ */
