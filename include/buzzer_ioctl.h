#ifndef BUZZER_IOCTL_H
#define BUZZER_IOCTL_H

#include <linux/ioctl.h>

/* 디바이스 드라이버 이름 및 노드 경로 */
#define BUZZER_DEVICE_NAME        "buzzer_dev"
#define BUZZER_DEV_PATH           "/dev/buzzer_dev"

/* ioctl 매직 넘버 및 커맨드 정의 */
#define BUZZER_MAGIC              'b'
#define BUZZER_SET_PATTERN        _IOW(BUZZER_MAGIC, 1, int)
#define BUZZER_STOP               _IO(BUZZER_MAGIC, 2)

/* 금고 시스템 표준 부저 주기(ms) */
#define BUZZER_PERIOD_CLICK_MS    50
#define BUZZER_PERIOD_SUCCESS1_MS 100
#define BUZZER_PERIOD_SUCCESS2_MS 150
#define BUZZER_PERIOD_ALARM_MS    200

#endif /* BUZZER_IOCTL_H */