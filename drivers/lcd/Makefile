# 커널 디바이스 드라이버용 Makefile
ARCH ?= arm64
CROSS_COMPILE ?= aarch64-linux-gnu-

CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld

# 본인의 우분투 VM 리눅스 커널 소스 경로로 맞추기
KDIR ?= /home/ubuntu/linux
PWD := $(CURDIR)

# 공통 헤더 폴더(include/) 참조 경로
ccflags-y += -I$(PWD)/../../include

# 드라이버 소스 파일명(buzzer_hrtimer_driver.c)과 동일한 .o 파일명
obj-m += lcd_safe_driver.o

all:
	make ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) -C $(KDIR) M=$(PWD) modules

clean:
	make ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) -C $(KDIR) M=$(PWD) clean