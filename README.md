# Embedded Kernel Safe (Raspberry Pi 4B)

Raspberry Pi 4B(BCM2711, ARM64) 환경에서 리눅스 커널 캐릭터 디바이스 드라이버 3종(로터리 인코더, 16x2 캐릭터 LCD, 액티브 부저)을 직접 구현하고, 이를 유저 영역 애플리케이션과 연동하여 동작하는 임베디드 스마트 금고 시스템입니다.

---

## 1. 프로젝트 개요 및 주요 기능

- **커널 레벨 하드웨어 제어 (`ioremap`):** 외부 라이브러리에 의존하지 않고 BCM2711 GPIO 레지스터 물리 주소를 직접 매핑하여 핀 입출력 및 인터럽트를 제어합니다.
- **표준 디바이스 노드 자동 생성:** 세 드라이버 모두 `register_chrdev()`, `class_create()`, `device_create()`를 사용하여 모듈 적재(`insmod`) 시 `/dev/` 아래 장치 노드를 자동으로 생성합니다.
- **비동기 이벤트 처리 및 비블로킹 제어:**
  - 로터리 인코더: 인터럽트(IRQ) 및 `kfifo` 링 버퍼, `poll()`/`read()` 인터페이스를 통한 회전 및 버튼 입력 감지
  - 16x2 LCD: HD44780 4-bit 모드 제어, `write()` 기반 2줄 개행 처리 및 커스텀 아이콘(잠금/열림/마스킹 점) 출력
  - 액티브 부저: 커널 고해상도 타이머(`hrtimer`)와 `ioctl()`을 활용한 비동기 비프음 및 비상 사이렌 패턴 제어
- **3단계 다이얼 비밀번호 상태 머신:**
  - `00`~`99` 범위의 두 자리 숫자를 3단계(`12_34_56`)로 조합하는 금고 잠금/해제 및 비밀번호 재설정 기능
  - 결과 피드백 중심의 부저 알림(성공 3비프, 오류 2비프, 3회 연속 오류 시 5초간 비상 사이렌 및 10초 쿨다운 잠금)
- **SQLite 및 JSON/JSONL 기반 데이터 영속성 및 이력 관리:**
  - **상태 복원 (SQLite + JSON):** 설정된 3단계 비밀번호와 누적 실패 횟수를 JSON 형식으로 직렬화하여 SQLite 데이터베이스에 저장하며, 프로그램 재시작 또는 전원 재인가 시에도 마지막 금고 상태를 그대로 복원합니다.
  - **개폐 이력 저장 (JSONL):** 금고 잠금 설정, 잠금 해제, 비밀번호 오류 및 비상 경보 발생 등의 모든 이벤트를 타임스탬프와 함께 JSON Lines(`.jsonl`) 형식으로 누적 기록합니다.

---

## 2. 디렉터리 구조

```text
embedded-kernel-safe/
├── include/
│   ├── common_safe.h          # 통합 애플리케이션용 마스터 헤더 (디바이스 경로 및 공통 상수)
│   ├── rotary_event.h         # 로터리 인코더 이벤트 구조체 및 액션 열거형
│   ├── lcd_ioctl.h            # LCD 제어 ioctl 명령어 및 커스텀 아이콘 매크로
│   └── buzzer_ioctl.h         # 부저 제어 ioctl 명령어 및 주기 상수
├── drivers/
│   ├── rotary/
│   │   ├── rotary_irq_driver.c
│   │   └── Makefile
│   ├── lcd/
│   │   ├── lcd_safe_driver.c
│   │   └── Makefile
│   └── buzzer/
│       ├── buzzer_hrtimer_driver.c
│       └── Makefile
├── tests/
│   ├── rotary/                # 로터리 인코더 단독 테스트 앱 및 Makefile
│   ├── lcd/                   # 16x2 LCD 단독 테스트 앱 및 Makefile
│   └── buzzer/                # 액티브 부저 단독 테스트 앱 및 Makefile
├── app/
│   ├── main_app.c             # 3종 드라이버 통합 메인 애플리케이션 및 상태 머신
│   └── Makefile
└── README.md
```

---

## 3. 하드웨어 핀 배치 (BCM GPIO 기준)

