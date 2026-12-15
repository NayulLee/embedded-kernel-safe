CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld

KDIR := /home/start/linux
PWD := $(CURDIR)

obj-m += rotary_irq_driver.o

all:
	make -C $(KDIR) M=$(PWD) modules

clean:
	make -C $(KDIR) M=$(PWD) clean
