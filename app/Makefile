# 통합 스마트 금고 메인 애플리케이션용 Makefile (SQLite 정적 내장 빌드)
CROSS_COMPILE ?= aarch64-linux-gnu-

CC := $(CROSS_COMPILE)gcc
CFLAGS = -Wall -I. -I../include -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION
LDFLAGS = -static

TARGET = main_app
OBJS = main_app.o sqlite3.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $(TARGET) $(OBJS)

main_app.o: main_app.c sqlite3.h ../include/common_safe.h
	$(CC) $(CFLAGS) -o $@ -c $<

sqlite3.o: sqlite3.c sqlite3.h
	$(CC) -O2 -I. -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -o $@ -c $<

clean:
	rm -f $(OBJS) $(TARGET)