#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/gpio/consumer.h>
#include <linux/workqueue.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/sysfs.h>
#include <linux/jiffies.h>
#include <linux/kstrtox.h>

/* Private data for our LED device */
struct gpio_led_data {
	struct gpio_desc *gpio; // physical GPIO ussed by the LED

	struct delayed_work
		blink_work; // represents the delayed work responsible for blinking

	struct mutex lock; // protetcts share state and GPIO operations
	struct mutex control_lock; // serializes conrol operations

	unsigned int interval; // blinking interval

	bool enabled; // indicates whether the LED is enabled
	bool led_on; // stores the current logical LED state
};

// This function is responsible for blinking the LED
static void gpio_led_blink_work(struct work_struct *work)
{
	struct gpio_led_data *data;

	// find pointer to enclosing struct of work
	data = container_of(work, struct gpio_led_data, blink_work.work);

	// lock
	mutex_lock(&data->lock);

	if (data->enabled && data->interval > 0) {
		// toggle LED state
		data->led_on = !data->led_on;

		// Apply new state to GPIO
		gpiod_set_value_cansleep(data->gpio, data->led_on);

		// Interval
		schedule_delayed_work(&data->blink_work,
				      secs_to_jiffies(data->interval));
	}

	// Unlock
	mutex_unlock(&data->lock);
}

// This function turn the LED on and starts blinking if an interval has been configured
// Called when userspave writes to /sys/devices/platform/.../on file
// Params:
// 	- dev - device associated with the sysfs attribute
// 	- attr - attribute being accessed
// 	- buf - data written from userspace
// 	- count - number of bytes written

static ssize_t on_store(struct device *dev, struct device_attribute *attr,
			const char *buf, size_t count)
{
	// Retreive driver data
	struct gpio_led_data *data = dev_get_drvdata(dev);

	// validate user input, we only accept 1
	// sysfs_streq() handles the trailing newline addes by echo
	if (!sysfs_streq(buf, "1"))
		return -EINVAL;

	// protect control operations like:
	// echo 1 > on; echo 1 > off;
	mutex_lock(&data->control_lock);

	// Cancel existing blinking/pending delayed work
	// _sync waits for the work function to finish if it is already executing
	// prevents us from changing the LED state while an old blinking operation is still running
	cancel_delayed_work_sync(&data->blink_work);

	// lock the state
	mutex_lock(&data->lock);

	// LED enabled
	data->enabled = true;

	// logical state ON
	data->led_on = true;

	// Turn the physical LED on
	gpiod_set_value_cansleep(data->gpio, 1);

	// Start blinking if interval is configured > 0
	if (data->interval > 0) {
		schedule_delayed_work(&data->blink_work,
				      secs_to_jiffies(data->interval));
	}

	// Release mutexes
	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	return count;
}

// Turns the LED off and stops blinking
// Called when userspace writes to the off sysfs file
static ssize_t off_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct gpio_led_data *data = dev_get_drvdata(dev);

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;

	mutex_lock(&data->control_lock);

	cancel_delayed_work_sync(&data->blink_work);

	mutex_lock(&data->lock);

	data->enabled = false;
	data->led_on = false;

	gpiod_set_value_cansleep(data->gpio, 0);

	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	return count;
}

static ssize_t interval_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct gpio_led_data *data = dev_get_drvdata(dev);
	unsigned int interval;
	int ret;

	// Convert userspace input to an int
	ret = kstrtouint(buf, 10, &interval);

	if (ret)
		return ret;

	mutex_lock(&data->control_lock);

	// Cancel previous blinking
	cancel_delayed_work_sync(&data->blink_work);

	mutex_lock(&data->lock);

	data->interval = interval;

	if (data->enabled) {
		// start from on state
		data->led_on = true;

		gpiod_set_value_cansleep(data->gpio, 1);

		// start blinking
		if (interval > 0) {
			schedule_delayed_work(&data->blink_work,
					      secs_to_jiffies(interval));
		}
	}

	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	return count;
}

// Create write-only attributes for a device
// This will register the callback with _store
static DEVICE_ATTR_WO(on);
static DEVICE_ATTR_WO(off);
static DEVICE_ATTR_WO(interval);

// Array containing pointers to our sysfs attributes
static struct attribute *gpio_led_attrs[] = {
	&dev_attr_on.attr, // structure generaed by DEVICE_ATTR_WO(on)
	&dev_attr_off.attr,
	&dev_attr_interval.attr,
	NULL,
	// .attr member contains generic sysfs attribute info
};

// groups sysfs attributes together
// instead of creating three seperate sysfs files manually, we register them as one group
static const struct attribute_group gpio_led_attr_group = {
	.attrs = gpio_led_attrs,
};