| 장치 | 디바이스 노드 | 인터페이스 | BCM GPIO 핀 | 비고 |
| :--- | :--- | :--- | :--- | :--- |
| **Rotary Encoder** | `/dev/rotary_encoder` | `poll()`, `read()` | CLK: `17`, DT: `27`, SW: `22` | 양방향 에지 인터럽트 및 디바운싱 워크큐 적용 |
| **16x2 Character LCD** | `/dev/safe_lcd` | `write()`, `ioctl()` | RS: `23`, E: `24`, D4: `25`, D5: `5`, D6: `6`, D7: `12` | HD44780 4-bit 모드, 커스텀 문자 3종 내장 |
| **Active Buzzer** | `/dev/buzzer_dev` | `ioctl()` | Signal: `18` | `hrtimer` 기반 비동기 GPIO 토글 제어 |

---

## 4. 시스템 동작 시나리오

1. **초기 비밀번호 설정 (`STATE_SETUP`)**
   - 저장된 비밀번호 데이터가 없거나 잠금 해제 상태에서 비밀번호 변경을 선택할 경우 진입합니다.
   - 다이얼 회전으로 `00`~`99` 숫자를 선택하고 클릭하여 3단계(`PW: [00]_ __`)를 순차적으로 확정합니다.
   - 설정 완료 시 성공음(3비프)이 울리고 SQLite DB(JSON)에 상태가 저장된 후 잠금 상태로 전환됩니다.
2. **잠금 대기 및 비밀번호 입력 (`STATE_LOCKED`)**
   - LCD 첫째 줄에 잠금 아이콘과 누적 오류 횟수(`\x01 LOCKED (0/3)`)를 표시합니다.
   - 비밀번호 일치 시 성공음(3비프)과 함께 오류 횟수를 초기화하고 잠금을 해제하며, 불일치 시 경고음(2비프) 출력 후 실패 횟수를 DB에 갱신합니다.
3. **잠금 해제 및 메뉴 선택 (`STATE_UNLOCKED`)**
   - LCD에 열림 아이콘(`\x02 SAFE UNLOCKED`)을 표시합니다.
   - 시계 방향 회전(`ROTARY_CW`) 시 즉시 잠금 상태로 복귀하며, 반시계 방향 회전(`ROTARY_CCW`) 시 새 비밀번호 설정 모드로 이동합니다.
4. **3회 연속 오류 비상 경보 (`STATE_ALARM`)**
   - 누적 오류가 3회에 도달하면 비상 사이렌(`200ms` 토글)을 5초간 울린 뒤 정지하며, 총 10초간 입력 차단 카운트다운(`WAIT 10 SEC...`)을 진행한 후 잠금 상태로 복귀합니다.

---

## 5. 빌드 및 실행 방법

### 5.1 크로스 컴파일 (Ubuntu VM 환경)

각 디렉터리의 `Makefile`은 `ARCH=arm64`, `CROSS_COMPILE=aarch64-linux-gnu-` 환경으로 구성되어 있습니다.

```bash
# 1. 커널 디바이스 드라이버 3종 빌드
make -C drivers/rotary
make -C drivers/lcd
make -C drivers/buzzer

# 2. 통합 메인 애플리케이션 빌드
make -C app
```

### 5.2 타겟 보드 실행 (Raspberry Pi 4B)

빌드된 커널 모듈(`.ko`)과 실행 파일(`main_app`)을 라즈베리파이로 전송한 뒤 아래 순서대로 실행합니다.

```bash
# 1. 커널 모듈 적재 (/dev/rotary_encoder, /dev/safe_lcd, /dev/buzzer_dev 자동 생성)
sudo insmod rotary_irq_driver.ko
sudo insmod lcd_safe_driver.ko
sudo insmod buzzer_hrtimer_driver.ko

# 2. 디바이스 노드 생성 확인
ls -l /dev/rotary_encoder /dev/safe_lcd /dev/buzzer_dev

# 3. 통합 메인 프로그램 실행
sudo ./main_app

# 4. 종료 후 커널 모듈 해제
sudo rmmod buzzer_hrtimer_driver
sudo rmmod lcd_safe_driver
sudo rmmod rotary_irq_driver
```