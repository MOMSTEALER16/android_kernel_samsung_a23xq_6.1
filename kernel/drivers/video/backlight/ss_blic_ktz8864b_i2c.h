/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __SS_BLIC_KTZ8864B_I2C_H__
#define __SS_BLIC_KTZ8864B_I2C_H__

#include <linux/types.h>
#include <linux/i2c.h>

enum {
	BLIC_STATE_OFF = 0,
	BLIC_STATE_ON,
	BLIC_STATE_UNKNOWN,
};

struct ss_blic_info {
	struct i2c_client *client;
};

int ss_blic_ktz8864b_init(void);
void ss_blic_ktz8864b_exit(void);
int ss_blic_ktz8864b_configure(u8 data[][2], int size);

#endif
