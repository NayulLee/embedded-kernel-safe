#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sqlite3.h>
#include "common_safe.h"

/* 두 자리 숫자 세 개. 첫 시연에는 기획서의 예시 조합을 사용한다. */
enum { GROUPS = 3 };
static const int password[GROUPS] = {12, 34, 56};
static int digits[GROUPS], selected, failures;
static bool opened;
static int lcd, buzzer;
static sqlite3 *db;
static volatile sig_atomic_t quitting;

/* 실측 전 임시값: 같은 방향으로 12개 간격이 모두 25ms 이하,
 * 최장 간격이 최단 간격의 1.2배 이내일 때 한 번 알린다. */
#define FAST_NS 25000000ULL
#define INTERVALS 12
#define RESET_NS 250000000ULL
static struct {
    uint64_t last, gaps[INTERVALS];
    int direction, count, index;
    bool reported;
} spin;

static bool suspicious(const struct rotary_event *event)
{
    uint64_t gap = event->timestamp_ns - spin.last;
    bool changed = spin.direction != event->action;

    if (changed || gap >= RESET_NS)
        spin.reported = false;
    spin.last = event->timestamp_ns;
    spin.direction = event->action;
    if (changed || !gap || gap > FAST_NS) {
        spin.count = spin.index = 0;
        return false;
    }
    if (spin.reported)
        return false;

    spin.gaps[spin.index] = gap;
    spin.index = (spin.index + 1) % INTERVALS;
    if (spin.count < INTERVALS)
        spin.count++;
    if (spin.count < INTERVALS)
        return false;

    uint64_t shortest = gap, longest = gap;
    for (int i = 0; i < INTERVALS; i++) {
        if (spin.gaps[i] < shortest)
            shortest = spin.gaps[i];
        if (spin.gaps[i] > longest)
            longest = spin.gaps[i];
    }
    spin.reported = longest * 10 <= shortest * 12;
    return spin.reported;
}

/* 사건과 그 직후의 실패 횟수를 한 행으로 커밋한다. 입력한 비밀번호는 저장하지 않는다. */
static void database_error(void)
{
    fprintf(stderr, "SQLite: %s\n", sqlite3_errmsg(db));
    exit(EXIT_FAILURE);
}

static void load_history(const char *path)
{
    sqlite3_stmt *stmt;
    if (sqlite3_open(path, &db) != SQLITE_OK)
        database_error();
    if (sqlite3_exec(db,
        "PRAGMA synchronous=FULL;"
        "CREATE TABLE IF NOT EXISTS history ("
        "id INTEGER PRIMARY KEY, time_utc TEXT DEFAULT CURRENT_TIMESTAMP,"
        "event TEXT NOT NULL, failures INTEGER NOT NULL CHECK(failures BETWEEN 0 AND 3));",
        NULL, NULL, NULL) != SQLITE_OK)
        database_error();
    if (sqlite3_prepare_v2(db, "SELECT failures FROM history ORDER BY id DESC LIMIT 1",
                           -1, &stmt, NULL) != SQLITE_OK)
        database_error();
    int result = sqlite3_step(stmt);
    if (result == SQLITE_ROW)
        failures = sqlite3_column_int(stmt, 0);
    else if (result != SQLITE_DONE)
        database_error();
    sqlite3_finalize(stmt);
}

static void record(const char *name)
{
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, "INSERT INTO history(event, failures) VALUES (?, ?)",
                           -1, &stmt, NULL) != SQLITE_OK ||
        sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 2, failures) != SQLITE_OK ||
        sqlite3_step(stmt) != SQLITE_DONE)
        database_error();
    sqlite3_finalize(stmt);
    printf("%s  failures=%d\n", name, failures);
    fflush(stdout);
}

static void fail(const char *where)
{
    perror(where);
    exit(EXIT_FAILURE);
}

/* LCD 드라이버는 한 번 쓸 때 두 줄을 모두 갱신한다. */
static void display(void)
{
    char screen[LCD_BUF_SIZE];
    if (opened) {
        snprintf(screen, sizeof(screen), "%c OPEN\nClick to lock", LCD_CH_UNLOCK);
    } else {
        char code[] = "-- -- --";
        for (int i = 0; i <= selected; i++) {
            code[3*i] = '0' + digits[i] / 10;
            code[3*i+1] = '0' + digits[i] % 10;
        }
        code[2] = code[5] = '-';
        /* 1602의 채운 블록과 빈 칸을 사용한다. */
        char marks[] = "[ ][ ][ ]";
        for (int i = 0; i < failures; i++)
            marks[3*i+1] = (char)0xff;
        snprintf(screen, sizeof(screen), "%c %s %d/3\nFAIL %s",
                 LCD_CH_LOCK, code, selected + 1, marks);
    }
    size_t len = strlen(screen);
    if (write(lcd, screen, len) != (ssize_t)len)
        fail("LCD write");
}

