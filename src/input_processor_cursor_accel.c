/*
 * SPDX-License-Identifier: MIT
 *
 * Three pointer gains from the size of each X or Y report.
 * Slow rolls are scaled up, medium movement stays 1x, fast flicks scale up more.
 */

#define DT_DRV_COMPAT zmk_input_processor_cursor_accel

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>

struct cursor_accel_config {
	uint16_t slow_max;
	uint16_t mid_max;
	uint16_t slow_mul;
	uint16_t slow_div;
	uint16_t mid_mul;
	uint16_t mid_div;
	uint16_t fast_mul;
	uint16_t fast_div;
};

static void band_gain(const struct cursor_accel_config *cfg, int16_t raw, uint16_t *mul,
		      uint16_t *div)
{
	int32_t mag = raw < 0 ? -(int32_t)raw : (int32_t)raw;

	if (mag <= cfg->slow_max) {
		*mul = cfg->slow_mul;
		*div = cfg->slow_div;
	} else if (mag <= cfg->mid_max) {
		*mul = cfg->mid_mul;
		*div = cfg->mid_div;
	} else {
		*mul = cfg->fast_mul;
		*div = cfg->fast_div;
	}
}

static int cursor_accel_handle_event(const struct device *dev, struct input_event *event,
				     uint32_t param1, uint32_t param2,
				     struct zmk_input_processor_state *state)
{
	const struct cursor_accel_config *cfg = dev->config;
	uint16_t mul;
	uint16_t div;
	int32_t value_mul;
	int16_t scaled;

	ARG_UNUSED(param1);
	ARG_UNUSED(param2);

	if (event->type != INPUT_EV_REL ||
	    (event->code != INPUT_REL_X && event->code != INPUT_REL_Y) || event->value == 0) {
		return ZMK_INPUT_PROC_CONTINUE;
	}

	band_gain(cfg, event->value, &mul, &div);
	if (div == 0) {
		div = 1;
	}

	value_mul = (int32_t)event->value * mul;
	if (state && state->remainder) {
		value_mul += *state->remainder;
	}

	scaled = (int16_t)(value_mul / div);
	if (state && state->remainder) {
		*state->remainder = (int16_t)(value_mul - ((int32_t)scaled * div));
	}

	event->value = scaled;
	return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api cursor_accel_driver_api = {
	.handle_event = cursor_accel_handle_event,
};

#define CURSOR_ACCEL_INST(n)                                                                       \
	static const struct cursor_accel_config cursor_accel_config_##n = {                       \
		.slow_max = DT_INST_PROP_OR(n, slow_max, 4),                                       \
		.mid_max = DT_INST_PROP_OR(n, mid_max, 16),                                        \
		.slow_mul = DT_INST_PROP_OR(n, slow_mul, 2),                                       \
		.slow_div = DT_INST_PROP_OR(n, slow_div, 1),                                       \
		.mid_mul = DT_INST_PROP_OR(n, mid_mul, 1),                                         \
		.mid_div = DT_INST_PROP_OR(n, mid_div, 1),                                         \
		.fast_mul = DT_INST_PROP_OR(n, fast_mul, 3),                                       \
		.fast_div = DT_INST_PROP_OR(n, fast_div, 1),                                       \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(n, NULL, NULL, NULL, &cursor_accel_config_##n, POST_KERNEL,          \
			      CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &cursor_accel_driver_api);

DT_INST_FOREACH_STATUS_OKAY(CURSOR_ACCEL_INST)
