/* Inicializa y controla el reloj de tiempo real externo Tiny RTC DS1307 mediante el bus I2C1.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>                    /* Define NULL para validar el puntero datetime */
#include "i2c.h"                       /* Provee extern hi2c1 (I2C1 a 100 kHz en PB8/PB9) */
#include "rtc.h"                       /* Tipo rtc_datetime_t y prototipos públicos del módulo */

#define RTC_I2C_ADDRESS       (0x68U << 1U) /* Dirección de 7 bits del DS1307 (0x68) desplazada 1 bit para HAL (0xD0) */
#define RTC_REG_SECONDS       0x00U    /* Registro 0x00: bit 7 = CH (Clock Halt), bits 6..0 = segundos en BCD */
#define RTC_REG_DAY_OF_WEEK   0x03U    /* Registro 0x03: inicio del bloque de fecha (weekday, day, month, year) */
#define RTC_REG_COUNT         7U       /* Total de registros de tiempo/fecha contiguos: 0x00..0x06 */
#define RTC_TIMEOUT_MS        100U     /* Tiempo máximo de espera por transacción I2C antes de reportar fallo */
#define RTC_CH_BIT            0x80U    /* Máscara del bit 7 (CH): 1 = oscilador de 32,768 kHz detenido; 0 = corriendo */

static bool rtc_ready = false;         /* true solo si el DS1307 respondió en I2C1 y se verificó su oscilador */

/* Prototipos privados de acceso al bus I2C y validación de calendario gregoriano */
static bool rtc_read_registers(uint8_t registers[RTC_REG_COUNT]);
static bool rtc_write_registers(uint8_t start_register,
								const uint8_t *data, uint16_t length);
static bool rtc_date_is_valid(uint8_t day, uint8_t month, uint8_t year);
static uint8_t rtc_days_in_month(uint8_t month, uint8_t year);
static uint8_t rtc_weekday(uint8_t day, uint8_t month, uint8_t year);

/*
 * Verifica que el DS1307 esté presente en el bus I2C1. Luego lee el registro 0x00 (segundos):
 * si el bit 7 (CH = Clock Halt) está en 1 (típico cuando la pila estuvo desconectada), lo limpia
 * a 0 conservando los segundos para arrancar el oscilador interno de 32,768 kHz del DS1307.
 */
bool rtc_init(void)
{
	uint8_t seconds_register = 0U;     /* Valor crudo leído del registro 0x00 del DS1307 */

	rtc_ready = false;                 /* Asume ausente hasta superar las pruebas I2C */
	/* Envía hasta 3 sondeos a 0x68<<1 buscando ACK; si no responde, el resto del sistema sigue operando */
	if (HAL_I2C_IsDeviceReady(&hi2c1, RTC_I2C_ADDRESS, 3U,
							  RTC_TIMEOUT_MS) != HAL_OK) {
		return false;
	}

	/* Lee el registro 0x00 para inspeccionar el bit CH (bit 7) */
	if (HAL_I2C_Mem_Read(&hi2c1, RTC_I2C_ADDRESS, RTC_REG_SECONDS,
						 I2C_MEMADD_SIZE_8BIT, &seconds_register, 1U,
						 RTC_TIMEOUT_MS) != HAL_OK) {
		return false;
	}

	/* Si CH == 1 el reloj está congelado; borra solo el bit 7 (& 0x7F) y lo reescribe para arrancarlo */
	if ((seconds_register & RTC_CH_BIT) != 0U) {
		seconds_register &= 0x7FU;     /* Pone CH = 0 manteniendo intactos los bits 6..0 (segundos en BCD) */
		if (!rtc_write_registers(RTC_REG_SECONDS, &seconds_register, 1U)) {
			return false;
		}
	}

	rtc_ready = true;                  /* Marca el DS1307 listo para comandos UART y refresco de LCD */
	return true;
}

/* Informa si el DS1307 fue detectado e inicializado correctamente en I2C1. */
bool rtc_is_ready(void)
{
	return rtc_ready;
}

