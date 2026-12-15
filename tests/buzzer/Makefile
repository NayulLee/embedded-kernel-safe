# test_buzzer.c를 빌드하기 위한 Makefile
CROSS_COMPILE ?= aarch64-linux-gnu-

CC := $(CROSS_COMPILE)gcc
CFLAGS = -Wall
LDFLAGS = -static

all: test_buzzer

test_buzzer: test_buzzer.o
	$(CC) $(LDFLAGS) -o test_buzzer test_buzzer.o

test_buzzer.o: test_buzzer.c
	$(CC) $(CFLAGS) -o test_buzzer.o -c test_buzzer.c

clean:
	rm -f test_buzzer.o test_buzzer