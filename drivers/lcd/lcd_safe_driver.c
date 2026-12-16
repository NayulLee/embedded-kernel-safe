#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/version.h>

#include "lcd_ioctl.h"

#define DEVICE_NAME "safe_lcd"
#define GPIO_BASE_ADDR 0xFE200000

#define PIN_RS 23
#define PIN_E  24
#define PIN_D4 25
#define PIN_D5 5
#define PIN_D6 6
#define PIN_D7 12

#define LCD_COLS 16
#define LCD_SIZE 32

static int major;
static struct class *cls;
static DEFINE_MUTEX(lcd_mutex);

static volatile uint32_t *gpfsel0;
static volatile uint32_t *gpfsel1;
static volatile uint32_t *gpfsel2;
static volatile uint32_t *gpset0;
static volatile uint32_t *gpclr0;

static const u8 icons[3][8] = {
    { 0x0E, 0x11, 0x11, 0x1F, 0x1B, 0x1B, 0x1F, 0x00 },
    { 0x0E, 0x10, 0x10, 0x1F, 0x1B, 0x1B, 0x1F, 0x00 },
    { 0x00, 0x00, 0x0E, 0x1F, 0x1F, 0x0E, 0x00, 0x00 },
};

static inline void __write_1bit(uint8_t b, int gpio_pin)
{
    if (b & 0x1)
        *gpset0 = 1 << gpio_pin;
    else
        *gpclr0 = 1 << gpio_pin;
}

static void __write_low_4bits(uint8_t d)
{
    __write_1bit(1, PIN_E);
    udelay(1);

    d = 0x0F & d;
    __write_1bit(d, PIN_D4);
    __write_1bit(d >> 1, PIN_D5);
    __write_1bit(d >> 2, PIN_D6);
    __write_1bit(d >> 3, PIN_D7);
    udelay(1);

    __write_1bit(0, PIN_E);
    udelay(100);
}

static void send_cmd(uint8_t cmd)
{
    __write_1bit(0, PIN_RS);
    __write_low_4bits(cmd >> 4);
    __write_low_4bits(cmd);
}

static void send_data(uint8_t data)
{
    __write_1bit(1, PIN_RS);
    __write_low_4bits(data >> 4);
    __write_low_4bits(data);
}

static void load_icons(void)
{
    int i, row;

    for (i = 0; i < 3; i++) {
        send_cmd(0x40 | ((i + 1) << 3));
        for (row = 0; row < 8; row++)
            send_data(icons[i][row]);
    }
    send_cmd(0x80);
}

static void build_frame(const u8 *in, size_t n, u8 *frame)
{
    size_t i;
    int pos = 0;

    memset(frame, ' ', LCD_SIZE);

    for (i = 0; i < n && pos < LCD_SIZE; i++) {
        if (in[i] == '\n') {
            if (pos <= LCD_COLS)
                pos = LCD_COLS;
            else
                break;
            continue;
        }
        frame[pos++] = in[i];
    }
}

static void draw_frame(const u8 *frame)
{
    int i;

    send_cmd(0x80);
    msleep(1);
    for (i = 0; i < LCD_COLS; i++)
        send_data(frame[i]);

    send_cmd(0xC0);
    msleep(1);
    for (i = LCD_COLS; i < LCD_SIZE; i++)
        send_data(frame[i]);
}

static ssize_t lcd_write(struct file *filp, const char __user *ubuf,
                         size_t len, loff_t *off)
{
    u8 kbuf[64];
    u8 frame[LCD_SIZE];
    size_t n = min(len, sizeof(kbuf));

    if (copy_from_user(kbuf, ubuf, n))
        return -EFAULT;

    build_frame(kbuf, n, frame);

    if (mutex_lock_interruptible(&lcd_mutex))
        return -ERESTARTSYS;
    draw_frame(frame);
    mutex_unlock(&lcd_mutex);

    return len;
}