// The kernel calls probe() when it finds a platform device mathcing our driver's Device Tree compatible string
// 	- compatible = "custom,gpio-led";
// probe function initializes everything needed for our LED driver
static int gpio_led_probe(struct platform_device *pdev)
{
	// Pointer to driver data
	struct gpio_led_data *data;

	// function return values
	int ret;

	// Log initial message
	dev_info(&pdev->dev, "GPIO LED probe started\n");

	// Allocate zero initialized memory for gpio_led_data structure
	// devm_ indicates device-managed memory, kernel auto releases this memory when device is detached
	// &pdev->dev - device managing this allocation
	data = devm_kzalloc(&pdev->dev, sizeof(*data), GFP_KERNEL);

	// alloc check
	if (!data)
		return -ENOMEM;

	// Get GPIO from Device Tree
	data->gpio = devm_gpiod_get(&pdev->dev, NULL, GPIOD_OUT_LOW);

	// Check
	if (IS_ERR(data->gpio)) { // IS_ERR check whether returned pointer represents and error
		ret = PTR_ERR(data->gpio); // PTR_ERR extracts the error code
		dev_err(&pdev->dev, "Failed to get GPIO: %d\n", ret);
		return ret;
	}

	// Mutexes

	// Protects shared state
	// - enabled
	// - led_on
	// - interval
	mutex_init(&data->lock);

	// Serializes control operations
	// - on_store()
	// - off_store()
	// - interval_store()
	// - device removal
	mutex_init(&data->control_lock);

	// initializes delayed work structure
	// Tells the kernel which function to execute when the delayed work is scheduled
	INIT_DELAYED_WORK(&data->blink_work, gpio_led_blink_work);

	// Initial states
	data->interval = 0;
	data->enabled = false;
	data->led_on = false;

	// Associate data with platform device
	// Later we can retrieve it with _get_drvdata(pdev)
	platform_set_drvdata(pdev, data);

	// Register our attribute group with the devices kernel object
	// this creates 3 files which will become accessible through sysfs
	ret = sysfs_create_group(&pdev->dev.kobj, &gpio_led_attr_group);

	// check
	if (ret) {
		dev_err(&pdev->dev, "Failed to create sysfs group\n");
		return ret;
	}

	dev_info(&pdev->dev, "GPIO LED initialized\n");

	return 0;
}

// This function cleans up the driver when the device is removed or the driver is unloaded
// Reverses initialization performed by probe()
static void gpio_led_remove(struct platform_device *pdev)
{
	struct gpio_led_data *data = platform_get_drvdata(pdev);

	// Remove sysfs files
	sysfs_remove_group(&pdev->dev.kobj, &gpio_led_attr_group);

	mutex_lock(&data->control_lock);

	// Stop blinking to ensure no workqueque function is still executing
	// Otherwise work function might try to access a GPIO that is n/a
	cancel_delayed_work_sync(&data->blink_work);

	mutex_lock(&data->lock);

	// Disable led
	data->enabled = false;
	data->led_on = false;

	/// Turn off the physical LED
	gpiod_set_value_cansleep(data->gpio, 0);

	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	dev_info(&pdev->dev, "GPIO LED removed\n");
}

// Defines which Device Tree devices this driver supports
// Kernel uses this table to match Device Tree devices with platform drivers
static const struct of_device_id gpio_led_of_match[] = {
	{ .compatible = "custom,gpio-led" },
	{}
};

// Exports Device Tree matching information as module metadata
// Allows module loading mechanism to identify which hardware devices a module supports
// of indicate that this is an Open Firmware matching table (Device Tree)
MODULE_DEVICE_TABLE(of, gpio_led_of_match);

// Defines our platform driver and connects all of its components
// 	- .probe - tells the platform driver which function to call when a matching device is found
// 	- .remove - tells the subsystem which function to call when the device is removed.
//	- .name - assigns a name to our driver
//	- .of_match_table - connects our Device Tree matching table to the driver,
//	   this allows the kernel to match compatilble string with our platform driver
static struct platform_driver gpio_led_driver = {
    .probe = gpio_led_probe,
    .remove = gpio_led_remove,

    .driver = {
        .name = "gpio-led",
        .of_match_table = gpio_led_of_match,
    },
};

// Registers our platform driver with the Linux platform driver subsystem,
// we don't need to write the module_init and module_exit functions.
module_platform_driver(gpio_led_driver);

MODULE_LICENSE("GPL");

// platform_set_drvdata(pdev, data); <---- this associates our private data with platform device
// then we can retreive this data when we want to using _get_drvdata(pdev)
// changing this data will change it everywhere

// How driver connects everyhting to hardware:
// 1. Uses .of_match_table = gpio_led_of_match to match hardware

// 2. When a matching device is found gpio_led_probe is triggered

// 3. probe performs initialization

// a) allocates gpio_led_data
// b) obtains GPIO descriptor
// c) initializes mutexes
// d) initializes state variables
// e) associates private data with device
// f) creates sysfs attributes

// 4. At this point driver can receive commands