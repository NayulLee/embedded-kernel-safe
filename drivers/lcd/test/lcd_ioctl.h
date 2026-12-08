#ifndef BUZZER_IOCTL_H
#define BUZZER_IOCTL_H

#include <linux/ioctl.h>

#define BUZZER_MAGIC 0xBE

#define BUZZER_CLICK   _IO(BUZZER_MAGIC, 0)
#define BUZZER_SUCCESS _IO(BUZZER_MAGIC, 1)
#define BUZZER_FAIL    _IO(BUZZER_MAGIC, 2)
#define BUZZER_ALARM   _IO(BUZZER_MAGIC, 3)
#define BUZZER_OFF     _IO(BUZZER_MAGIC, 4)

#endif