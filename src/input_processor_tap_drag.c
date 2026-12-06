/*
 * SPDX-License-Identifier: MIT
 *
 * A quick second tap is a double click. Holding that second touch, or moving
 * it past a small threshold, holds the left button. Lifting that finger
 * keeps the hold. The next finger down and up releases it, even when the
 * trackpad does not report a tap. A real tap on that lift is still a click.
 * The first tap is delayed so it is not also sent as a click.
 */

/* Second finger down this long, with no lift, starts drag lock. */
#define TAP_DRAG_HOLD_MS 250
/* After the second finger lifts, wait this long for its tap. */
#define TAP_DRAG_LIFT_MS 80
/* Ignore smaller motion so a slow roll does not latch the button. */
#define TAP_DRAG_MOVE_MIN 12

#define DT_DRV_COMPAT zmk_input_processor_tap_drag

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <zmk/endpoints.h>
#include <zmk/hid.h>
#include <zephyr/logging/log.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

enum tap_drag_state {
	TAP_DRAG_IDLE,
	TAP_DRAG_SAW_DOWN,
	TAP_DRAG_WAIT_SECOND,
	TAP_DRAG_SECOND_DOWN,
	TAP_DRAG_SECOND_LIFT,
	TAP_DRAG_HELD,
};

struct tap_drag_config {
	uint16_t double_tap_ms;
};

struct tap_drag_data {
	struct k_work_delayable click_work;
	struct k_work_delayable hold_work;
	struct k_work_delayable lift_work;
	struct k_mutex lock;
	enum tap_drag_state state;
	bool swallow_release_tap;
	bool button_held;
};

static void send_left_button(bool pressed)
{
	zmk_hid_mouse_movement_set(0, 0);
	zmk_hid_mouse_scroll_set(0, 0);
	if (pressed) {
		zmk_hid_mouse_button_press(0);
	} else {
		zmk_hid_mouse_button_release(0);
	}
	zmk_endpoints_send_mouse_report();
}

static void send_click(void)
{
	send_left_button(true);
	send_left_button(false);
}

/* Clear every held count, then send one button-up report. */
static void force_release_button(void)
{
	zmk_hid_mouse_movement_set(0, 0);
	zmk_hid_mouse_scroll_set(0, 0);
	for (int i = 0; i < 4; i++) {
		if (zmk_hid_mouse_button_release(0) != 0) {
			break;
		}
	}
	zmk_endpoints_send_mouse_report();
}

static void drop_button(struct tap_drag_data *data, bool *release)
{
	if (!data->button_held) {
		return;
	}
	data->button_held = false;
	data->state = TAP_DRAG_IDLE;
	data->swallow_release_tap = false;
	*release = true;
}

static void click_work_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct tap_drag_data *data = CONTAINER_OF(dwork, struct tap_drag_data, click_work);

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != TAP_DRAG_WAIT_SECOND) {
		k_mutex_unlock(&data->lock);
		return;
	}
	data->state = TAP_DRAG_IDLE;
	k_mutex_unlock(&data->lock);

	send_click();
}

static void hold_work_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct tap_drag_data *data = CONTAINER_OF(dwork, struct tap_drag_data, hold_work);

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != TAP_DRAG_SECOND_DOWN) {
		k_mutex_unlock(&data->lock);
		return;
	}
	data->state = TAP_DRAG_HELD;
	data->swallow_release_tap = true;
	if (!data->button_held) {
		data->button_held = true;
		k_mutex_unlock(&data->lock);
		send_left_button(true);
		return;
	}
	k_mutex_unlock(&data->lock);
}

static void lift_work_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct tap_drag_data *data = CONTAINER_OF(dwork, struct tap_drag_data, lift_work);

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->state != TAP_DRAG_SECOND_LIFT) {
		k_mutex_unlock(&data->lock);
		return;
	}
	data->state = TAP_DRAG_IDLE;
	k_mutex_unlock(&data->lock);

	send_click();
}

static int tap_drag_handle_event(const struct device *dev, struct input_event *event,
				 uint32_t param1, uint32_t param2,
				 struct zmk_input_processor_state *state)
{
	const struct tap_drag_config *cfg = dev->config;
	struct tap_drag_data *data = dev->data;

	ARG_UNUSED(param1);
	ARG_UNUSED(param2);
	ARG_UNUSED(state);

