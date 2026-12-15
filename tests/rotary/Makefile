CC := $(CROSS_COMPILE)gcc

.PHONY: all clean
all: test_rotary

test_rotary: test_rotary.c ../../include/rotary_event.h
	$(CC) -Wall -Wextra -O2 -o $@ $<

clean:
	rm -f test_rotary
