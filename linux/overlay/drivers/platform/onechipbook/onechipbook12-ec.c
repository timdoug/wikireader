// SPDX-License-Identifier: GPL-2.0-only
/*
 * The embedded controller of the OneChipBook-12, an STC8G2K32S2. It scans the
 * keyboard, measures the battery, switches the keyboard backlight and the
 * video output, shows text on the display and passes the data of a USB serial
 * port on.
 *
 * The FPGA has a slot for one message in each direction. A message is a type
 * and two data bytes. The queues are in the controller and in this driver.
 */
#include <linux/bitfield.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kfifo.h>
#include <linux/leds.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/spinlock.h>
#include <linux/tty.h>
#include <linux/tty_driver.h>
#include <linux/tty_flip.h>

/* A read removes the received message, a write sends one. */
#define EC_MESSAGE		0x0
#define   EC_VALID		BIT(31)
#define   EC_TYPE		GENMASK(21, 16)
#define   EC_DATA1		GENMASK(15, 8)
#define   EC_DATA0		GENMASK(7, 0)
/*
 * The interrupt is requested while an enabled condition is true: a message was
 * received, or the slot for sending is free.
 */
#define EC_CONTROL		0x4
#define   EC_RECEIVE		BIT(0)
#define   EC_SEND		BIT(1)
#define   EC_CONDITIONS		GENMASK(9, 8)

/* Messages from the controller. */
#define EC_KEY			1	/* HID usage; 0 up, 1 down, 2 repeat */
#define EC_VERSION		2	/* major, minor: the answer to EC_HELLO */
#define EC_VOLTAGE		3	/* mV, low byte first */
#define EC_CHARGE		4	/* percent; 1 while charging */
#define EC_SWITCHES		5	/* bit 0 backlight, bit 2 VGA output */
/* Messages to the controller. */
#define EC_HELLO		1	/* a driver starts */
#define EC_SET			2	/* EC_SET_*, value */
#define   EC_SET_BACKLIGHT	0
#define   EC_SET_CAPS_LOCK	1
#define   EC_SET_VGA		2
#define   EC_SET_SERIAL		3	/* 1: serial data goes to this driver */
#define EC_DISPLAY_CELL		3	/* row * 32 + column, character */
#define EC_DISPLAY_SHOW		4	/* seconds; 0 clears the text */
/* Messages in both directions. */
#define EC_SERIAL1		6	/* one byte */
#define EC_SERIAL2		7	/* two bytes */
#define EC_BREAK		8	/* from the controller */

#define EC_SWITCH_BACKLIGHT	BIT(0)
#define EC_SWITCH_VGA		BIT(2)

#define EC_DISPLAY_ROWS		8
#define EC_DISPLAY_COLUMNS	32
#define EC_DISPLAY_SECONDS	10

#define EC_QUEUE		512	/* a full display and more */
#define EC_SERIAL_QUEUE		1024
#define EC_SERIAL_WAKEUP	256	/* wake writers below this */
#define EC_KEYS			0xe8

struct ec {
	struct device *dev;
	void __iomem *base;
	spinlock_t lock;		/* of everything below, and the registers */
	DECLARE_KFIFO(queue, u32, EC_QUEUE);
	DECLARE_KFIFO(serial, u8, EC_SERIAL_QUEUE);
	u32 control;
	bool started;
	bool serial_open;
	u8 switches;
	bool battery_known;
	u16 millivolts;
	u8 percent;
	bool charging;

	struct input_dev *input;
	u16 keycodes[EC_KEYS];
	struct power_supply *battery;
	struct led_classdev backlight;
	struct tty_driver *tty_driver;
	struct tty_port port;
};

/* The key codes of the HID usages from 4 on. */
static const u8 ec_keycodes[] = {
	KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J,
	KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T,
	KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
	KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
	KEY_ENTER, KEY_ESC, KEY_BACKSPACE, KEY_TAB, KEY_SPACE, KEY_MINUS,
	KEY_EQUAL, KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_BACKSLASH, KEY_BACKSLASH,
	KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE, KEY_COMMA, KEY_DOT, KEY_SLASH,
	KEY_CAPSLOCK, KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7,
	KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12, KEY_SYSRQ, KEY_SCROLLLOCK,
	KEY_PAUSE, KEY_INSERT, KEY_HOME, KEY_PAGEUP, KEY_DELETE, KEY_END,
	KEY_PAGEDOWN, KEY_RIGHT, KEY_LEFT, KEY_DOWN, KEY_UP,
};

