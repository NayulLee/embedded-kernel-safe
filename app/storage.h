#ifndef SAFE_STORAGE_H
#define SAFE_STORAGE_H

/* 처음 실행하면 0, 복원에 성공하면 1, 저장소 오류 시 -1 */
int storage_open(int password[], int *fail_count);
int storage_save(const int password[], int fail_count);
int storage_log(const char *event, int fail_count);
void storage_close(void);

#endif
