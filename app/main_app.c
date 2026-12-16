#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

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
 * 0. SQLite DB 헬퍼 함수 (전원 차단 시 비밀번호 및 오류 횟수 유지)
 * ========================================================================= */

/*
 * DB 파일을 열고 safe_state 테이블을 생성한 뒤, 이전 저장 상태를 읽어오는 함수
 * - 반환값:
 *    1 : 기존에 설정된 비밀번호와 오류 횟수를 DB에서 성공적으로 복구함
 *    0 : 최초 실행이라 저장된 비밀번호가 없음 (STATE_SETUP 진입 필요)
 *   -1 : DB 열기 또는 SQL 실행 실패
 */
static int db_init_and_load(const char *db_path, sqlite3 **out_db,
                            int saved_pw[], int *out_fail_count)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *stmt = NULL;
    char *err_msg = NULL;
    int rc;
    int is_configured = 0;

    const char *create_sql =
        "CREATE TABLE IF NOT EXISTS safe_state ("
        "  id INTEGER PRIMARY KEY CHECK (id = 1),"
        "  is_configured INTEGER NOT NULL,"
        "  pw0 INTEGER NOT NULL,"
        "  pw1 INTEGER NOT NULL,"
        "  pw2 INTEGER NOT NULL,"
        "  fail_count INTEGER NOT NULL"
        ");";

    const char *select_sql =
        "SELECT is_configured, pw0, pw1, pw2, fail_count "
        "FROM safe_state WHERE id = 1;";

    /* 1. DB 파일 열기 (파일이 없으면 자동 생성) */
    rc = sqlite3_open(db_path, &db);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[ERROR] sqlite3_open failed: %s\n",
                db ? sqlite3_errmsg(db) : "out of memory");
        if (db)
            sqlite3_close(db);
        return -1;
    }

    /* 2. 상태 저장용 테이블이 없으면 생성 */
    rc = sqlite3_exec(db, create_sql, NULL, NULL, &err_msg);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[ERROR] CREATE TABLE failed: %s\n", err_msg);
        sqlite3_free(err_msg);
        sqlite3_close(db);
        return -1;
    }

    /* 3. 저장된 금고 상태(id = 1) 조회 */
    rc = sqlite3_prepare_v2(db, select_sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[ERROR] sqlite3_prepare_v2 failed: %s\n", sqlite3_errmsg(db));
        sqlite3_close(db);
        return -1;
    }

    if (sqlite3_step(stmt) == SQLITE_ROW) {
        is_configured   = sqlite3_column_int(stmt, 0);
        saved_pw[0]     = sqlite3_column_int(stmt, 1);
        saved_pw[1]     = sqlite3_column_int(stmt, 2);
        saved_pw[2]     = sqlite3_column_int(stmt, 3);
        *out_fail_count = sqlite3_column_int(stmt, 4);
    }

    sqlite3_finalize(stmt);
    *out_db = db;
    return (is_configured == 1) ? 1 : 0;
}

/*
 * 현재 비밀번호와 누적 오류 횟수를 DB에 즉시 덮어쓰기(저장)하는 함수
 * - 호출 즉시 디스크 파일에 기록되므로 직후 전원이 차단되어도 값이 보존됩니다.
 */
static void db_save_state(sqlite3 *db, int is_configured,
                          const int saved_pw[], int fail_count)
{
    char sql[256];
    char *err_msg = NULL;

    snprintf(sql, sizeof(sql),
             "INSERT OR REPLACE INTO safe_state "
             "(id, is_configured, pw0, pw1, pw2, fail_count) "
             "VALUES (1, %d, %d, %d, %d, %d);",
             is_configured, saved_pw[0], saved_pw[1], saved_pw[2], fail_count);

    if (sqlite3_exec(db, sql, NULL, NULL, &err_msg) != SQLITE_OK) {
        fprintf(stderr, "[ERROR] DB save failed: %s\n", err_msg);
        sqlite3_free(err_msg);
    }
}

