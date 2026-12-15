#ifndef LCD_IOCTL_H
#define LCD_IOCTL_H

#include <linux/ioctl.h>

#define LCD_MAGIC 0xBD

#define LCD_CLEAR _IO(LCD_MAGIC, 0)

#define LCD_CH_LOCK   '\x01'
#define LCD_CH_UNLOCK '\x02'
#define LCD_CH_DOT    '\x03'

#endif