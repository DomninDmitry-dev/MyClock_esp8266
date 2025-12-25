/*
 * saa1064.c
 *
 *  Created on: Mar 3, 2023
 *      Author: dmitry
 */

#include "libs/saa1064.h"
#include "libs/i2c.h"
#include <stdio.h>

#define CONTROL_REG   0x00
#define DIGIT1_REG    0x01
#define DIGIT2_REG    0x02
#define DIGIT3_REG    0x03
#define DIGIT4_REG    0x04

#define vTaskDelayMs(ms)	vTaskDelay((ms)/portTICK_PERIOD_MS)

static uint8_t initByte = 0;

static uint8_t decToSeg(uint8_t dec) {
	uint8_t seg = 0;
	switch (dec) {
		case 0: {
			seg = 0x3f; // hgfedcba 0 - 00111111
			break;
		}
		case 1: {
			seg = 0x06; // hgfedcba 1 - 00000110
			break;
		}
		case 2: {
			seg = 0x5b; // hgfedcba 2 - 01011011
			break;
		}
		case 3: {
			seg = 0x4f; // hgfedcba 3 - 01001111
			break;
		}
		case 4: {
			seg = 0x66; // hgfedcba 4 - 01100110
			break;
		}
		case 5: {
			seg = 0x6d; // hgfedcba 5 - 01101101
			break;
		}
		case 6: {
			seg = 0x7d; // hgfedcba 6 - 01111101
			break;
		}
		case 7: {
			seg = 0x07; // hgfedcba 7 - 00000111
			break;
		}
		case 8: {
			seg = 0x7f; // hgfedcba 8 - 01111111
			break;
		}
		case 9: {
			seg = 0x6f; // hgfedcba 9 - 01101111
			break;
		}
	}
	return seg;
}

static uint8_t read_status(i2c_dev_t *dev, uint8_t reg)
{
    uint8_t val;
    i2c_slave_read(dev->bus, dev->addr, 0, &val, 1);
    return val;
}

static void update_register(i2c_dev_t *dev, uint8_t reg, uint8_t val)
{
    i2c_slave_write(dev->bus, dev->addr, &reg, &val, 1);
}

void saa1064_setValue(i2c_dev_t *dev, uint16_t val) {
	uint8_t reg = DIGIT1_REG;
	update_register(dev, reg, decToSeg((uint8_t)(val / 1000 % 10)));
	reg = DIGIT2_REG;
	update_register(dev, reg, decToSeg((uint8_t)(val / 100 % 10)));
	reg = DIGIT3_REG;
	update_register(dev, reg, decToSeg((uint8_t)(val / 10 % 10)));
	reg = DIGIT4_REG;
	update_register(dev, reg, decToSeg((uint8_t)(val % 10)));
}

void saa1064_set12_34(i2c_dev_t *dev, uint16_t val12, uint16_t val34, bool dot) {
	uint8_t dig1 = decToSeg((uint8_t)(val12 / 10 % 10));
	uint8_t dig2 = decToSeg((uint8_t)(val12 % 10));
	uint8_t dig3 = decToSeg((uint8_t)(val34 / 10 % 10));
	uint8_t dig4 = decToSeg((uint8_t)(val34 % 10));

	if ((val12 / 10 % 10) == 0) {
		dig1 = 0;
	}

	if (dot) dig2 |= 0x80;
	else dig2 &= ~0x80;

	uint8_t reg = DIGIT1_REG;
	update_register(dev, reg, dig1);
	reg = DIGIT2_REG;
	update_register(dev, reg, dig2);
	reg = DIGIT3_REG;
	update_register(dev, reg, dig3);
	reg = DIGIT4_REG;
	update_register(dev, reg, dig4);
}

void saa1064_setDot(i2c_dev_t *dev, uint8_t num, bool dot) {
	uint8_t dig = 0;
	if (dot) dig |= 0x80;
	else dig &= ~0x80;
	update_register(dev, num, dig);
}

void saa1064_setSegments(i2c_dev_t *dev, uint8_t dig1, uint8_t dig2, uint8_t dig3, uint8_t dig4) {
	uint8_t reg = DIGIT1_REG;
	update_register(dev, reg, dig1);
	reg = DIGIT2_REG;
	update_register(dev, reg, dig2);
	reg = DIGIT3_REG;
	update_register(dev, reg, dig3);
	reg = DIGIT4_REG;
	update_register(dev, reg, dig4);
}

void saa1064_start(i2c_dev_t *dev, bool mode, bool test, cur_t cur, bool blank) {
	initByte = 0;
	if (mode) initByte |= 0x01;
	if (test) initByte |= 0x08;
	initByte |= cur;
	if (!blank) initByte |= 0x06;
	update_register(dev, CONTROL_REG, initByte);
}

void saa1064_setBlank(i2c_dev_t *dev, bool blank) {
	if (!blank) initByte |= 0x06;
	else initByte &= ~0x06;
	update_register(dev, CONTROL_REG, initByte);
}

bool saa1064_getBlank(i2c_dev_t *dev) {
	if (initByte & 0x06) return false;
	return true;
}

void saa1064_test(i2c_dev_t *dev)
{
    uint8_t buf[6] = {0};
    buf[0] = 0x00;
    buf[1] = initByte;

	for (uint8_t seg = 0; seg < 8; seg++) {
		buf[2] = 1 << seg;
		buf[3] = 1 << seg;
		buf[4] = 1 << seg;
		buf[5] = 1 << seg;
		i2c_slave_write(dev->bus, dev->addr, &buf[0], &buf[1], 5);
		vTaskDelayMs(100);
	}

    buf[1] = initByte | 0x08;
    buf[2] = 0x00;
	buf[3] = 0x00;
	buf[4] = 0x00;
	buf[5] = 0x00;
    i2c_slave_write(dev->bus, dev->addr, &buf[0], &buf[1], 5);
    vTaskDelayMs(1000);
    buf[1] = initByte;
	i2c_slave_write(dev->bus, dev->addr, &buf[0], &buf[1], 5);
}