/* The key codes of the usages from 0xe0 on. */
static const u8 ec_modifiers[] = {
	KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT, KEY_LEFTMETA,
	KEY_RIGHTCTRL, KEY_RIGHTSHIFT, KEY_RIGHTALT, KEY_RIGHTMETA,
};

static u32 ec_word(u8 type, u8 data0, u8 data1)
{
	return FIELD_PREP(EC_TYPE, type) | FIELD_PREP(EC_DATA0, data0) |
	       FIELD_PREP(EC_DATA1, data1);
}

static void ec_enable(struct ec *ec, u32 control)
{
	ec->control = control;
	writel(control, ec->base + EC_CONTROL);
}

/* With the lock held. The interrupt handler sends what is queued. */
static void ec_queue(struct ec *ec, u8 type, u8 data0, u8 data1)
{
	if (!kfifo_put(&ec->queue, ec_word(type, data0, data1)))
		dev_warn_ratelimited(ec->dev, "message %u lost\n", type);
	ec_enable(ec, ec->control | EC_SEND);
}

static void ec_send(struct ec *ec, u8 type, u8 data0, u8 data1)
{
	guard(spinlock_irqsave)(&ec->lock);
	ec_queue(ec, type, data0, data1);
}

/* The next message for the free slot. Serial data goes two bytes at a time. */
static void ec_send_next(struct ec *ec)
{
	u8 data[2] = {};
	unsigned int n;
	u32 word;

	if (kfifo_get(&ec->queue, &word)) {
		writel(word, ec->base + EC_MESSAGE);
		return;
	}
	n = kfifo_out(&ec->serial, data, 2);
	if (!n) {
		ec_enable(ec, ec->control & ~EC_SEND);
		return;
	}
	writel(ec_word(EC_SERIAL1 + n - 1, data[0], data[1]), ec->base + EC_MESSAGE);
	if (kfifo_len(&ec->serial) < EC_SERIAL_WAKEUP)
		tty_port_tty_wakeup(&ec->port);
}

static void ec_key(struct ec *ec, u8 usage, u8 state)
{
	/* The input core repeats keys. */
	if (usage >= EC_KEYS || state > 1)
		return;
	input_event(ec->input, EV_MSC, MSC_SCAN, usage);
	input_report_key(ec->input, ec->keycodes[usage], state);
	input_sync(ec->input);
}

static void ec_receive(struct ec *ec, u32 word)
{
	u8 type = FIELD_GET(EC_TYPE, word);
	u8 data[2] = { FIELD_GET(EC_DATA0, word), FIELD_GET(EC_DATA1, word) };

	/* What came before the answer to EC_HELLO was for the last driver. */
	if (type == EC_VERSION) {
		if (!ec->started)
			dev_info(ec->dev, "firmware %u.%u\n", data[0], data[1]);
		ec->started = true;
	}
	if (!ec->started)
		return;

	switch (type) {
	case EC_KEY:
		ec_key(ec, data[0], data[1]);
		break;
	case EC_VOLTAGE:
		ec->millivolts = data[1] << 8 | data[0];
		break;
	case EC_CHARGE:
		ec->battery_known = true;
		if (ec->percent != data[0] || ec->charging != data[1]) {
			ec->percent = data[0];
			ec->charging = data[1];
			power_supply_changed(ec->battery);
		}
		break;
	case EC_SWITCHES:
		ec->switches = data[0];
		break;
	case EC_SERIAL1:
	case EC_SERIAL2:
		tty_insert_flip_string(&ec->port, data, type - EC_SERIAL1 + 1);
		tty_flip_buffer_push(&ec->port);
		break;
	case EC_BREAK:
		tty_insert_flip_char(&ec->port, 0, TTY_BREAK);
		tty_flip_buffer_push(&ec->port);
		break;
	}
}

static irqreturn_t ec_interrupt(int irq, void *data)
{
	struct ec *ec = data;
	u32 control, word;

	guard(spinlock_irqsave)(&ec->lock);
	control = readl(ec->base + EC_CONTROL);
	if (!(FIELD_GET(EC_CONDITIONS, control) & control))
		return IRQ_NONE;
	/* The interrupt is for the start of a request, so none may be left. */
	do {
		word = readl(ec->base + EC_MESSAGE);
		if (word & EC_VALID)
			ec_receive(ec, word);
		else if (control & EC_SEND)
			ec_send_next(ec);
		control = readl(ec->base + EC_CONTROL);
	} while (FIELD_GET(EC_CONDITIONS, control) & control);
	return IRQ_HANDLED;
}

