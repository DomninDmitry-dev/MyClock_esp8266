/*
 * clockTask.c
 *
 *  Created on: Mar 3, 2023
 *      Author: dmitry
 *  Updated: SNTP sync every 2 weeks + DST support + Button control
 */

#include <espressif/esp_common.h>
#include <esp/uart.h>

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <FreeRTOS.h>
#include <task.h>

#include <esp8266.h>
#include <queue.h>
#include <lwip/api.h>

#include <lwip/err.h>
#include <lwip/sockets.h>
#include <lwip/sys.h>
#include <lwip/netdb.h>
#include <lwip/dns.h>
#include <ssid_config.h>
#include "espressif/user_interface.h"

#include <esp/uart.h>
#include <espressif/esp_common.h>
#include <stdio.h>

#include "libs/i2c.h"
#include "libs/saa1064.h"

#define CALLBACK_DEBUG

#ifdef CALLBACK_DEBUG
#define debug(s, ...) printf("%s: " s "\n", "Cb:", ## __VA_ARGS__)
#else
#define debug(s, ...)
#endif

#define vTaskDelayMs(ms)	vTaskDelay((ms)/portTICK_PERIOD_MS)
#define UNUSED_ARG(x)	(void)x

#define I2C_BUS 0
#define SCL_PIN 5
#define SDA_PIN 4
#define DS1307_ADDR 0x68
#define SAA1064_ADDR 0x38

#define MODE_GPIO 14
#define UP_GPIO 12
#define DOWN_GPIO 13

#define SNTP_SERVERS 	"0.ua.pool.ntp.org", "1.ua.pool.ntp.org", \
						"2.ua.pool.ntp.org", "3.ua.pool.ntp.org"

#define SNTP_SYNC_INTERVAL_DAYS 14

// Режимы установки времени
typedef enum {
	MODE_DISPLAY = 0,    // Просто показываем время
	MODE_SET_MINUTES,    // Установка минут
	MODE_SET_HOURS,      // Установка часов
	MODE_SET_DAY,        // Установка дня
	MODE_SET_MONTH,      // Установка месяца
	MODE_SET_YEAR,       // Установка года
} SetMode_t;

i2c_dev_t dev_ds1307 = {
	.addr = DS1307_ADDR,
	.bus = I2C_BUS,
};
i2c_dev_t dev_saa1064 = {
	.addr = SAA1064_ADDR,
	.bus = I2C_BUS,
};

struct tm t;
bool sntp_update = true;
bool sntp_update_fix = false;

uint16_t last_sntp_sync_day = 0;

// Переменные для управления режимом установки
SetMode_t setMode = MODE_DISPLAY;
uint32_t modeEnterTime = 0;
bool displayBlink = false;
uint8_t blinkCounter = 0;

// Предыдущие состояния кнопок для debouncing
static bool prev_mode_btn = true;
static bool prev_up_btn = true;
static bool prev_down_btn = true;

/**
 * Определяет, находимся ли мы в периоде летнего времени (DST)
 */
static bool isDST(struct tm *time) {
	int month = time->tm_mon;  // 0-11
	int day = time->tm_mday;   // 1-31
	int wday = time->tm_wday;  // 0=воскресенье
	
	if (month < 2 || month > 9) {
		return false;
	}
	
	if (month > 2 && month < 9) {
		return true;
	}
	
	if (month == 2) {
		if (day < 24) return false;
		if (wday == 0 && day >= 24) return true;
		if (wday != 0 && day + (7 - wday) > 31) return true;
		return false;
	}
	
	if (month == 9) {
		if (day < 24) return true;
		if (wday == 0 && day >= 24) return false;
		if (wday != 0 && day + (7 - wday) > 31) return false;
		return true;
	}
	
	return false;
}

/**
 * Получает номер дня в году (0-365)
 */
