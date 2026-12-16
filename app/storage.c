#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common_safe.h"
#include "storage.h"

#ifndef SAFE_DIR
#define SAFE_DIR "/home/pi/safe_data"
#endif
#define STATE_FILE "state.json"
#define TEMP_FILE "state.json.tmp"
#define HISTORY_FILE "history.jsonl"

static int dir_fd = -1;

/* 숫자 3개는 앞자리 0을 보존하도록 문자열로 저장한다. */
#define STATE_FORMAT "{\"password\":\"%02d-%02d-%02d\",\"fail_count\":%d}\n"

/* 앱에서 생성한 형식만 허용한다. 손상된 파일을 초기 설정으로 처리하지 않는다. */
static int parse_state(const char *buf, int pw[], int *count)
{
    char check[80];
    int a, b, c, n;

    if (sscanf(buf, "{\"password\":\"%2d-%2d-%2d\",\"fail_count\":%1d}",
               &a, &b, &c, &n) != 4 ||
        a < 0 || b < 0 || c < 0 || n < 0 || n > MAX_FAIL_COUNT)
        return -1;

    snprintf(check, sizeof(check), STATE_FORMAT, a, b, c, n);
    if (strcmp(check, buf) != 0)
        return -1;

    pw[0] = a;
    pw[1] = b;
    pw[2] = c;
    *count = n;
    return 0;
}

int storage_open(int password[], int *fail_count)
{
    struct stat st;
    char buf[80];
    int fd;
    ssize_t len;

    if (mkdir(SAFE_DIR, 0700) < 0 && errno != EEXIST)
        return -1;

    dir_fd = open(SAFE_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dir_fd < 0 || fstat(dir_fd, &st) < 0)
        return -1;
    if (st.st_uid != geteuid() || (st.st_mode & 0077)) {
        errno = EACCES;
        return -1;
    }
    /* 두 앱이 동시에 같은 상태 파일을 갱신하지 못하게 한다. */
    if (flock(dir_fd, LOCK_EX | LOCK_NB) < 0)
        return -1;

    fd = openat(dir_fd, STATE_FILE, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno != ENOENT)
            return -1;
        /* 이력이나 임시 파일만 남아 있다면 복구가 필요하다. */
        if (fstatat(dir_fd, HISTORY_FILE, &st, AT_SYMLINK_NOFOLLOW) < 0 &&
            errno == ENOENT &&
            fstatat(dir_fd, TEMP_FILE, &st, AT_SYMLINK_NOFOLLOW) < 0 &&
            errno == ENOENT)
            return 0;
        errno = EINVAL;
        return -1;
    }

    len = read(fd, buf, sizeof(buf));
    close(fd);
    if (len < 0)
        return -1;
    if (len == sizeof(buf) || memchr(buf, '\0', len)) {
        errno = EINVAL;
        return -1;
    }
    buf[len] = '\0';
    if (parse_state(buf, password, fail_count) < 0) {
        errno = EINVAL;
        return -1;
    }
    return 1;
}

/* 파일 내용을 저장 장치에 반영한 후에만 다음 단계로 넘어간다. */
static int sync_close(int fd, int written)
{
    if (written < 0 || fsync(fd) < 0) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    return close(fd);
}

int storage_save(const int pw[], int count)
{
    int fd = openat(dir_fd, TEMP_FILE,
                    O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return -1;
    if (sync_close(fd, dprintf(fd, STATE_FORMAT, pw[0], pw[1], pw[2], count)) < 0)
        return -1;

    /* 같은 디렉터리 안에서 교체하여 저장 도중에도 이전 파일을 유지한다. */
    if (renameat(dir_fd, TEMP_FILE, dir_fd, STATE_FILE) < 0)
        return -1;
    return fsync(dir_fd);
}

int storage_log(const char *event, int count)
{
    char stamp[40];
    time_t now = time(NULL);
    struct tm local;
    int fd, written;

    if (!localtime_r(&now, &local) ||
        !strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S %z", &local))
        return -1;

    /* 한 줄에 한 사건만 기록한다. 입력값이나 비밀번호는 남기지 않는다. */
    fd = openat(dir_fd, HISTORY_FILE,
                O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
    if (fd < 0)
        return -1;
    written = dprintf(fd, "{\"time\":\"%s\",\"event\":\"%s\",\"fail_count\":%d}\n",
                      stamp, event, count);
    if (sync_close(fd, written) < 0)
        return -1;
    return fsync(dir_fd);
}

void storage_close(void)
{
    if (dir_fd >= 0)
        close(dir_fd);
    dir_fd = -1;
}