/* Keyboard */

static int ec_input_event(struct input_dev *input, unsigned int type,
			  unsigned int code, int value)
{
	struct ec *ec = input_get_drvdata(input);

	if (type != EV_LED || code != LED_CAPSL)
		return -EINVAL;
	ec_send(ec, EC_SET, EC_SET_CAPS_LOCK, value);
	return 0;
}

static int ec_register_input(struct ec *ec)
{
	struct input_dev *input = devm_input_allocate_device(ec->dev);
	unsigned int i;

	if (!input)
		return -ENOMEM;
	input->name = "OneChipBook-12 keyboard";
	input->phys = "onechipbook12-ec/input0";
	input->id.bustype = BUS_HOST;
	input->event = ec_input_event;
	for (i = 0; i < ARRAY_SIZE(ec_keycodes); i++)
		ec->keycodes[4 + i] = ec_keycodes[i];
	for (i = 0; i < ARRAY_SIZE(ec_modifiers); i++)
		ec->keycodes[0xe0 + i] = ec_modifiers[i];
	input->keycode = ec->keycodes;
	input->keycodesize = sizeof(ec->keycodes[0]);
	input->keycodemax = ARRAY_SIZE(ec->keycodes);
	for (i = 0; i < EC_KEYS; i++)
		if (ec->keycodes[i])
			input_set_capability(input, EV_KEY, ec->keycodes[i]);
	input_set_capability(input, EV_MSC, MSC_SCAN);
	input_set_capability(input, EV_LED, LED_CAPSL);
	__set_bit(EV_REP, input->evbit);
	input_set_drvdata(input, ec);
	ec->input = input;
	return input_register_device(input);
}

/* Battery */

static const enum power_supply_property ec_battery_properties[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_CAPACITY,
};

static int ec_battery_get(struct power_supply *battery,
			  enum power_supply_property property,
			  union power_supply_propval *value)
{
	struct ec *ec = power_supply_get_drvdata(battery);

	guard(spinlock_irqsave)(&ec->lock);
	switch (property) {
	case POWER_SUPPLY_PROP_PRESENT:
		value->intval = ec->battery_known;
		return 0;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		value->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		return 0;
	case POWER_SUPPLY_PROP_STATUS:
		/* The charger signals charging only. */
		value->intval = !ec->battery_known ? POWER_SUPPLY_STATUS_UNKNOWN :
				ec->charging ? POWER_SUPPLY_STATUS_CHARGING :
					       POWER_SUPPLY_STATUS_DISCHARGING;
		return 0;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		value->intval = ec->millivolts * 1000;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		value->intval = ec->percent;
		break;
	default:
		return -EINVAL;
	}
	return ec->battery_known ? 0 : -ENODATA;
}

static const struct power_supply_desc ec_battery = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = ec_battery_properties,
	.num_properties = ARRAY_SIZE(ec_battery_properties),
	.get_property = ec_battery_get,
};

/* Keyboard backlight */

static void ec_backlight_set(struct led_classdev *led,
			     enum led_brightness brightness)
{
	struct ec *ec = container_of(led, struct ec, backlight);

	ec_send(ec, EC_SET, EC_SET_BACKLIGHT, brightness != 0);
}

/* The Fn keys change it too. */
static enum led_brightness ec_backlight_get(struct led_classdev *led)
{
	struct ec *ec = container_of(led, struct ec, backlight);

	return READ_ONCE(ec->switches) & EC_SWITCH_BACKLIGHT ? 1 : 0;
}

/* USB serial port */

static int ec_port_activate(struct tty_port *port, struct tty_struct *tty)
{
	struct ec *ec = container_of(port, struct ec, port);

	guard(spinlock_irqsave)(&ec->lock);
	kfifo_reset(&ec->serial);
	ec->serial_open = true;
	ec_queue(ec, EC_SET, EC_SET_SERIAL, 1);
	return 0;
}

static void ec_port_shutdown(struct tty_port *port)
{
	struct ec *ec = container_of(port, struct ec, port);

	guard(spinlock_irqsave)(&ec->lock);
	ec->serial_open = false;
	kfifo_reset(&ec->serial);
	ec_queue(ec, EC_SET, EC_SET_SERIAL, 0);
}

static const struct tty_port_operations ec_port_ops = {
	.activate = ec_port_activate,
	.shutdown = ec_port_shutdown,
};

