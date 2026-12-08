CC := $(CROSS_COMPILE)gcc

.PHONY: all clean
all: test_rotary

test_rotary: test_rotary.c ../rotary_event.h
	$(CC) -Wall -Wextra -O2 -I.. -o $@ $<

clean:
	rm -f test_rotary
