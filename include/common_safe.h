/* [master header] app/main_app.c는 이 파일 하나만 include한다.*/

#ifndef COMMON_SAFE_H
#define COMMON_SAFE_H

/*  개별 인터페이스 헤더 통합 */
#include "buzzer_ioctl.h"
#include "rotary_event.h"
/* #include "lcd_ioctl.h"  <-- LCD 담당 팀원 헤더 확정 시 주석 해제 */

/* 1. 디바이스 노드 경로 통일 (팀원 간 하드코딩 방지) */
#define DEV_ROTARY_PATH  "/dev/safe_rotary"
#define DEV_LCD_PATH     "/dev/safe_lcd"
#define DEV_BUZZER_PATH  "/dev/safe_buzzer"

/* 2. 금고 시스템 공통 상수 */
#define PASSWORD_MAX_LEN 4
#define MAX_FAIL_COUNT   3

/* 3. LCD 제어용 규약 (ioctl 대신 write 문자열 사용 시) */
#define LCD_LINE_LEN     16
#define LCD_BUF_SIZE     33  /* 16자 * 2줄 + 개행/널문자 */

#endif /* COMMON_SAFE_H */