static int ec_tty_install(struct tty_driver *driver, struct tty_struct *tty)
{
	struct ec *ec = driver->driver_state;

	tty->driver_data = ec;
	return tty_port_install(&ec->port, driver, tty);
}

static int ec_tty_open(struct tty_struct *tty, struct file *file)
{
	return tty_port_open(tty->port, tty, file);
}

static void ec_tty_close(struct tty_struct *tty, struct file *file)
{
	tty_port_close(tty->port, tty, file);
}

static void ec_tty_hangup(struct tty_struct *tty)
{
	tty_port_hangup(tty->port);
}

static ssize_t ec_tty_write(struct tty_struct *tty, const u8 *data, size_t count)
{
	struct ec *ec = tty->driver_data;

	guard(spinlock_irqsave)(&ec->lock);
	if (!ec->serial_open)
		return 0;
	count = kfifo_in(&ec->serial, data, count);
	if (count)
		ec_enable(ec, ec->control | EC_SEND);
	return count;
}

static unsigned int ec_tty_write_room(struct tty_struct *tty)
{
	struct ec *ec = tty->driver_data;

	guard(spinlock_irqsave)(&ec->lock);
	return ec->serial_open ? kfifo_avail(&ec->serial) : 0;
}

static unsigned int ec_tty_chars_in_buffer(struct tty_struct *tty)
{
	struct ec *ec = tty->driver_data;

	guard(spinlock_irqsave)(&ec->lock);
	return kfifo_len(&ec->serial);
}

static const struct tty_operations ec_tty_ops = {
	.install = ec_tty_install,
	.open = ec_tty_open,
	.close = ec_tty_close,
	.hangup = ec_tty_hangup,
	.write = ec_tty_write,
	.write_room = ec_tty_write_room,
	.chars_in_buffer = ec_tty_chars_in_buffer,
};

static void ec_unregister_tty(void *data)
{
	struct ec *ec = data;

	tty_unregister_device(ec->tty_driver, 0);
	tty_unregister_driver(ec->tty_driver);
	tty_driver_kref_put(ec->tty_driver);
	tty_port_destroy(&ec->port);
}

static int ec_register_tty(struct ec *ec)
{
	struct tty_driver *driver;
	struct device *tty;
	int ret;

	driver = tty_alloc_driver(1, TTY_DRIVER_REAL_RAW | TTY_DRIVER_DYNAMIC_DEV |
				     TTY_DRIVER_UNNUMBERED_NODE);
	if (IS_ERR(driver))
		return PTR_ERR(driver);
	driver->driver_name = "onechipbook12-ec";
	driver->name = "ttyOCB";
	driver->type = TTY_DRIVER_TYPE_SERIAL;
	driver->subtype = SERIAL_TYPE_NORMAL;
	driver->init_termios = tty_std_termios;
	driver->init_termios.c_cflag = B115200 | CS8 | CREAD | HUPCL | CLOCAL;
	driver->driver_state = ec;
	tty_set_operations(driver, &ec_tty_ops);

	tty_port_init(&ec->port);
	ec->port.ops = &ec_port_ops;
	ec->tty_driver = driver;
	ret = tty_register_driver(driver);
	if (ret)
		goto err_put;
	tty = tty_port_register_device(&ec->port, driver, 0, ec->dev);
	if (IS_ERR(tty)) {
		ret = PTR_ERR(tty);
		goto err_unregister;
	}
	return devm_add_action_or_reset(ec->dev, ec_unregister_tty, ec);

err_unregister:
	tty_unregister_driver(driver);
err_put:
	tty_driver_kref_put(driver);
	tty_port_destroy(&ec->port);
	return ret;
}

/* Display */

static ssize_t video_output_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	struct ec *ec = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", READ_ONCE(ec->switches) & EC_SWITCH_VGA ?
				       "vga" : "lcd");
}

static ssize_t video_output_store(struct device *dev, struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct ec *ec = dev_get_drvdata(dev);
	static const char * const outputs[] = { "lcd", "vga" };
	int output = sysfs_match_string(outputs, buf);

	if (output < 0)
		return output;
	ec_send(ec, EC_SET, EC_SET_VGA, output);
	return count;
}
static DEVICE_ATTR_RW(video_output);

