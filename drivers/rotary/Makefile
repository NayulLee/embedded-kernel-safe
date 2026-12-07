ifneq ($(KERNELRELEASE),)
obj-m += rotary_irq_driver.o
else
KDIR ?= /home/start/linux
.PHONY: all clean
all:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" modules
clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean
endif
