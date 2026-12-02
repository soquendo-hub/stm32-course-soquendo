/* Inicializa y controla el Tiny RTC DS1307 mediante I2C1.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>
#include "i2c.h"
#include "rtc.h"

#define RTC_I2C_ADDRESS       (0x68U << 1U)
#define RTC_REG_SECONDS       0x00U
#define RTC_REG_DAY_OF_WEEK   0x03U
#define RTC_REG_COUNT         7U
#define RTC_TIMEOUT_MS        100U
#define RTC_CH_BIT            0x80U

static bool rtc_ready = false;

static bool rtc_read_registers(uint8_t registers[RTC_REG_COUNT]);
static bool rtc_write_registers(uint8_t start_register,
								const uint8_t *data, uint16_t length);
static bool rtc_date_is_valid(uint8_t day, uint8_t month, uint8_t year);
static uint8_t rtc_days_in_month(uint8_t month, uint8_t year);
static uint8_t rtc_weekday(uint8_t day, uint8_t month, uint8_t year);

/*
 * Confirma que el DS1307 responde. Luego revisa CH en el registro de segundos:
 * si está activo, borra solo ese bit para permitir que el oscilador avance.
 */
bool rtc_init(void)
{
	uint8_t seconds_register = 0U;

	rtc_ready = false;
	if (HAL_I2C_IsDeviceReady(&hi2c1, RTC_I2C_ADDRESS, 3U,
							  RTC_TIMEOUT_MS) != HAL_OK) {
		return false;
	}

	if (HAL_I2C_Mem_Read(&hi2c1, RTC_I2C_ADDRESS, RTC_REG_SECONDS,
						 I2C_MEMADD_SIZE_8BIT, &seconds_register, 1U,
						 RTC_TIMEOUT_MS) != HAL_OK) {
		return false;
	}

	if ((seconds_register & RTC_CH_BIT) != 0U) {
		seconds_register &= 0x7FU;
		if (!rtc_write_registers(RTC_REG_SECONDS, &seconds_register, 1U)) {
			return false;
		}
	}

	rtc_ready = true;
	return true;
}

/* Informa si la dirección respondió y la inicialización del chip terminó. */
bool rtc_is_ready(void)
{
	return rtc_ready;
}

/* Escribe hora en formato 24 h; el bit CH queda siempre borrado. */
bool rtc_set_time(uint8_t hours, uint8_t minutes, uint8_t seconds)
{
	uint8_t time_registers[3];

	if (!rtc_ready || (hours > 23U) || (minutes > 59U) || (seconds > 59U)) {
		return false;
	}

	time_registers[0] = dec_to_bcd(seconds) & 0x7FU;
	time_registers[1] = dec_to_bcd(minutes);
	time_registers[2] = dec_to_bcd(hours);
	return rtc_write_registers(RTC_REG_SECONDS, time_registers,
							  (uint16_t)sizeof time_registers);
}

/*
 * Actualiza día de semana, fecha, mes y año desde el registro 0x03.
 * El cálculo usa el calendario gregoriano para los años 2000 a 2099.
 */
bool rtc_set_date(uint8_t day, uint8_t month, uint8_t year)
{
	uint8_t date_registers[4];

	if (!rtc_ready || !rtc_date_is_valid(day, month, year)) {
		return false;
	}

	date_registers[0] = dec_to_bcd(rtc_weekday(day, month, year));
	date_registers[1] = dec_to_bcd(day);
	date_registers[2] = dec_to_bcd(month);
	date_registers[3] = dec_to_bcd(year);
	return rtc_write_registers(RTC_REG_DAY_OF_WEEK, date_registers,
							  (uint16_t)sizeof date_registers);
}

