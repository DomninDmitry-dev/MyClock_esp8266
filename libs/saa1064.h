/*
 * saa1064.h
 *
 *  Created on: Mar 3, 2023
 *      Author: dmitry
 */

#ifndef LIBS_SAA1064_H_
#define LIBS_SAA1064_H_


#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#include "../libs/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	CUR_3MA = 0x10,
	CUR_6MA = 0x20,
	CUR_12MA = 0x40
} cur_t;

void saa1064_start(i2c_dev_t *dev, bool mode, bool test, cur_t cur, bool blank);
void saa1064_test(i2c_dev_t *dev);
void saa1064_setValue(i2c_dev_t *dev, uint16_t val);
void saa1064_set12_34(i2c_dev_t *dev, uint16_t val12, uint16_t val34, bool dot);
void saa1064_setDot(i2c_dev_t *dev, uint8_t num, bool dot1);
void saa1064_setSegments(i2c_dev_t *dev, uint8_t dig1, uint8_t dig2, uint8_t dig3, uint8_t dig4);
void saa1064_setBlank(i2c_dev_t *dev, bool blank);
bool saa1064_getBlank(i2c_dev_t *dev);

#ifdef __cplusplus
}
#endif

#endif /* LIBS_SAA1064_H_ */