/* Valida la hora en formato 24 h (00:00:00..23:59:59) y la escribe en 0x00..0x02 en BCD. */
bool rtc_set_time(uint8_t hours, uint8_t minutes, uint8_t seconds)
{
	uint8_t time_registers[3];         /* [0]=segundos (0x00), [1]=minutos (0x01), [2]=horas (0x02) */

	/* Rechaza si el RTC no está listo o si algún campo excede el rango de reloj 24 h */
	if (!rtc_ready || (hours > 23U) || (minutes > 59U) || (seconds > 59U)) {
		return false;
	}

	time_registers[0] = dec_to_bcd(seconds) & 0x7FU; /* Convierte a BCD y garantiza bit 7 (CH) = 0 */
	time_registers[1] = dec_to_bcd(minutes);         /* Minutos en BCD (0x00..0x59) */
	time_registers[2] = dec_to_bcd(hours);           /* Horas en BCD con bit 6 = 0 (fuerza modo 24 h) */
	/* Escribe los 3 registros en una sola ráfaga I2C desde 0x00 */
	return rtc_write_registers(RTC_REG_SECONDS, time_registers,
							  (uint16_t)sizeof time_registers);
}

/*
 * Valida la fecha (incluyendo febrero de 29 días en años bisiestos 2000..2099),
 * calcula el día de la semana (1..7) y escribe los registros 0x03..0x06 en una ráfaga BCD.
 */
bool rtc_set_date(uint8_t day, uint8_t month, uint8_t year)
{
	uint8_t date_registers[4];         /* [0]=weekday (0x03), [1]=day (0x04), [2]=month (0x05), [3]=year (0x06) */

	/* Rechaza si el RTC no está listo o si la fecha no existe (ej. 31/02/26) */
	if (!rtc_ready || !rtc_date_is_valid(day, month, year)) {
		return false;
	}

	date_registers[0] = dec_to_bcd(rtc_weekday(day, month, year)); /* Calcula día de semana 1..7 automáticamente */
	date_registers[1] = dec_to_bcd(day);                           /* Día del mes en BCD (0x01..0x31) */
	date_registers[2] = dec_to_bcd(month);                         /* Mes en BCD (0x01..0x12) */
	date_registers[3] = dec_to_bcd(year);                          /* Año de dos dígitos en BCD (0x00..0x99) */
	/* Escribe los 4 registros en una sola ráfaga I2C desde 0x03 sin alterar la hora (0x00..0x02) */
	return rtc_write_registers(RTC_REG_DAY_OF_WEEK, date_registers,
							  (uint16_t)sizeof date_registers);
}

/*
 * Lee los 7 registros del DS1307 (0x00..0x06) en una única ráfaga I2C (evita incoherencias
 * si cambia el segundo/minuto entre lecturas sueltas) y los convierte de BCD a decimal.
 */
bool rtc_get_datetime(rtc_datetime_t *datetime)
{
	uint8_t registers[RTC_REG_COUNT];  /* Copia en RAM de los 7 registros BCD leídos del DS1307 */
	uint8_t hour_register;             /* Registro 0x02 crudo para revisar el bit 6 (modo 12 h / 24 h) */

	if (!rtc_ready || (datetime == NULL) || !rtc_read_registers(registers)) {
		return false;
	}

	datetime->seconds = bcd_to_dec(registers[0] & 0x7FU); /* Enmascara bit 7 (CH) y convierte segundos a 0..59 */
	datetime->minutes = bcd_to_dec(registers[1] & 0x7FU); /* Enmascara bit 7 (sin uso) y convierte minutos a 0..59 */
	hour_register = registers[2];                         /* Lee el byte del registro de horas (0x02) */
	if ((hour_register & 0x40U) != 0U) {                  /* Bit 6 == 1 indica que el chip estaba en formato 12 h */
		/* Convierte formato 12 h (bits 4..0 = hora 1..12, bit 5 = AM/PM) a formato uniforme 24 h (0..23) */
		uint8_t hour_12 = bcd_to_dec(hour_register & 0x1FU);
		bool is_pm = (hour_register & 0x20U) != 0U;
		datetime->hours = (uint8_t)(hour_12 % 12U);       /* 12 AM -> 0, 1..11 AM -> 1..11 */
		if (is_pm) {
			datetime->hours = (uint8_t)(datetime->hours + 12U); /* 12 PM -> 12, 1..11 PM -> 13..23 */
		}
	} else {
		datetime->hours = bcd_to_dec(hour_register & 0x3FU); /* Modo 24 h: bits 5..0 codifican 00..23 en BCD */
	}
	datetime->weekday = bcd_to_dec(registers[3] & 0x07U); /* Bits 2..0: día de semana 1..7 */
	datetime->day = bcd_to_dec(registers[4] & 0x3FU);     /* Bits 5..0: día del mes 01..31 */
	datetime->month = bcd_to_dec(registers[5] & 0x1FU);   /* Bits 4..0: mes 01..12 */
	datetime->year = bcd_to_dec(registers[6]);            /* Bits 7..0: año 00..99 */
	return true;
}

