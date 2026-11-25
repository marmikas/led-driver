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

struct gpio_led_data
{
	struct gpio_desc *gpio;

	struct delayed_work blink_work;
	struct mutex lock;
	struct mutex control_lock;

	unsigned int interval;

	bool enabled;
	bool led_on;
};

static void gpio_led_blink_work(struct work_struct *work)
{
	struct gpio_led_data *data;

	data = container_of(work, struct gpio_led_data, blink_work.work);

	mutex_lock(&data->lock);

	if (data->enabled && data->interval > 0)
	{
		data->led_on = !data->led_on;
		gpiod_set_value_cansleep(data->gpio, data->led_on);
		schedule_delayed_work(&data->blink_work, secs_to_jiffies(data->interval));
	}

	mutex_unlock(&data->lock);
}

static ssize_t on_store(struct device *dev, struct device_attribute *attr,
						const char *buf, size_t count)
{

	struct gpio_led_data *data = dev_get_drvdata(dev);

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;

	mutex_lock(&data->control_lock);

	cancel_delayed_work_sync(&data->blink_work);

	mutex_lock(&data->lock);

	data->enabled = true;
	data->led_on = true;

	gpiod_set_value_cansleep(data->gpio, 1);

	if (data->interval > 0)
	{
		schedule_delayed_work(&data->blink_work, secs_to_jiffies(data->interval));
	}

	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	return count;
}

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

	ret = kstrtouint(buf, 10, &interval);

	if (ret)
		return ret;

	mutex_lock(&data->control_lock);

	cancel_delayed_work_sync(&data->blink_work);

	mutex_lock(&data->lock);

	data->interval = interval;

	if (data->enabled)
	{

		data->led_on = true;

		gpiod_set_value_cansleep(data->gpio, 1);

		if (interval > 0)
		{
			schedule_delayed_work(&data->blink_work, secs_to_jiffies(interval));
		}
	}

	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	return count;
}

static DEVICE_ATTR_WO(on);
static DEVICE_ATTR_WO(off);
static DEVICE_ATTR_WO(interval);

static struct attribute *gpio_led_attrs[] = {
	&dev_attr_on.attr,
	&dev_attr_off.attr,
	&dev_attr_interval.attr,
	NULL,

};

static const struct attribute_group gpio_led_attr_group = {
	.attrs = gpio_led_attrs,
};

static int gpio_led_probe(struct platform_device *pdev)
{
	// Pointer to driver data
	struct gpio_led_data *data;
	int ret;

	dev_info(&pdev->dev, "GPIO LED probe started\n");

	data = devm_kzalloc(&pdev->dev, sizeof(*data), GFP_KERNEL);

	if (!data)
		return -ENOMEM;

	// Get GPIO descriptor
	data->gpio = devm_gpiod_get(&pdev->dev, NULL, GPIOD_OUT_LOW);

	if (IS_ERR(data->gpio))
	{							   // IS_ERR check whether returned pointer represents and error
		ret = PTR_ERR(data->gpio); // PTR_ERR extracts the error code
		dev_err(&pdev->dev, "Failed to get GPIO: %d\n", ret);
		return ret;
	}

	mutex_init(&data->lock);

	mutex_init(&data->control_lock);

	INIT_DELAYED_WORK(&data->blink_work, gpio_led_blink_work);

	data->interval = 0;
	data->enabled = false;
	data->led_on = false;

	platform_set_drvdata(pdev, data);

	ret = sysfs_create_group(&pdev->dev.kobj, &gpio_led_attr_group);

	if (ret)
	{
		dev_err(&pdev->dev, "Failed to create sysfs group\n");
		return ret;
	}

	dev_info(&pdev->dev, "GPIO LED initialized\n");

	return 0;
}

static void gpio_led_remove(struct platform_device *pdev)
{
	struct gpio_led_data *data = platform_get_drvdata(pdev);

	sysfs_remove_group(&pdev->dev.kobj, &gpio_led_attr_group);

	mutex_lock(&data->control_lock);

	cancel_delayed_work_sync(&data->blink_work);

	mutex_lock(&data->lock);

	data->enabled = false;
	data->led_on = false;

	gpiod_set_value_cansleep(data->gpio, 0);

	mutex_unlock(&data->lock);
	mutex_unlock(&data->control_lock);

	dev_info(&pdev->dev, "GPIO LED removed\n");
}

static const struct of_device_id gpio_led_of_match[] = {
	{.compatible = "custom,gpio-led"},
	{}};

MODULE_DEVICE_TABLE(of, gpio_led_of_match);

static struct platform_driver gpio_led_driver = {
	.probe = gpio_led_probe,
	.remove = gpio_led_remove,

	.driver = {
		.name = "gpio-led",
		.of_match_table = gpio_led_of_match,
	},
};

module_platform_driver(gpio_led_driver);

MODULE_LICENSE("GPL");
