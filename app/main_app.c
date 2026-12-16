#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "storage.h"
#include "common_safe.h" /* 3개 드라이버의 경로, ioctl 명령어, 상수를 한 번에 포함 */

#ifndef PASSWORD_STEPS
#define PASSWORD_STEPS 3 /* 비밀번호는 두 자리 숫자(00~99) 3단계 조합 */
#endif

/* 스마트 금고의 4가지 동작 상태 정의 */
enum safe_state {
    STATE_SETUP = 0, /* 1. 초기 비밀번호 설정 상태 */
    STATE_LOCKED,    /* 2. 잠금 대기 및 비밀번호 입력 상태 */
    STATE_UNLOCKED,  /* 3. 잠금 해제 상태 (재잠금 / 비번 변경 선택) */
    STATE_ALARM      /* 4. 3회 오류 시 비상 사이렌 및 10초 입력 차단 상태 */
};

/* Ctrl+C(SIGINT) 또는 종료 시그널 수신 시 안전하게 루프를 빠져나오기 위한 플래그 */
static volatile sig_atomic_t running = 1;

static void signal_handler(int signo)
{
    (void)signo;
    running = 0;
}

/* =========================================================================
 * 1. LCD 출력 헬퍼 함수
 * ========================================================================= */

/*
 * 16x2 LCD에 두 줄 문자열을 출력하는 함수
 * - 0.1초마다 루프가 돌 때 같은 내용을 반복 write()하면 화면이 깜빡일 수 있으므로,
 *   직전에 출력한 문자열(prev_buf)과 다를 때만 커널 드라이버에 write()를 호출합니다.
 */
static void lcd_print(int lcd_fd, const char *line1, const char *line2)
{
    static char prev_buf[LCD_BUF_SIZE] = {0};
    char buf[LCD_BUF_SIZE];

    snprintf(buf, sizeof(buf), "%.16s\n%.16s", line1, line2);
    if (strcmp(prev_buf, buf) == 0)
        return;

    if (write(lcd_fd, buf, strlen(buf)) < 0) {
        perror("[ERROR] LCD write failed");
        return;
    }
    strcpy(prev_buf, buf);
}

/*
 * 현재 입력 단계(step: 0, 1, 2)에 맞춰 2번째 줄 비밀번호 문자열을 만드는 함수
 * - 이미 입력 완료된 앞 단계는 마스킹 아이콘(LCD_CH_DOT, '\x03') 2개로 가립니다.
 * - 예) 1단계: "PW: [12]_ __", 2단계: "PW: \x03\x03_[34]_", 3단계: "PW: \x03\x03_\x03\x03_[56]"
 */
static void make_pw_line(int step, const int input_pw[], char *line2, size_t size)
{
    if (step == 0) {
        snprintf(line2, size, "PW: [%02d]_ __", input_pw[0]);
    } else if (step == 1) {
        snprintf(line2, size, "PW: %c%c_[%02d]_",
                 LCD_CH_DOT, LCD_CH_DOT, input_pw[1]);
    } else {
        snprintf(line2, size, "PW: %c%c_%c%c_[%02d]",
                 LCD_CH_DOT, LCD_CH_DOT, LCD_CH_DOT, LCD_CH_DOT, input_pw[2]);
    }
}

/* =========================================================================
 * 2. 부저 사운드 헬퍼 함수 (단위 테스트 test_buzzer.c와 동일한 ioctl 제어)
 * ========================================================================= */

/* 비밀번호 설정 완료 및 잠금 해제 시 성공음: 짧은 3연속 비프음 (삐-삐-삐) */
static void play_success_sound(int buzzer_fd)
{
    int period = BUZZER_PERIOD_SUCCESS1_MS; /* 100ms 주기 */

    for (int i = 0; i < 3; i++) {
        ioctl(buzzer_fd, BUZZER_SET_PATTERN, &period);
        usleep(100000); /* 100ms 울림 */
        ioctl(buzzer_fd, BUZZER_STOP, 0);
        if (i < 2)
            usleep(70000); /* 70ms 쉼 */
    }
}