static long lcd_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    switch (cmd) {
    case LCD_CLEAR:
        if (mutex_lock_interruptible(&lcd_mutex))
            return -ERESTARTSYS;
        send_cmd(0x01);
        msleep(2);
        mutex_unlock(&lcd_mutex);
        return 0;
    default:
        return -ENOTTY;
    }
}

static struct file_operations lcd_fops = {
    .owner = THIS_MODULE,
    .write = lcd_write,
    .unlocked_ioctl = lcd_ioctl,
};

static void __lcd_init(void)
{
    msleep(50);

    send_cmd(0x33);
    msleep(5);
    send_cmd(0x32);
    msleep(5);

    send_cmd(0x28);
    send_cmd(0x0C);
    send_cmd(0x06);

    send_cmd(0x01);
    msleep(2);

    load_icons();
}

static void unmap_regs(void)
{
    if (gpfsel0)
        iounmap(gpfsel0);
    if (gpfsel1)
        iounmap(gpfsel1);
    if (gpfsel2)
        iounmap(gpfsel2);
    if (gpset0)
        iounmap(gpset0);
    if (gpclr0)
        iounmap(gpclr0);
}

static int __init lcd_init(void)
{
    int ret;
    struct device *dev;

    major = register_chrdev(0, DEVICE_NAME, &lcd_fops);
    if (major < 0) {
        pr_alert("Registering lcd device failed with %d\n", major);
        return major;
    }
    pr_info("I was assigned major number %d.\n", major);

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    cls = class_create(DEVICE_NAME);
#else
    cls = class_create(THIS_MODULE, DEVICE_NAME);
#endif
    if (IS_ERR(cls)) {
        ret = PTR_ERR(cls);
        goto err_chrdev;
    }

    dev = device_create(cls, NULL, MKDEV(major, 0), NULL, DEVICE_NAME);
    if (IS_ERR(dev)) {
        ret = PTR_ERR(dev);
        goto err_class;
    }
    pr_info("Device created on /dev/%s\n", DEVICE_NAME);

    gpfsel0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x00, 4);
    gpfsel1 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x04, 4);
    gpfsel2 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x08, 4);
    gpset0  = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x1C, 4);
    gpclr0  = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x28, 4);
    if (!gpfsel0 || !gpfsel1 || !gpfsel2 || !gpset0 || !gpclr0) {
        pr_err("ioremap failed\n");
        ret = -ENOMEM;
        goto err_unmap;
    }

    *gpfsel0 = (*gpfsel0 & ~(0x7 << 15)) | (0x1 << 15);
    *gpfsel0 = (*gpfsel0 & ~(0x7 << 18)) | (0x1 << 18);
    *gpfsel1 = (*gpfsel1 & ~(0x7 << 6))  | (0x1 << 6);
    *gpfsel2 = (*gpfsel2 & ~(0x7 << 9))  | (0x1 << 9);
    *gpfsel2 = (*gpfsel2 & ~(0x7 << 12)) | (0x1 << 12);
    *gpfsel2 = (*gpfsel2 & ~(0x7 << 15)) | (0x1 << 15);

    *gpclr0 = (1 << PIN_RS) | (1 << PIN_E) | (1 << PIN_D4) |
              (1 << PIN_D5) | (1 << PIN_D6) | (1 << PIN_D7);

    __lcd_init();

    return 0;

err_unmap:
    unmap_regs();
    device_destroy(cls, MKDEV(major, 0));
err_class:
    class_destroy(cls);
err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);
    return ret;
}

static void __exit lcd_exit(void)
{
    mutex_lock(&lcd_mutex);
    send_cmd(0x01);
    msleep(2);
    send_cmd(0x08);
    mutex_unlock(&lcd_mutex);

    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    unmap_regs();
}

module_init(lcd_init);
module_exit(lcd_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("LCD1602 (HD44780, 4-bit) driver for dial safe project");