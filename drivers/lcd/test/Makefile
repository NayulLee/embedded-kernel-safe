CC := $(CROSS_COMPILE)gcc

CFLAGS =
LDFLAGS = -static

all: lcdtest

lcdtest: lcdtest.c lcd_ioctl.h
	$(CC) $(CFLAGS) -o lcdtest lcdtest.c $(LDFLAGS)

clean:
	rm -f lcdtest