/* 비밀번호 1~2회 불일치 시 실패 경고음: 짧은 2연속 비프음 (삐-삣) */
static void play_fail_sound(int buzzer_fd)
{
    int period = BUZZER_PERIOD_SUCCESS2_MS; /* 150ms 주기 */

    ioctl(buzzer_fd, BUZZER_SET_PATTERN, &period);
    usleep(120000); /* 120ms 울림 */
    ioctl(buzzer_fd, BUZZER_STOP, 0);

    usleep(70000);  /* 70ms 쉼 */

    ioctl(buzzer_fd, BUZZER_SET_PATTERN, &period);
    usleep(120000); /* 120ms 울림 */
    ioctl(buzzer_fd, BUZZER_STOP, 0);
}

/* =========================================================================
 * 3. 메인 애플리케이션 (통합 상태 머신)
 * ========================================================================= */
int main(void)
{
    int result = EXIT_FAILURE;
    int configured = 0;
    int rotary_fd = -1;
    int lcd_fd = -1;
    int buzzer_fd = -1;

    /* 금고 상태 및 비밀번호 관리 변수 */
    enum safe_state state = STATE_SETUP;
    int saved_pw[PASSWORD_STEPS] = {0, 0, 0}; /* 저장된 정답 비밀번호 */
    int input_pw[PASSWORD_STEPS] = {0, 0, 0}; /* 사용자가 현재 입력 중인 비밀번호 */
    int step = 0;                             /* 현재 입력 단계 (0 -> 1 -> 2) */
    int fail_count = 0;                       /* 연속 비밀번호 오류 횟수 (최대 3) */

    /* 시간 기반 화면 전환용 변수 */
    int wrong_msg_ticks = 0;    /* 오입력 안내(1.5초 = 100ms * 15틱) 남은 카운터 */
    time_t alarm_start_time = 0;/* 3회 오류 비상 경보 시작 시각 (초 단위) */
    int siren_running = 0;      /* 비상 사이렌(5초간 울림) 현재 작동 여부 */

    char line1[LCD_LINE_LEN + 1];
    char line2[LCD_LINE_LEN + 1];
    struct sigaction sa;
    struct pollfd pfd;

    /* 1. 종료 시그널(Ctrl+C 등) 등록: poll()이 즉시 깨어나 정리 코드로 이동하도록 설정 */
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    /* 2. 3개의 커널 디바이스 노드 오픈 */
    rotary_fd = open(DEV_ROTARY_PATH, O_RDONLY | O_NONBLOCK);
    lcd_fd    = open(DEV_LCD_PATH, O_WRONLY);
    buzzer_fd = open(DEV_BUZZER_PATH, O_RDWR);

    if (rotary_fd < 0 || lcd_fd < 0 || buzzer_fd < 0) {
        perror("[ERROR] Failed to open device node(s)");
        goto cleanup;
    }

    /* 시작 전 부저 정지 및 LCD 화면 초기화 */
    ioctl(buzzer_fd, BUZZER_STOP, 0);
    ioctl(lcd_fd, LCD_CLEAR, 0);

    /* 저장된 비밀번호가 있으면 재부팅해도 잠금 상태로 시작한다. */
    configured = storage_open(saved_pw, &fail_count);
    if (configured < 0)
        goto storage_error;
    if (configured) {
        if (storage_log("SYSTEM_START", fail_count) < 0)
            goto storage_error;
        state = STATE_LOCKED;
        /* 차단 중 재시작하면 경보와 입력 차단을 처음부터 다시 적용한다. */
        if (fail_count >= MAX_FAIL_COUNT) {
            int period = BUZZER_PERIOD_ALARM_MS;
            alarm_start_time = time(NULL);
            siren_running = 1;
            ioctl(buzzer_fd, BUZZER_SET_PATTERN, &period);
            state = STATE_ALARM;
        }
    }

    /* poll() 감시 대상에 로터리 인코더 파일 디스크립터 등록 */
    pfd.fd = rotary_fd;
    pfd.events = POLLIN;

    /* 3. 메인 제어 루프 (100ms 고정 주기로 입력 감시 및 상태 갱신) */
    while (running) {
        pfd.revents = 0;
        /*
         * 로터리 회전/클릭이 발생하면 즉시 깨어나고,
         * 아무 입력이 없으면 100ms(0.1초)마다 깨어나 타이머와 화면을 갱신합니다.
         */
        int ret = poll(&pfd, 1, 100);
        if (ret < 0) {
            if (errno == EINTR)
                continue;
            perror("[ERROR] poll failed");
            goto cleanup;
        }

        /* -----------------------------------------------------------------
         * [단계 A] 로터리 인코더 이벤트 읽기 (큐에 쌓인 이벤트를 모두 처리)
         * ----------------------------------------------------------------- */
        int has_event = 0;
        int last_action = 0;

        if (ret > 0 && (pfd.revents & POLLIN)) {
            struct rotary_event ev;
            while (read(rotary_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                /*
                 * 비상 경보(STATE_ALARM) 중이거나 오입력 안내(wrong_msg_ticks > 0) 중에는
                 * 다이얼을 돌려도 무시하되, 커널 버퍼에서 읽어서 비워주어야
                 * 나중에 정상 상태로 돌아왔을 때 밀린 입력이 한꺼번에 처리되지 않습니다.
                 */
                if (state == STATE_ALARM || wrong_msg_ticks > 0)
                    continue;

                has_event = 1;
                last_action = ev.action;

                /* 숫자 조절(회전)과 단계 확정(클릭)은 SETUP과 LOCKED 상태에서 공통 동작 (무음) */
                if (state == STATE_SETUP || state == STATE_LOCKED) {
                    if (ev.action == ROTARY_CW) {
                        input_pw[step] = (input_pw[step] + 1) % 100;
                    } else if (ev.action == ROTARY_CCW) {
                        input_pw[step] = (input_pw[step] == 0) ? 99 : (input_pw[step] - 1);
                    } else if (ev.action == ROTARY_CLICK) {
                        step++; /* 다음 자릿수 단계로 이동 (0 -> 1 -> 2 -> 3) */
                        if (step >= PASSWORD_STEPS)
                            break; /* 3단계 모두 확정되면 즉시 검증/저장으로 넘어감 */
                    }
                }
            }
        }

        /* -----------------------------------------------------------------
         * [단계 B] 현재 금고 상태(state)에 따른 동작 및 LCD 화면 갱신
         * ----------------------------------------------------------------- */
        switch (state) {
        /* [상태 1] 초기 비밀번호 설정 모드 */
        case STATE_SETUP:
            if (step >= PASSWORD_STEPS) {
                /* 3단계 비밀번호 모두 확정 -> 저장 후 잠금 상태로 전환 */
                if (storage_save(input_pw, 0) < 0 ||
                    storage_log(configured ? "PASSWORD_CHANGE" : "PASSWORD_SET", 0) < 0 ||
                    (configured && storage_log("LOCK", 0) < 0))
                    goto storage_error;
                configured = 1;
                memcpy(saved_pw, input_pw, sizeof(saved_pw));
                memset(input_pw, 0, sizeof(input_pw));
                step = 0;
                fail_count = 0;

                play_success_sound(buzzer_fd);
                state = STATE_LOCKED;
            } else {
                snprintf(line1, sizeof(line1), "SET NEW PASSWORD");
                make_pw_line(step, input_pw, line2, sizeof(line2));
                lcd_print(lcd_fd, line1, line2);
            }
            break;

        /* [상태 2] 잠금 대기 및 비밀번호 입력 모드 */
        case STATE_LOCKED:
            /* 1~2회 오입력 후 1.5초(15틱) 동안 경고 문구 표시 중일 때 */
            if (wrong_msg_ticks > 0) {
                if (ret == 0) /* 100ms 타임아웃이 지날 때마다 카운트 감소 */
                    wrong_msg_ticks--;

                snprintf(line1, sizeof(line1), "WRONG PASSWORD!");
                snprintf(line2, sizeof(line2), "TRY AGAIN (%d/%d)", fail_count, MAX_FAIL_COUNT);
                lcd_print(lcd_fd, line1, line2);
                break;
            }

            /* 3단계 입력이 모두 완료되었을 때 비밀번호 검증 */
            if (step >= PASSWORD_STEPS) {
                if (memcmp(input_pw, saved_pw, sizeof(saved_pw)) == 0) {
                    /* 비밀번호 일치 -> 잠금 해제 상태로 전환 */
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    fail_count = 0;

                    if (storage_save(saved_pw, 0) < 0 ||
                        storage_log("UNLOCK", 0) < 0)
                        goto storage_error;
                    play_success_sound(buzzer_fd);
                    state = STATE_UNLOCKED;
                } else {
                    /* 비밀번호 불일치 -> 오류 횟수 증가 */
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    fail_count++;
                    if (storage_save(saved_pw, fail_count) < 0 ||
                        storage_log("AUTH_FAIL", fail_count) < 0)
                        goto storage_error;

                    if (fail_count >= MAX_FAIL_COUNT) {
                        /* 3회 연속 오류 -> 비상 경보(STATE_ALARM) 진입 및 200ms 사이렌 시작 */
                        int alarm_period = BUZZER_PERIOD_ALARM_MS;
                        if (storage_log("ALARM", fail_count) < 0)
                            goto storage_error;
                        alarm_start_time = time(NULL);
                        siren_running = 1;
                        ioctl(buzzer_fd, BUZZER_SET_PATTERN, &alarm_period);
                        state = STATE_ALARM;
                    } else {
                        /* 1~2회 오류 -> 실패 경고음(삐-삣) 후 1.5초간 안내 문구 표시 */
                        play_fail_sound(buzzer_fd);
                        wrong_msg_ticks = 15; /* 100ms * 15 = 1.5초 */
                    }
                }
            } else {
                /* 평소 잠금 대기 화면 표시 */
                snprintf(line1, sizeof(line1), "%c LOCKED  (%d/%d)",
                         LCD_CH_LOCK, fail_count, MAX_FAIL_COUNT);
                make_pw_line(step, input_pw, line2, sizeof(line2));
                lcd_print(lcd_fd, line1, line2);
            }
            break;

        /* [상태 3] 잠금 해제 상태 */
        case STATE_UNLOCKED:
            snprintf(line1, sizeof(line1), "%c SAFE UNLOCKED", LCD_CH_UNLOCK);
            snprintf(line2, sizeof(line2), "CW:LOCK  CCW:PW");
            lcd_print(lcd_fd, line1, line2);

            if (has_event) {
                if (last_action == ROTARY_CW) {
                    /* 시계 방향 회전 -> 즉시 다시 잠금 */
                    if (storage_log("LOCK", 0) < 0)
                        goto storage_error;
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    state = STATE_LOCKED;
                } else if (last_action == ROTARY_CCW) {
                    /* 반시계 방향 회전 -> 새 비밀번호 설정 모드로 이동 */
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    state = STATE_SETUP;
                }
            }
            break;

        /* [상태 4] 3회 연속 오류 비상 경보 및 10초 입력 차단 상태 */
        case STATE_ALARM: {
            int elapsed = (int)(time(NULL) - alarm_start_time);

            /* 1) 5초 경과 시 비상 사이렌만 먼저 정지 (커널 hrtimer 종료) */
            if (siren_running && elapsed >= 5) {
                ioctl(buzzer_fd, BUZZER_STOP, 0);
                siren_running = 0;
            }

            /* 2) 총 10초 경과 시 오류 횟수 초기화 후 잠금 대기 상태로 자동 복귀 */
            if (elapsed >= 10) {
                if (storage_save(saved_pw, 0) < 0)
                    goto storage_error;
                fail_count = 0;
                memset(input_pw, 0, sizeof(input_pw));
                step = 0;
                state = STATE_LOCKED;
            } else {
                int remain = 10 - elapsed;
                snprintf(line1, sizeof(line1), "!! INTRUDER !!");
                snprintf(line2, sizeof(line2), "WAIT %02d SEC...", remain);
                lcd_print(lcd_fd, line1, line2);
            }
            break;
        }
        } /* end of switch (state) */
    }

    result = EXIT_SUCCESS;
    goto cleanup;

storage_error:
    perror("[ERROR] Safe storage");
    lcd_print(lcd_fd, "STORAGE ERROR", "SAFE LOCKED");

cleanup:
    storage_close();
    /* 프로그램 종료 시 하드웨어 안전 정리 (부저 정지 및 LCD 화면 지우기) */
    if (buzzer_fd >= 0) {
        ioctl(buzzer_fd, BUZZER_STOP, 0);
        close(buzzer_fd);
    }
    if (lcd_fd >= 0) {
        if (result == EXIT_SUCCESS)
            ioctl(lcd_fd, LCD_CLEAR, 0);
        close(lcd_fd);
    }
    if (rotary_fd >= 0) {
        close(rotary_fd);
    }

    return result;
}