/* =========================================================================
 * 1. LCD 출력 헬퍼 함수
 * ========================================================================= */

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
 * 2. 부저 사운드 헬퍼 함수
 * ========================================================================= */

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
    int rotary_fd = -1;
    int lcd_fd = -1;
    int buzzer_fd = -1;
    sqlite3 *db = NULL;

    /* 금고 상태 및 비밀번호 관리 변수 */
    enum safe_state state = STATE_SETUP;
    int saved_pw[PASSWORD_STEPS] = {0, 0, 0}; /* 저장된 정답 비밀번호 */
    int input_pw[PASSWORD_STEPS] = {0, 0, 0}; /* 사용자가 현재 입력 중인 비밀번호 */
    int step = 0;                             /* 현재 입력 단계 (0 -> 1 -> 2) */
    int fail_count = 0;                       /* 연속 비밀번호 오류 횟수 (최대 3) */

    /* 시간 기반 화면 전환용 변수 */
    int wrong_msg_ticks = 0;     /* 오입력 안내(1.5초 = 100ms * 15틱) 남은 카운터 */
    time_t alarm_start_time = 0; /* 3회 오류 비상 경보 시작 시각 (초 단위) */
    int siren_running = 0;       /* 비상 사이렌(5초간 울림) 현재 작동 여부 */

    char line1[LCD_LINE_LEN + 1];
    char line2[LCD_LINE_LEN + 1];
    struct sigaction sa;
    struct pollfd pfd;

    /* 1. 종료 시그널(Ctrl+C 등) 등록 */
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

    /* 3. SQLite DB에서 이전 비밀번호 및 오류 횟수 복구 (전원 차단 악용 방어) */
    int db_loaded = db_init_and_load(SAFE_DB_PATH, &db, saved_pw, &fail_count);
    if (db_loaded < 0) {
        goto cleanup;
    } else if (db_loaded == 1) {
        if (fail_count >= MAX_FAIL_COUNT) {
            /* 3회 오류 경보 중 강제 재부팅된 경우 -> 즉시 비상 경보 재개 */
            int alarm_period = BUZZER_PERIOD_ALARM_MS;
            alarm_start_time = time(NULL);
            siren_running = 1;
            ioctl(buzzer_fd, BUZZER_SET_PATTERN, &alarm_period);
            state = STATE_ALARM;
        } else {
            /* 기존 비밀번호 및 누적 오류 횟수(예: 2/3)를 유지한 채 잠금 상태 시작 */
            state = STATE_LOCKED;
        }
    } else {
        /* 최초 부팅인 경우 초기 비밀번호 설정 모드로 진입 */
        state = STATE_SETUP;
    }

    /* poll() 감시 대상에 로터리 인코더 파일 디스크립터 등록 */
    pfd.fd = rotary_fd;
    pfd.events = POLLIN;

    /* 4. 메인 제어 루프 (100ms 고정 주기로 입력 감시 및 상태 갱신) */
    while (running) {
        pfd.revents = 0;
        int ret = poll(&pfd, 1, 100);
        if (ret < 0) {
            if (errno == EINTR)
                continue;
            perror("[ERROR] poll failed");
            break;
        }

        /* -----------------------------------------------------------------
         * [단계 A] 로터리 인코더 이벤트 읽기
         * ----------------------------------------------------------------- */
        int has_event = 0;
        int last_action = 0;

        if (ret > 0 && (pfd.revents & POLLIN)) {
            struct rotary_event ev;
            while (read(rotary_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                if (state == STATE_ALARM || wrong_msg_ticks > 0)
                    continue;

                has_event = 1;
                last_action = ev.action;

                if (state == STATE_SETUP || state == STATE_LOCKED) {
                    if (ev.action == ROTARY_CW) {
                        input_pw[step] = (input_pw[step] + 1) % 100;
                    } else if (ev.action == ROTARY_CCW) {
                        input_pw[step] = (input_pw[step] == 0) ? 99 : (input_pw[step] - 1);
                    } else if (ev.action == ROTARY_CLICK) {
                        step++;
                        if (step >= PASSWORD_STEPS)
                            break;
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
                memcpy(saved_pw, input_pw, sizeof(saved_pw));
                memset(input_pw, 0, sizeof(input_pw));
                step = 0;
                fail_count = 0;

                /* 새 비밀번호를 DB에 영구 저장 */
                db_save_state(db, 1, saved_pw, fail_count);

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
            if (wrong_msg_ticks > 0) {
                if (ret == 0)
                    wrong_msg_ticks--;

                snprintf(line1, sizeof(line1), "WRONG PASSWORD!");
                snprintf(line2, sizeof(line2), "TRY AGAIN (%d/%d)", fail_count, MAX_FAIL_COUNT);
                lcd_print(lcd_fd, line1, line2);
                break;
            }

            if (step >= PASSWORD_STEPS) {
                if (memcmp(input_pw, saved_pw, sizeof(saved_pw)) == 0) {
                    /* 비밀번호 일치 -> 오류 횟수 0으로 초기화 후 DB 갱신 */
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    fail_count = 0;
                    db_save_state(db, 1, saved_pw, fail_count);

                    play_success_sound(buzzer_fd);
                    state = STATE_UNLOCKED;
                } else {
                    /* 비밀번호 불일치 -> 증가한 오류 횟수를 DB에 즉시 기록 */
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    fail_count++;
                    db_save_state(db, 1, saved_pw, fail_count);

                    if (fail_count >= MAX_FAIL_COUNT) {
                        int alarm_period = BUZZER_PERIOD_ALARM_MS;
                        alarm_start_time = time(NULL);
                        siren_running = 1;
                        ioctl(buzzer_fd, BUZZER_SET_PATTERN, &alarm_period);
                        state = STATE_ALARM;
                    } else {
                        play_fail_sound(buzzer_fd);
                        wrong_msg_ticks = 15;
                    }
                }
            } else {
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
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    state = STATE_LOCKED;
                } else if (last_action == ROTARY_CCW) {
                    memset(input_pw, 0, sizeof(input_pw));
                    step = 0;
                    state = STATE_SETUP;
                }
            }
            break;

        /* [상태 4] 3회 연속 오류 비상 경보 및 10초 입력 차단 상태 */
        case STATE_ALARM: {
            int elapsed = (int)(time(NULL) - alarm_start_time);

            if (siren_running && elapsed >= 5) {
                ioctl(buzzer_fd, BUZZER_STOP, 0);
                siren_running = 0;
            }

            if (elapsed >= 10) {
                /* 10초 패널티 완료 후에만 오류 횟수를 0으로 초기화하여 DB 저장 */
                fail_count = 0;
                db_save_state(db, 1, saved_pw, fail_count);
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

cleanup:
    if (db != NULL) {
        sqlite3_close(db);
    }
    if (buzzer_fd >= 0) {
        ioctl(buzzer_fd, BUZZER_STOP, 0);
        close(buzzer_fd);
    }
    if (lcd_fd >= 0) {
        ioctl(lcd_fd, LCD_CLEAR, 0);
        close(lcd_fd);
    }
    if (rotary_fd >= 0) {
        close(rotary_fd);
    }

    return 0;
}