/* Up to eight lines of 32 characters, shown by the display for ten seconds. */
static ssize_t display_text_store(struct device *dev, struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct ec *ec = dev_get_drvdata(dev);
	unsigned int row = 0, column = 0;
	size_t i;

	guard(spinlock_irqsave)(&ec->lock);
	if (kfifo_avail(&ec->queue) < EC_DISPLAY_ROWS * EC_DISPLAY_COLUMNS + 2)
		return -EBUSY;
	ec_queue(ec, EC_DISPLAY_SHOW, 0, 0);
	for (i = 0; i < count && row < EC_DISPLAY_ROWS; i++) {
		if (buf[i] == '\n') {
			row++;
			column = 0;
		} else if (column < EC_DISPLAY_COLUMNS) {
			if (buf[i] > ' ' && buf[i] < 0x7f)
				ec_queue(ec, EC_DISPLAY_CELL,
					 row * EC_DISPLAY_COLUMNS + column, buf[i]);
			column++;
		}
	}
	if (count && (count > 1 || buf[0] != '\n'))
		ec_queue(ec, EC_DISPLAY_SHOW, EC_DISPLAY_SECONDS, 0);
	return count;
}
static DEVICE_ATTR_WO(display_text);

static struct attribute *ec_attrs[] = {
	&dev_attr_video_output.attr,
	&dev_attr_display_text.attr,
	NULL
};
ATTRIBUTE_GROUPS(ec);

static void ec_stop(void *data)
{
	struct ec *ec = data;

	guard(spinlock_irqsave)(&ec->lock);
	ec_enable(ec, 0);
}

static int ec_probe(struct platform_device *pdev)
{
	struct power_supply_config config = {};
	struct device *dev = &pdev->dev;
	struct ec *ec;
	int irq, ret;
	bool started;

	ec = devm_kzalloc(dev, sizeof(*ec), GFP_KERNEL);
	if (!ec)
		return -ENOMEM;
	ec->dev = dev;
	spin_lock_init(&ec->lock);
	INIT_KFIFO(ec->queue);
	INIT_KFIFO(ec->serial);
	platform_set_drvdata(pdev, ec);

	ec->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ec->base))
		return PTR_ERR(ec->base);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ec_enable(ec, 0);

	ret = ec_register_input(ec);
	if (ret)
		return dev_err_probe(dev, ret, "cannot register the keyboard\n");

	config.drv_data = ec;
	config.fwnode = dev_fwnode(dev);
	ec->battery = devm_power_supply_register(dev, &ec_battery, &config);
	if (IS_ERR(ec->battery))
		return dev_err_probe(dev, PTR_ERR(ec->battery),
				     "cannot register the battery\n");

	ec->backlight.name = "onechipbook::kbd_backlight";
	ec->backlight.max_brightness = 1;
	ec->backlight.brightness_set = ec_backlight_set;
	ec->backlight.brightness_get = ec_backlight_get;
	ec->backlight.flags = LED_RETAIN_AT_SHUTDOWN;
	ret = devm_led_classdev_register(dev, &ec->backlight);
	if (ret)
		return dev_err_probe(dev, ret, "cannot register the backlight\n");

	ret = ec_register_tty(ec);
	if (ret)
		return dev_err_probe(dev, ret, "cannot register the serial port\n");

	ret = devm_add_action_or_reset(dev, ec_stop, ec);
	if (ret)
		return ret;
	ret = devm_request_irq(dev, irq, ec_interrupt, 0, dev_name(dev), ec);
	if (ret)
		return dev_err_probe(dev, ret, "cannot request the interrupt\n");

	/*
	 * Registering the keyboard sets the LEDs, and that message has enabled
	 * the request for a free slot. The interrupt is for the start of a
	 * request, and a received message may be waiting, so end the request.
	 */
	scoped_guard(spinlock_irqsave, &ec->lock) {
		ec_enable(ec, 0);
		ec_enable(ec, EC_RECEIVE);
		ec_queue(ec, EC_HELLO, 0, 0);
	}
	/* About a millisecond, or never with an older firmware. */
	ret = read_poll_timeout(READ_ONCE, started, started, 1000, 50000, false,
				ec->started);
	if (ret)
		dev_warn(dev, "no answer from the controller\n");
	return 0;
}

static const struct of_device_id ec_of_match[] = {
	{ .compatible = "onechipbook,onechipbook-12-ec" },
	{ }
};
MODULE_DEVICE_TABLE(of, ec_of_match);

static struct platform_driver ec_driver = {
	.driver = {
		.name = "onechipbook12-ec",
		.of_match_table = ec_of_match,
		.dev_groups = ec_groups,
	},
	.probe = ec_probe,
};
module_platform_driver(ec_driver);

MODULE_DESCRIPTION("OneChipBook-12 embedded controller");
MODULE_LICENSE("GPL");
