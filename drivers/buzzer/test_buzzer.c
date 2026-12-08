/* 금고 시스템에서 사용할 3가지 핵심 부저 시나리오(단발 클릭음, 성공음, 3회실패 비상사이렌 점검 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

/* ioctl 프로토콜 정의 (common_vault.h 표준과 일치) */
#define BUZZER_MAGIC 'b'
#define BUZZER_SET_PATTERN _IOW(BUZZER_MAGIC, 1, int)
#define BUZZER_STOP        _IO(BUZZER_MAGIC, 2)

int main(void)
{
    int fd;
    int pattern_ms;

    /* 1. 부저 디바이스 노드 오픈 (Execution Context: Process Context) */
    fd = open("/dev/buzzer_dev", O_RDWR);
    if (fd < 0) {
        perror("[ERROR] Failed to open /dev/buzzer_dev");
        printf("HINT: Check if driver is loaded ('sudo insmod buzzer_hrtimer_driver.ko')\n");
        printf("HINT: Check device node ('sudo mknod /dev/buzzer_dev c <major_num> 0')\n");
        return 1;
    }

    printf("===========================================\n");
    printf("   TMB12A05 Buzzer Driver Hardware Test    \n");
    printf("===========================================\n\n");

    /* -------------------------------------------------------------
     * 시나리오 1: 로터리 인코더 버튼/회전 입력 시 단발 클릭음 (50ms)
     * ------------------------------------------------------------- */
    printf("[Test 1] Rotary Encoder Click Sound (50ms pulse)...\n");
    pattern_ms = 50; 
    if (ioctl(fd, BUZZER_SET_PATTERN, &pattern_ms) < 0) {
        perror("[ERROR] ioctl BUZZER_SET_PATTERN failed");
        close(fd);
        return 1;
    }
    usleep(100000); // 100ms 후 부저 타이머 정지 (단발 50ms 출력 완료)
    ioctl(fd, BUZZER_STOP, NULL);
    printf("-> Click sound test complete.\n\n");

    sleep(1);

    /* -------------------------------------------------------------
     * 시나리오 2: 비밀번호 맞았을 때 성공 음 (삐-빅 패턴)
     * ------------------------------------------------------------- */
    printf("[Test 2] Password Success Melodic Sound...\n");
    
    // 첫 번째 '삐' (100ms)
    pattern_ms = 100;
    ioctl(fd, BUZZER_SET_PATTERN, &pattern_ms);
    usleep(120000);
    ioctl(fd, BUZZER_STOP, NULL);
    
    usleep(80000); // 80ms 쉼
    
    // 두 번째 '빅' (150ms)
    pattern_ms = 150;
    ioctl(fd, BUZZER_SET_PATTERN, &pattern_ms);
    usleep(180000);
    ioctl(fd, BUZZER_STOP, NULL);
    printf("-> Success sound test complete.\n\n");

    sleep(1);

    /* -------------------------------------------------------------
     * 시나리오 3: 3회 비밀번호 오류 시 비상 사이렌 (200ms 간격 토글)
     * ------------------------------------------------------------- */
    printf("[Test 3] 3-Fail Emergency Siren (200ms toggle for 3 seconds)...\n");
    pattern_ms = 200; // 200ms마다 On/Off 반전 (비상 경보 패턴)
    ioctl(fd, BUZZER_SET_PATTERN, &pattern_ms);
    
    /* 부저가 비동기 hrtimer로 울리는 동안 유저 프로세스는 멈추지 않고 3초간 대기 */
    sleep(3);

    printf("-> Stopping Emergency Siren...\n");
    ioctl(fd, BUZZER_STOP, NULL);
    printf("-> Alarm Siren test complete.\n\n");

    /* 4. 디바이스 닫기 */
    close(fd);
    printf("===========================================\n");
    printf(" All Buzzer Tests Completed Successfully!  \n");
    printf("===========================================\n");

    return 0;
}