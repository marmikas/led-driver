obj-m += led_driver.o

KDIR := /home/studentas/raspberry/sources/linux

ARCH := arm64
CROSS_COMPILE := aarch64-unknown-linux-musl-

PWD := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) \
		M=$(PWD) \
		ARCH=$(ARCH) \
		CROSS_COMPILE=$(CROSS_COMPILE) \
		modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
