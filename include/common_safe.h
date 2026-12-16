/* [master header] app/main_app.c는 이 파일 하나만 include한다. */

#ifndef COMMON_SAFE_H
#define COMMON_SAFE_H

/* 개별 인터페이스 헤더 통합 */
#include "buzzer_ioctl.h"
#include "rotary_event.h"
#include "lcd_ioctl.h"

/* 1. 디바이스 노드 경로 통일 (실제 드라이버 DEVICE_NAME과 일치) */
#define DEV_ROTARY_PATH    "/dev/rotary_encoder"
#define DEV_LCD_PATH       "/dev/safe_lcd"
#define DEV_BUZZER_PATH    "/dev/buzzer_dev"

/* 2. 금고 시스템 공통 상수 (00~99 두 자리 숫자 x 3단계 조합) */
#define PASSWORD_MAX_LEN   4    /* 기존 단위 테스트 하위 호환용 */
#define PASSWORD_STEPS     3
#define PASSWORD_DIGIT_MAX 100
#define MAX_FAIL_COUNT     3

/* 3. LCD 제어용 규약 (16x2 캐릭터 LCD 문자열 버퍼) */
#define LCD_LINE_LEN       16
#define LCD_BUF_SIZE       34  /* 16자 * 2줄 + 개행/널문자 */

/* 4. 전원 차단 악용 방어용 SQLite DB 파일 경로 */
#define SAFE_DB_PATH       "./safe_vault.db"

#endif /* COMMON_SAFE_H */