	if (event->type == INPUT_EV_REL &&
	    (event->code == INPUT_REL_X || event->code == INPUT_REL_Y) && event->value != 0) {
		bool press = false;
		int32_t mag = event->value < 0 ? -(int32_t)event->value : (int32_t)event->value;

		k_mutex_lock(&data->lock, K_FOREVER);
		if (data->state == TAP_DRAG_SECOND_DOWN && mag >= TAP_DRAG_MOVE_MIN &&
		    !data->button_held) {
			data->state = TAP_DRAG_HELD;
			data->swallow_release_tap = true;
			data->button_held = true;
			press = true;
		}
		k_mutex_unlock(&data->lock);

		if (press) {
			k_work_cancel_delayable(&data->hold_work);
			send_left_button(true);
		}
		return ZMK_INPUT_PROC_CONTINUE;
	}

	if (event->type != INPUT_EV_KEY) {
		return ZMK_INPUT_PROC_CONTINUE;
	}

	if (event->code == INPUT_BTN_0) {
		bool arm = false;
		bool release = false;
		bool double_click = false;

		k_mutex_lock(&data->lock, K_FOREVER);
		if (event->value) {
			if (data->state != TAP_DRAG_HELD && data->state != TAP_DRAG_SECOND_LIFT) {
				data->state = TAP_DRAG_SAW_DOWN;
			}
		} else if (data->state == TAP_DRAG_SECOND_LIFT) {
			data->state = TAP_DRAG_IDLE;
			double_click = true;
		} else if (data->state == TAP_DRAG_SAW_DOWN) {
			data->state = TAP_DRAG_WAIT_SECOND;
			arm = true;
		} else if (data->state == TAP_DRAG_HELD && data->swallow_release_tap) {
			data->swallow_release_tap = false;
		} else if (data->state == TAP_DRAG_HELD) {
			drop_button(data, &release);
		}
		k_mutex_unlock(&data->lock);

		if (arm) {
			k_work_reschedule(&data->click_work, K_MSEC(cfg->double_tap_ms));
		} else if (double_click) {
			k_work_cancel_delayable(&data->lift_work);
			send_click();
			send_click();
		} else if (release) {
			force_release_button();
			send_click();
		}
		return ZMK_INPUT_PROC_STOP;
	}

	if (event->code == INPUT_BTN_TOUCH) {
		bool arm_hold = false;
		bool arm_lift = false;
		bool release = false;

		k_mutex_lock(&data->lock, K_FOREVER);
		if (event->value && data->state == TAP_DRAG_WAIT_SECOND) {
			data->state = TAP_DRAG_SECOND_DOWN;
			arm_hold = true;
		} else if (!event->value && data->state == TAP_DRAG_SECOND_DOWN) {
			data->state = TAP_DRAG_SECOND_LIFT;
			arm_lift = true;
		} else if (event->value && data->state == TAP_DRAG_HELD) {
			data->swallow_release_tap = false;
		} else if (!event->value && data->state == TAP_DRAG_HELD &&
			   !data->swallow_release_tap) {
			drop_button(data, &release);
		}
		k_mutex_unlock(&data->lock);

		if (arm_hold) {
			k_work_cancel_delayable(&data->click_work);
			k_work_reschedule(&data->hold_work, K_MSEC(TAP_DRAG_HOLD_MS));
		} else if (arm_lift) {
			k_work_cancel_delayable(&data->hold_work);
			k_work_reschedule(&data->lift_work, K_MSEC(TAP_DRAG_LIFT_MS));
		} else if (release) {
			force_release_button();
		}
		return ZMK_INPUT_PROC_CONTINUE;
	}

	return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api tap_drag_driver_api = {
	.handle_event = tap_drag_handle_event,
};

static int tap_drag_init(const struct device *dev)
{
	struct tap_drag_data *data = dev->data;

	data->state = TAP_DRAG_IDLE;
	data->swallow_release_tap = false;
	data->button_held = false;
	k_mutex_init(&data->lock);
	k_work_init_delayable(&data->click_work, click_work_handler);
	k_work_init_delayable(&data->hold_work, hold_work_handler);
	k_work_init_delayable(&data->lift_work, lift_work_handler);
	return 0;
}

#define TAP_DRAG_INST(n)                                                                           \
	static const struct tap_drag_config tap_drag_config_##n = {                                \
		.double_tap_ms = DT_INST_PROP_OR(n, double_tap_ms, 200),                           \
	};                                                                                         \
	static struct tap_drag_data tap_drag_data_##n;                                             \
	DEVICE_DT_INST_DEFINE(n, tap_drag_init, NULL, &tap_drag_data_##n, &tap_drag_config_##n,    \
			      POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                   \
			      &tap_drag_driver_api);

DT_INST_FOREACH_STATUS_OKAY(TAP_DRAG_INST)