/* Lee de una vez los siete registros y entrega sus campos en decimal. */
bool rtc_get_datetime(rtc_datetime_t *datetime)
{
	uint8_t registers[RTC_REG_COUNT];
	uint8_t hour_register;

	if (!rtc_ready || (datetime == NULL) || !rtc_read_registers(registers)) {
		return false;
	}

	datetime->seconds = bcd_to_dec(registers[0] & 0x7FU);
	datetime->minutes = bcd_to_dec(registers[1] & 0x7FU);
	hour_register = registers[2];
	if ((hour_register & 0x40U) != 0U) {
		/* Si el módulo estaba en formato 12 h, convertir AM/PM a 24 h. */
		uint8_t hour_12 = bcd_to_dec(hour_register & 0x1FU);
		bool is_pm = (hour_register & 0x20U) != 0U;
		datetime->hours = (uint8_t)(hour_12 % 12U);
		if (is_pm) {
			datetime->hours = (uint8_t)(datetime->hours + 12U);
		}
	} else {
		datetime->hours = bcd_to_dec(hour_register & 0x3FU);
	}
	datetime->weekday = bcd_to_dec(registers[3] & 0x07U);
	datetime->day = bcd_to_dec(registers[4] & 0x3FU);
	datetime->month = bcd_to_dec(registers[5] & 0x1FU);
	datetime->year = bcd_to_dec(registers[6]);
	return true;
}

/* Convierte un entero decimal empaquetando decenas y unidades en BCD. */
uint8_t dec_to_bcd(uint8_t value)
{
	return (uint8_t)(((value / 10U) << 4U) | (value % 10U));
}

/* Convierte BCD empaquetado a entero decimal. */
uint8_t bcd_to_dec(uint8_t value)
{
	return (uint8_t)(((value >> 4U) * 10U) + (value & 0x0FU));
}

/* Lee desde segundos hasta año con una única transacción I2C en ráfaga. */
static bool rtc_read_registers(uint8_t registers[RTC_REG_COUNT])
{
	return HAL_I2C_Mem_Read(&hi2c1, RTC_I2C_ADDRESS, RTC_REG_SECONDS,
							I2C_MEMADD_SIZE_8BIT, registers, RTC_REG_COUNT,
							RTC_TIMEOUT_MS) == HAL_OK;
}

/* Escribe un tramo contiguo de registros usando subdirección de 8 bits. */
static bool rtc_write_registers(uint8_t start_register,
								const uint8_t *data, uint16_t length)
{
	return HAL_I2C_Mem_Write(&hi2c1, RTC_I2C_ADDRESS, start_register,
							 I2C_MEMADD_SIZE_8BIT, (uint8_t *)data, length,
							 RTC_TIMEOUT_MS) == HAL_OK;
}

/* Valida el rango de fecha y contempla febrero bisiesto entre 2000 y 2099. */
static bool rtc_date_is_valid(uint8_t day, uint8_t month, uint8_t year)
{
	return (month >= 1U) && (month <= 12U) &&
		   (day >= 1U) && (day <= rtc_days_in_month(month, year));
}

/* Retorna la cantidad de días del mes para el año de dos dígitos recibido. */
static uint8_t rtc_days_in_month(uint8_t month, uint8_t year)
{
	static const uint8_t days_per_month[12] =
		{ 31U, 28U, 31U, 30U, 31U, 30U, 31U, 31U, 30U, 31U, 30U, 31U };
	uint8_t days = days_per_month[month - 1U];

	if ((month == 2U) && ((year % 4U) == 0U)) {
		days = 29U;
	}
	return days;
}

/* Calcula el día del DS1307: domingo=1, lunes=2, ... sábado=7. */
static uint8_t rtc_weekday(uint8_t day, uint8_t month, uint8_t year)
{
	static const uint8_t month_offset[12] =
		{ 0U, 3U, 2U, 5U, 0U, 3U, 5U, 1U, 4U, 6U, 2U, 4U };
	uint16_t full_year = (uint16_t)(2000U + year);

	if (month < 3U) {
		full_year--;
	}
	return (uint8_t)(((full_year + (full_year / 4U) -
		(full_year / 100U) + (full_year / 400U) +
		month_offset[month - 1U] + day) % 7U) + 1U);
}
