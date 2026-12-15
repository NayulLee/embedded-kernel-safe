# 통합 스마트 금고 메인 애플리케이션용 Makefile
CROSS_COMPILE ?= aarch64-linux-gnu-

CC := $(CROSS_COMPILE)gcc
CFLAGS = -Wall -I../include
LDFLAGS = -static

TARGET = main_app
SRC = main_app.c
OBJ = $(SRC:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CC) $(LDFLAGS) -o $(TARGET) $(OBJ)

%.o: %.c ../include/common_safe.h
	$(CC) $(CFLAGS) -o $@ -c $<

clean:
	rm -f $(OBJ) $(TARGET)