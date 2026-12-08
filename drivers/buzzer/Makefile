obj-m += buzzer_hrtimer_driver.o

KDIR := /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

all:
	make -C $(KDIR) M=$(PWD) modules
	gcc -o test_buzzer test_buzzer.c

clean:
	make -C $(KDIR) M=$(PWD) clean
	rm -f test_buzzer