static uint16_t getDayOfYear(struct tm *time) {
	static int daysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	uint16_t dayOfYear = time->tm_mday;
	
	int year = time->tm_year + 1900;
	bool isLeap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
	if (isLeap) daysInMonth[1] = 29;
	
	for (int i = 0; i < time->tm_mon; i++) {
		dayOfYear += daysInMonth[i];
	}
	
	return dayOfYear;
}

/**
 * Применяет правильный часовой пояс в зависимости от DST
 */
static void applyTimezone(void) {
	if (isDST(&t)) {
		printf("DST: ON (UTC+3)\n");
	} else {
		printf("DST: OFF (UTC+2)\n");
	}
}

static bool sntpUpdate(void) {
	const char *servers[] = {SNTP_SERVERS};
	uint8_t cntWait = 0;

	while (STATION_GOT_IP != sdk_wifi_station_get_connect_status() && cntWait != 20) {
		vTaskDelayMs(1000);
		printf("Wait check IP...");
		++cntWait;
	}
	if (cntWait == 20) return false;
	
	printf("Starting SNTP... ");
	sntp_set_update_delay(5*60000);
	
	struct timezone tz = isDST(&t) ? 
		(struct timezone){3*60, 1} :
		(struct timezone){2*60, 0};
	
	printf("Timezone: UTC%+d\n", isDST(&t) ? 3 : 2);
	sntp_initialize(&tz);
	
	sntp_set_servers(servers, sizeof(servers) / sizeof(char*));
	printf("DONE!\n");
	return true;
}

static void update_time(i2c_dev_t *dev) {
	time_t currentTime = 0;
	struct tm *local;
	uint8_t cntRec = 0;

	do {
		currentTime = time(NULL);
		local = localtime(&currentTime);
		printf("TIME: %s", ctime(&currentTime));
		printf("TIME: %04d-%02d-%02d %02d:%02d:%02d\n", local->tm_year, local->tm_mon + 1,
						local->tm_mday, local->tm_hour, local->tm_min, local->tm_sec);
		vTaskDelayMs(1000);
	} while (local->tm_year == 70);
	
	local->tm_year += 12;
	local->tm_mon++;
	
	while(cntRec != 5) {
		if (ds1307_set_time(dev, local) == 0) break;
		cntRec++;
	}
	
	ds1307_get_time(dev, &t);
	applyTimezone();
	
	last_sntp_sync_day = getDayOfYear(&t);
}

/**
 * Инициализирует GPIO для кнопок (режим input, подтянуто к Vcc)
 */
static void buttons_init(void) {
	gpio_enable(MODE_GPIO, GPIO_INPUT);
	gpio_enable(UP_GPIO, GPIO_INPUT);
	gpio_enable(DOWN_GPIO, GPIO_INPUT);
	printf("Buttons initialized (MODE=%d, UP=%d, DOWN=%d)\n", MODE_GPIO, UP_GPIO, DOWN_GPIO);
}

/**
 * Читает состояние кнопок с debouncing
 */