/* Convierte decimal (0..99) a BCD empaquetado: nibble alto = decenas, nibble bajo = unidades (ej. 45 -> 0x45). */
uint8_t dec_to_bcd(uint8_t value)
{
	return (uint8_t)(((value / 10U) << 4U) | (value % 10U));
}

/* Convierte BCD empaquetado a decimal binario: (nibble alto * 10) + nibble bajo (ej. 0x45 -> 45). */
uint8_t bcd_to_dec(uint8_t value)
{
	return (uint8_t)(((value >> 4U) * 10U) + (value & 0x0FU));
}

/* Lee los 7 registros contiguos (0x00..0x06) en una sola transacción I2C (auto-incremento interno del DS1307). */
static bool rtc_read_registers(uint8_t registers[RTC_REG_COUNT])
{
	return HAL_I2C_Mem_Read(&hi2c1, RTC_I2C_ADDRESS, RTC_REG_SECONDS,
							I2C_MEMADD_SIZE_8BIT, registers, RTC_REG_COUNT,
							RTC_TIMEOUT_MS) == HAL_OK;
}

/* Escribe length bytes contiguos a partir de start_register usando subdirección de registro de 8 bits. */
static bool rtc_write_registers(uint8_t start_register,
								const uint8_t *data, uint16_t length)
{
	return HAL_I2C_Mem_Write(&hi2c1, RTC_I2C_ADDRESS, start_register,
							 I2C_MEMADD_SIZE_8BIT, (uint8_t *)data, length,
							 RTC_TIMEOUT_MS) == HAL_OK;
}

/* Comprueba que el mes esté en 1..12 y que el día no supere la duración real de ese mes/año. */
static bool rtc_date_is_valid(uint8_t day, uint8_t month, uint8_t year)
{
	return (month >= 1U) && (month <= 12U) &&
		   (day >= 1U) && (day <= rtc_days_in_month(month, year));
}

/* Devuelve el número de días del mes (28..31); entre 2000 y 2099 todo año divisible por 4 es bisiesto. */
static uint8_t rtc_days_in_month(uint8_t month, uint8_t year)
{
	static const uint8_t days_per_month[12] =
		{ 31U, 28U, 31U, 30U, 31U, 30U, 31U, 31U, 30U, 31U, 30U, 31U }; /* Duración estándar de enero..diciembre */
	uint8_t days = days_per_month[month - 1U];

	if ((month == 2U) && ((year % 4U) == 0U)) {           /* Febrero en año bisiesto (2000, 2004, ..., 2028) */
		days = 29U;
	}
	return days;
}

/* Calcula el día de la semana (algoritmo de Sakamoto) mapeado al convenio DS1307: domingo=1 .. sábado=7. */
static uint8_t rtc_weekday(uint8_t day, uint8_t month, uint8_t year)
{
	static const uint8_t month_offset[12] =
		{ 0U, 3U, 2U, 5U, 0U, 3U, 5U, 1U, 4U, 6U, 2U, 4U }; /* Desplazamiento precalculado por mes */
	uint16_t full_year = (uint16_t)(2000U + year);          /* Convierte AA (00..99) al año completo 2000..2099 */

	if (month < 3U) {                                       /* Enero y febrero se tratan como meses del año anterior */
		full_year--;
	}
	/* Fórmula de Sakamoto devuelve 0=domingo..6=sábado; se suma 1 para ajustarse al rango 1..7 del DS1307 */
	return (uint8_t)(((full_year + (full_year / 4U) -
		(full_year / 100U) + (full_year / 400U) +
		month_offset[month - 1U] + day) % 7U) + 1U);
}
