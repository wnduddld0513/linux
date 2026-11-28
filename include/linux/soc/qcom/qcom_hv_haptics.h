/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _QCOM_HV_HAPTICS_H
#define _QCOM_HV_HAPTICS_H
#include <linux/types.h>
#include <linux/kconfig.h>
#if IS_ENABLED(CONFIG_INPUT_QCOM_HV_HAPTICS)
bool qcom_haptics_vi_sense_is_enabled(void);
#else
static inline bool qcom_haptics_vi_sense_is_enabled(void) { return false; }
#endif
#endif