static int64_t now_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) < 0)
        fail("clock_gettime");
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void silence(void)
{
    int zero = 0;
    if (ioctl(buzzer, BUZZER_SET_PATTERN, &zero) < 0)
        perror("buzzer off");
}

/* 첫 타이머 만료 때 소리가 시작된다. 주기 8개는 켜짐 4회와 꺼짐 4회다.
 * 주기 0으로 끈 뒤에는 남은 타이머가 끝날 시간을 두고 다음 소리를 시작한다. */
static unsigned alarms, successes;
static int64_t deadline;
static int period;

static int sound_timeout(void)
{
    int64_t now = now_ms();
    if (deadline > now)
        return (int)(deadline - now);
    if (period) {
        silence();
        deadline = now + period + 10;
        period = 0;
    } else if (alarms || successes) {
        bool alarm = alarms > 0;
        if (alarm)
            alarms--;
        else
            successes--;
        period = alarm ? BUZZER_PERIOD_ALARM_MS : BUZZER_PERIOD_SUCCESS1_MS;
        if (ioctl(buzzer, BUZZER_SET_PATTERN, &period) < 0)
            fail("buzzer pattern");
        deadline = now + period * (alarm ? 8 : 4);
    } else {
        return -1;
    }
    return (int)(deadline - now);
}

static void handle_event(const struct rotary_event *event)
{
    if (event->action == ROTARY_CLICK) {
        memset(&spin, 0, sizeof(spin));
        if (opened) {
            opened = false;
            record("LOCK");
            return;
        }
        if (++selected < GROUPS)
            return;

        selected = 0;
        if (memcmp(digits, password, sizeof(digits)) == 0) {
            failures = 0;
            opened = true;
            record("OPEN");
            successes++;
        } else {
            if (failures < MAX_FAIL_COUNT)
                failures++;
            record("FAIL");
            if (failures == MAX_FAIL_COUNT)
                alarms++;
        }
        memset(digits, 0, sizeof(digits));
    } else if (!opened && (event->action == ROTARY_CW || event->action == ROTARY_CCW)) {
        digits[selected] = (digits[selected] + event->action + 100) % 100;
        if (suspicious(event)) {
            record("ROTATION");
            alarms++;
        }
    }
}

static void stop_app(int sig)
{
    (void)sig;
    quitting = 1;
}

int main(int argc, char **argv)
{
    load_history(argc > 1 ? argv[1] : "vault.db");
    struct pollfd input = { .fd = open(DEV_ROTARY_PATH, O_RDONLY | O_NONBLOCK),
                            .events = POLLIN };
    if (input.fd < 0)
        fail(DEV_ROTARY_PATH);
    lcd = open(DEV_LCD_PATH, O_WRONLY);
    if (lcd < 0)
        fail(DEV_LCD_PATH);
    buzzer = open(DEV_BUZZER_PATH, O_RDWR);
    if (buzzer < 0)
        fail(DEV_BUZZER_PATH);
    atexit(silence);
    signal(SIGINT, stop_app);
    signal(SIGTERM, stop_app);
    silence();
    display();

    while (!quitting) {
        int timeout = sound_timeout();
        if (timeout < 0 || timeout > 200)
            timeout = 200;
        int ready = poll(&input, 1, timeout);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0)
            fail("poll");
        if (!ready)
            continue;
        if (!(input.revents & POLLIN)) {
            fprintf(stderr, "Rotary disconnected\n");
            return EXIT_FAILURE;
        }

        /* 빠른 회전 중에도 입력은 순서대로 처리하고 화면 쓰기만 묶는다. */
        for (int i = 0; i < 32; i++) {
            struct rotary_event event;
            ssize_t n = read(input.fd, &event, sizeof(event));
            if (n < 0 && (errno == EAGAIN || errno == EINTR))
                break;
            if (n != sizeof(event))
                fail("rotary read");
            handle_event(&event);
            if (event.action == ROTARY_CLICK)
                break;
        }
        display();
    }
    sqlite3_close(db);
    close(input.fd);
    close(lcd);
    return 0;
}
