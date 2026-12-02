# GPIO LED Platform Driver

## Purpose

This project is a Linux kernel platform driver for controlling an LED connected to GPIO 17 on a Raspberry Pi 3 Model B. It exposes two write-only sysfs attributes so user space can turn the LED on or off and configure blinking.

## Project files

| File | Purpose |
|---|---|
| `led_driver.c` | Kernel module: obtains the GPIO, controls the LED, schedules blinking, and creates sysfs controls. |
| `bcm2710-rpi-3-b-fixed.dts` | Device Tree source containing the `custom,gpio-led` device node and GPIO 17 connection. |
| `Makefile` | Builds the driver as an external kernel module. |

## How it works

1. The Device Tree node declares `compatible = "custom,gpio-led"` and assigns GPIO 17 through the `gpios` property.
2. The platform driver matches that compatible string. When the device is found, the kernel calls `gpio_led_probe()`.
3. The probe function allocates driver state, requests the GPIO as an output initially set low, initializes mutexes and delayed work, and creates the sysfs attribute group.
4. Writing to the sysfs attributes controls the LED:
   - `toggle`: write `1` to enable the LED or `0` to disable it.
   - `interval`: set the blink interval in seconds. A value of `0` disables blinking; while enabled, the LED remains on.
5. The delayed-work callback flips the LED state and schedules itself again after the configured interval.
6. When the device is removed, `gpio_led_remove()` removes the sysfs files, cancels pending work, turns the LED off, and destroys the mutexes.

## Sysfs controls

These commands are run inside the `/sys/devices/platform/led_driver` directory.

To turn on the LED:
```sh
echo 1 > toggle
```
Turn off the LED:
```sh
echo 0 > toggle
```
To set the blinking interval:
```sh
echo 1 > interval
```

## Build

The Makefile builds the module against the kernel source/build tree specified by `KDIR`, using `ARCH=arm64` and the `aarch64-unknown-linux-musl-` cross-compiler prefix:

```sh
make
```

Update `KDIR` and `CROSS_COMPILE` in the Makefile to match your kernel tree and toolchain. A successful build produces `led_driver.ko`. The Makefile builds the kernel module only, the Device Tree source must be compiled separately.