static void buttons_scan(void) {
	bool mode_btn = gpio_read(MODE_GPIO);
	bool up_btn = gpio_read(UP_GPIO);
	bool down_btn = gpio_read(DOWN_GPIO);
	
	// Обнаружение нажатия кнопки MODE (переход из HIGH в LOW)
	if (prev_mode_btn && !mode_btn) {
		printf("MODE button pressed\n");
		// Переключаемся между режимами
		if (setMode == MODE_DISPLAY) {
			setMode = MODE_SET_MINUTES;
			modeEnterTime = xTaskGetTickCount();
			printf("Entering MODE_SET_MINUTES\n");
		} else if (setMode == MODE_SET_MINUTES) {
			setMode = MODE_SET_HOURS;
			modeEnterTime = xTaskGetTickCount();
			printf("Entering MODE_SET_HOURS\n");
		} else if (setMode == MODE_SET_HOURS) {
			setMode = MODE_SET_DAY;
			modeEnterTime = xTaskGetTickCount();
			printf("Entering MODE_SET_DAY\n");
		} else if (setMode == MODE_SET_DAY) {
			setMode = MODE_SET_MONTH;
			modeEnterTime = xTaskGetTickCount();
			printf("Entering MODE_SET_MONTH\n");
		} else if (setMode == MODE_SET_MONTH) {
			setMode = MODE_SET_YEAR;
			modeEnterTime = xTaskGetTickCount();
			printf("Entering MODE_SET_YEAR\n");
		} else {
			setMode = MODE_DISPLAY;
			printf("Exiting set mode, saving to RTC\n");
			ds1307_set_time(&dev_ds1307, &t);
		}
	}
	prev_mode_btn = mode_btn;
	
	// Кнопка UP (нажатие)
	if (prev_up_btn && !up_btn && setMode != MODE_DISPLAY) {
		printf("UP button pressed in mode %d\n", setMode);
		if (setMode == MODE_SET_HOURS) {
			t.tm_hour = (t.tm_hour + 1) % 24;
			printf("Hour set to: %02d\n", t.tm_hour);
		} else if (setMode == MODE_SET_MINUTES) {
			t.tm_min = (t.tm_min + 1) % 60;
			printf("Minute set to: %02d\n", t.tm_min);
		} else if (setMode == MODE_SET_DAY) {
			t.tm_mday = (t.tm_mday % 31) + 1;
			printf("Day set to: %02d\n", t.tm_mday);
		} else if (setMode == MODE_SET_MONTH) {
			t.tm_mon = (t.tm_mon % 12) + 1;
			printf("Month set to: %02d\n", t.tm_mon);
		} else if (setMode == MODE_SET_YEAR) {
			t.tm_year++;
			printf("Year set to: %04d\n", t.tm_year + 1900);
		}
		vTaskDelayMs(50);  // Debounce delay
	}
	prev_up_btn = up_btn;
	
	// Кнопка DOWN (нажатие)
	if (prev_down_btn && !down_btn && setMode != MODE_DISPLAY) {
		printf("DOWN button pressed in mode %d\n", setMode);
		if (setMode == MODE_SET_HOURS) {
			t.tm_hour = (t.tm_hour + 23) % 24;  // Вычитаем 1 час (добавляем 23)
			printf("Hour set to: %02d\n", t.tm_hour);
		} else if (setMode == MODE_SET_MINUTES) {
			t.tm_min = (t.tm_min + 59) % 60;  // Вычитаем 1 минуту (добавляем 59)
			printf("Minute set to: %02d\n", t.tm_min);
		} else if (setMode == MODE_SET_DAY) {
			t.tm_mday = (t.tm_mday + 30) % 31;  // Вычитаем 1 день
			if (t.tm_mday == 0) t.tm_mday = 31;
			printf("Day set to: %02d\n", t.tm_mday);
		} else if (setMode == MODE_SET_MONTH) {
			t.tm_mon = (t.tm_mon + 11) % 12;  // Вычитаем 1 месяц (добавляем 11)
			if (t.tm_mon == 0) t.tm_mon = 12;
			printf("Month set to: %02d\n", t.tm_mon);
		} else if (setMode == MODE_SET_YEAR) {
			t.tm_year--;
			printf("Year set to: %04d\n", t.tm_year + 1900);
		}
		vTaskDelayMs(50);  // Debounce delay
	}
	prev_down_btn = down_btn;
}

/**
 * Отображает время или дату в зависимости от режима
 */
static void display_update(void) {
	if (setMode == MODE_DISPLAY) {
		// Обычный режим - показываем время
		// Точка мигает раз в секунду (четные секунды - видна)
		saa1064_setBlank(&dev_saa1064, false);
		bool dotVisible = (t.tm_sec % 2) == 0;
		saa1064_set12_34(&dev_saa1064, t.tm_hour, t.tm_min, dotVisible);
	} else {
		// Режим установки - мигаем дисплей целиком
		blinkCounter++;
		if (blinkCounter > 10) {  // Мигание каждые ~500ms при цикле 50ms
			blinkCounter = 0;
			displayBlink = !displayBlink;
		}
		
		if (displayBlink) {
			// Дисплей отключен (не видно)
			saa1064_setBlank(&dev_saa1064, true);
		} else {
			// Дисплей включен (видно)
			saa1064_setBlank(&dev_saa1064, false);
			
			if (setMode == MODE_SET_MINUTES) {
				saa1064_set12_34(&dev_saa1064, 0, t.tm_min, true);
			} else if (setMode == MODE_SET_HOURS) {
				saa1064_set12_34(&dev_saa1064, t.tm_hour, 0, true);
			} else if (setMode == MODE_SET_DAY) {
				saa1064_set12_34(&dev_saa1064, t.tm_mday, 0, true);
			} else if (setMode == MODE_SET_MONTH) {
				saa1064_set12_34(&dev_saa1064, 0, t.tm_mon, true);
			} else if (setMode == MODE_SET_YEAR) {
				// Показываем последние 2 цифры года (00-99)
				saa1064_set12_34(&dev_saa1064, t.tm_year / 100, t.tm_year % 100, true);
			}
		}
	}
}

void setTimeRemote(struct tm newTime) {
	t.tm_hour = newTime.tm_hour;
	t.tm_min = newTime.tm_min;
	ds1307_set_time(&dev_ds1307, &t);
}

void setDateRemote(struct tm newDate) {
	t.tm_mday = newDate.tm_mday;
	t.tm_mon = newDate.tm_mon;
	t.tm_year = newDate.tm_year;
	ds1307_set_time(&dev_ds1307, &t);
	applyTimezone();
}

void startSntp(void) {
	sntp_update = true;
}

struct tm getDateTime(void) {
	return t;
}

void setBlank(bool state) {
	saa1064_setBlank(&dev_saa1064, state);
}

bool getBlank(void) {
	return saa1064_getBlank(&dev_saa1064);
}

void clockTask(void *pvParameters) {
	uint16_t currentDayOfYear = 0;

	i2c_init(I2C_BUS, SCL_PIN, SDA_PIN, I2C_FREQ_80K);

	ds1307_start(&dev_ds1307, true);
	saa1064_start(&dev_saa1064, true, false, CUR_12MA, 0);
	saa1064_test(&dev_saa1064);
	
	// Инициализируем кнопки
	buttons_init();
	
	sntp_update = true;

	while (true) {
		// Сканируем кнопки (опрос с debouncing) - ПЕРЕД чтением из RTC!
		buttons_scan();
		
		// Читаем текущее время из RTC только если НЕ в режиме установки
		if (setMode == MODE_DISPLAY) {
			ds1307_get_time(&dev_ds1307, &t);
		}
		
		currentDayOfYear = getDayOfYear(&t);
		
		// Проверяем необходимость SNTP синхронизации (раз в 2 недели)
		if (sntp_update || (currentDayOfYear >= last_sntp_sync_day + SNTP_SYNC_INTERVAL_DAYS)) {
			sntp_update = false;
			saa1064_setSegments(&dev_saa1064, 0x08, 0x08, 0x08, 0x08);
			printf("Syncing SNTP (day %d of year)...\n", currentDayOfYear);
			
			if (sntpUpdate()) {
				update_time(&dev_ds1307);
			}
		}
		
		// Проверяем DST в марте и октябре
		if (t.tm_mon == 2 || t.tm_mon == 9) {
			static uint8_t lastDSTCheck = 0;
			if (t.tm_hour != lastDSTCheck) {
				applyTimezone();
				lastDSTCheck = t.tm_hour;
			}
		}
		
		printf("GET TIME: %04d-%02d-%02d %02d:%02d:%02d [Mode: %d, DST: %s]\n", 
			t.tm_year, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec,
			setMode, isDST(&t) ? "ON" : "OFF");

		// Обновляем дисплей с учетом режима
		display_update();

		vTaskDelayMs(50);  // Опрос каждые 50ms для лучшего debouncing кнопок
	}
}
