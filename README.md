# Embedded Kernel Safe (Raspberry Pi 4B)

Raspberry Pi 4B(BCM2711, ARM64) 환경에서 리눅스 커널 캐릭터 디바이스 드라이버 3종(로터리 인코더, 16x2 캐릭터 LCD, 액티브 부저)을 직접 구현하고, 이를 유저 영역 애플리케이션과 연동하여 동작하는 임베디드 스마트 금고 시스템입니다.

---

## 1. 프로젝트 개요 및 주요 기능

* **커널 레벨 GPIO 레지스터 직접 제어 (`ioremap`):**
  * 외부 유저 공간 라이브러리에 의존하지 않고 BCM2711 GPIO 물리 주소(`0xFE200000`)를 `ioremap()`으로 매핑하여 핀 입출력 방향(`GPFSEL`), 출력 셋/클리어(`GPSET0`, `GPCLR0`), 입력 레벨(`GPLEV0`), 풀업(`GPPUPPDN`) 레지스터를 직접 제어합니다.
* **표준 캐릭터 디바이스 노드 자동 생성:**
  * 세 드라이버 모두 `register_chrdev()`, `class_create()`, `device_create()`를 호출하여 모듈 적재(`insmod`) 시 `/dev/` 경로에 장치 노드를 자동으로 생성하며, 커널 6.4 이상과 이전 버전의 `class_create` 인자 차이를 전처리기(`#if LINUX_VERSION_CODE`)로 분기 처리했습니다.
* **장치별 맞춤형 리눅스 시스템 콜 인터페이스:**
  * **로터리 인코더:** 양방향 에지 인터럽트(IRQ), 쿼드러처 상태 전이 테이블, 20ms 지연 워크큐(`delayed_work`) 기반 버튼 디바운싱, `kfifo` 링 버퍼(256 슬롯)를 구현하고 `poll()` 및 `read()`(`O_NONBLOCK` 지원)로 이벤트를 전달합니다.
  * **16x2 캐릭터 LCD:** HD44780 4-bit 모드로 동작하며, `write()`로 최대 32바이트 문자열을 받아 개행 문자(`\n`) 처리 및 공백 패딩을 수행합니다. 또한 `ioctl(LCD_CLEAR)`과 CGRAM 커스텀 아이콘 3종(잠금, 열림, 마스킹 점)을 지원합니다.
  * **액티브 부저:** 커널 고해상도 타이머(`hrtimer`)와 스핀락(`spin_lock_irqsave`)을 이용해 하드웨어 인터럽트 컨텍스트에서 GPIO 18번 핀을 주기적으로 토글하며, `ioctl(BUZZER_SET_PATTERN, BUZZER_STOP)`으로 비동기 제어합니다.
* **3단계 다이얼 비밀번호 상태 머신:**
  * `00`~`99` 범위의 두 자리 숫자를 3단계(`00-00-00`)로 조합하는 금고 잠금/해제 및 비밀번호 재설정 기능을 제공합니다.
  * 다이얼 회전 및 클릭 시에는 불필요한 소음을 방지하기 위해 무음으로 동작하며, 결과 피드백(성공 3비프, 오류 2비프, 연속 3회 오류 시 5초간 비상 사이렌 및 총 10초 입력 차단)에만 부저를 구동합니다.
* **파일 시스템 기반 상태 복원 및 개폐 이력 관리 (`storage.c`):**
  * 별도의 외부 데이터베이스 엔진 없이 POSIX 파일 시스템 호출을 이용해 금고 상태(`state.json`)와 개폐 이력(`history.jsonl`)을 저장합니다.
  * 임시 파일(`state.json.tmp`) 기록 후 `fsync()` 호출, `renameat()`을 통한 파일 교체, 부모 디렉터리 `fsync()`까지 순차적으로 수행하여 쓰기 도중 전원 차단이나 비정상 종료 시 상태 파일이 손상되지 않도록 보호합니다.

---

## 2. 개발 환경 및 사용 기술

| 구분 | 상세 사양 |
| :--- | :--- |
| **Target Board & SoC** | Raspberry Pi 4 Model B (Broadcom BCM2711) |
| **CPU Architecture** | ARM64 (`aarch64`) |
| **Target OS & Kernel** | Raspberry Pi OS (64-bit) / Linux Kernel (`6.1+` 및 `6.4+` 호환 처리, 정확한 배포 커널 버전은 타겟 보드 환경에 따름) |
| **Host 개발 환경** | Ubuntu Linux VM |
| **크로스 컴파일러** | `aarch64-linux-gnu-gcc`, `aarch64-linux-gnu-ld` (`-static` 정적 링크 빌드) |
| **프로그래밍 언어** | C (C99 / GNU C, Linux Kernel Module API) |
| **빌드 도구** | GNU Make (Kernel Kbuild 시스템 및 유저 공간 크로스 컴파일 Makefile) |
| **주요 커널 API** | `ioremap`, `register_chrdev`, `class_create`, `device_create`, `request_irq`, `kfifo`, `hrtimer`, `delayed_work`, `mutex`, `spinlock` |
| **주요 시스템 콜** | `open`, `openat`, `read`, `write`, `poll`, `ioctl`, `flock`, `fsync`, `renameat`, `fstat`, `mkdir` |

---

## 3. 전체 시스템 구조

유저 영역의 메인 애플리케이션(`main_app.c`)은 `poll()` 기반 루프를 통해 로터리 인코더 이벤트를 감시하고, 상태에 따라 LCD 출력·부저 제어·파일 저장소(`storage.c`) 갱신을 수행합니다.

```mermaid
flowchart TB
    subgraph UserSpace["User Space (애플리케이션 영역)"]
        MAIN["main_app.c<br/>(상태 머신 및 이벤트 루프)"]
        STOR["storage.c / storage.h<br/>(state.json, history.jsonl 관리)"]
        MAIN <-->|"상태 저장/복원, 이력 기록"| STOR
    end

    subgraph FileSystem["Linux File System (/home/pi/safe_data)"]
        FS["state.json / history.jsonl<br/>(flock, fsync, renameat)"]
        STOR <-->|"openat / dprintf / fsync"| FS
    end

    subgraph KernelSpace["Kernel Space (커널 디바이스 드라이버)"]
        DRV_ROT["rotary_irq_driver.ko<br/>(/dev/rotary_encoder)"]
        DRV_LCD["lcd_safe_driver.ko<br/>(/dev/safe_lcd)"]
        DRV_BUZ["buzzer_hrtimer_driver.ko<br/>(/dev/buzzer_dev)"]
    end

    subgraph Hardware["Hardware (Raspberry Pi 4B BCM2711 GPIO)"]
        HW_ROT["Rotary Encoder<br/>(CLK:17, DT:27, SW:22)"]
        HW_LCD["16x2 Character LCD<br/>(RS:23, E:24, D4~D7:25,5,6,12)"]
        HW_BUZ["Active Buzzer<br/>(Signal:18)"]
    end

    MAIN -->|"poll(), read()"| DRV_ROT
    MAIN -->|"write(), ioctl(LCD_CLEAR)"| DRV_LCD
    MAIN -->|"ioctl(BUZZER_SET_PATTERN / STOP)"| DRV_BUZ

    HW_ROT -->|"IRQ (Rising/Falling) & GPLEV0"| DRV_ROT
    DRV_LCD -->|"GPSET0 / GPCLR0 (4-bit 제어)"| HW_LCD
    DRV_BUZ -->|"hrtimer 콜백 & GPSET0 / GPCLR0"| HW_BUZ
```

---

## 4. 디렉터리 구조

```text
embedded-kernel-safe/
├── include/
│   ├── common_safe.h          # 통합 애플리케이션용 마스터 헤더 (디바이스 경로 및 공통 상수)
│   ├── rotary_event.h         # 로터리 인코더 이벤트 구조체(rotary_event) 및 액션 열거형
│   ├── lcd_ioctl.h            # LCD 제어 ioctl 명령어(LCD_CLEAR) 및 커스텀 아이콘 매크로
│   └── buzzer_ioctl.h         # 부저 제어 ioctl 명령어 및 토글 주기 상수
├── drivers/
│   ├── rotary/
│   │   ├── rotary_irq_driver.c   # 로터리 인코더 IRQ·kfifo·poll 드라이버
│   │   └── Makefile
│   ├── lcd/
│   │   ├── lcd_safe_driver.c     # 16x2 캐릭터 LCD 4-bit 제어 드라이버
│   │   └── Makefile
│   └── buzzer/
│       ├── buzzer_hrtimer_driver.c # 액티브 부저 hrtimer 기반 비동기 드라이버
│       └── Makefile
├── tests/
│   ├── rotary/                # 로터리 인코더 단독 테스트 앱 및 Makefile
│   │   ├── test_rotary.c 
│   │   └── Makefile
│   ├── lcd/
│   │   ├── test_lcd.c         # LCD 텍스트 출력·개행·커스텀 아이콘 테스트 앱
│   │   └── Makefile
│   ├── buzzer/                # 액티브 부저 단독 테스트 앱 및 Makefile
│   │   ├── test_buzzer.c 
│   │   └── Makefile
├── app/
│   ├── main_app.c             # 3종 드라이버 통합 메인 애플리케이션 및 상태 머신
│   ├── storage.c              # JSON 상태 저장/복원 및 JSONL 개폐 이력 로깅 구현
│   ├── storage.h              # 영속성 저장소 인터페이스 헤더 (open, save, log, close)
│   └── Makefile
└── README.md
```

---

## 5. 하드웨어 핀 배치 (BCM GPIO 기준)

| 장치 | 디바이스 노드 | 인터페이스 | BCM GPIO 핀 | 세부 구현 방식 |
| :--- | :--- | :--- | :--- | :--- |
| **Rotary Encoder** | `/dev/rotary_encoder` | `poll()`, `read()` | CLK: `17`, DT: `27`, SW: `22` | 양방향 에지 인터럽트, SW 내부 풀업 설정, 20ms 지연 워크큐 디바운싱 |
| **16x2 Character LCD** | `/dev/safe_lcd` | `write()`, `ioctl()` | RS: `23`, E: `24`, D4: `25`, D5: `5`, D6: `6`, D7: `12` | HD44780 4-bit 모드, `lcd_mutex` 동기화, CGRAM 아이콘 3종 내장 |
| **Active Buzzer** | `/dev/buzzer_dev` | `ioctl()` | Signal: `18` | `hrtimer` 기반 비동기 GPIO 토글 (`BUZZER_SET_PATTERN`, `BUZZER_STOP`) |

---

## 6. 시스템 동작 시나리오 및 상태 관리

1. **초기 비밀번호 설정 (`STATE_SETUP`)**
   * 프로그램 최초 실행 시 기존 상태 파일(`state.json`)이 없으면 초기 비밀번호 설정 모드로 진입합니다.
   * 다이얼 회전(`ROTARY_CW` / `ROTARY_CCW`)으로 `00`~`99` 숫자를 조절하고, 클릭(`ROTARY_CLICK`)으로 3단계(`PW: [00]_ __`)를 순차적으로 확정합니다.
   * 3단계 입력이 완료되면 성공음(3비프)을 출력하고, 설정된 비밀번호와 연속 실패 횟수(`0`)를 `state.json`에 저장한 뒤 잠금 상태로 전환합니다.
2. **잠금 대기 및 비밀번호 입력 (`STATE_LOCKED`)**
   * LCD 첫째 줄에 잠금 아이콘과 현재 연속 실패 횟수(`\x01 LOCKED  (0/3)`)를 표시합니다.
   * 입력한 3단계 조합이 저장된 비밀번호와 일치하면 성공음(3비프) 출력 후 **연속 실패 횟수를 `0`으로 초기화**하여 `state.json`에 반영하고 잠금 해제 상태로 이동합니다.
   * 불일치할 경우 경고음(2비프)을 출력하고 연속 실패 횟수를 `1` 증가시켜 `state.json`에 저장한 뒤 오류 안내를 표시합니다.
3. **잠금 해제 및 메뉴 선택 (`STATE_UNLOCKED`)**
   * LCD에 열림 아이콘(`\x02 SAFE UNLOCKED`)을 표시합니다.
   * 시계 방향 회전(`ROTARY_CW`) 시 즉시 잠금 상태로 복귀하며, 반시계 방향 회전(`ROTARY_CCW`) 시 새 비밀번호 설정 모드로 이동합니다.
4. **연속 3회 오류 비상 경보 및 입력 제한 (`STATE_ALARM`)**
   * 연속 실패 횟수가 `MAX_FAIL_COUNT`(3회)에 도달하면 즉시 경보 상태로 전환됩니다.
   * 비상 사이렌(`200ms` 토글 주기)을 **5초간** 비동기로 구동한 뒤 `BUZZER_STOP`으로 정지하며, 사이렌 종료 후에도 **총 10초간** 입력 차단 카운트다운(`WAIT 10 SEC...`)을 진행합니다.
   * 10초가 경과하면 연속 실패 횟수를 `0`으로 초기화하여 저장한 뒤 잠금 상태로 복귀합니다.

---

## 7. 데이터 저장 구조 (`storage.c`)

데이터는 `/home/pi/safe_data` 디렉터리(접근 권한 `0700`) 아래에 일반 파일(`0600`)로 관리됩니다.

### 7.1 상태 저장 및 복원 (`state.json`)
* 3단계 비밀번호(`00`~`99`)는 앞자리 `0`을 유지하기 위해 `"%02d-%02d-%02d"` 문자열 형식으로 저장하며, `fail_count`는 정수형(`0`~`3`)으로 기록합니다.
* 저장 시 `state.json.tmp` 임시 파일에 먼저 쓰고 `fsync()`로 디스크에 반영한 뒤, `renameat()`으로 기존 `state.json`을 교체하고 부모 디렉터리(`dir_fd`)에 다시 `fsync()`를 수행합니다. 이를 통해 저장 도중 전원이 차단되더라도 기존 `state.json` 또는 새 `state.json` 중 온전한 파일 하나가 유지되도록 구현했습니다.
* 프로그램 시작 시 `storage_open()`이 `state.json`을 읽어 엄격한 형식 검증(`parse_state`)을 통과한 경우에만 이전 비밀번호와 연속 실패 횟수를 복원합니다. (단, `state.json`이 없는 상태에서 `history.jsonl`이나 `state.json.tmp`만 단독으로 존재하는 경우 비정상 상태로 간주하여 복구 필요 에러를 반환합니다.)

**`state.json` 구조 예시 (이해를 돕기 위한 가상 데이터):**
```json
{"password":"12-34-56","fail_count":1}
```

### 7.2 개폐 이력 누적 기록 (`history.jsonl`)
* 모든 주요 상태 전이 이벤트는 타임스탬프, 이벤트 문자열, 해당 시점의 `fail_count`를 담은 한 줄짜리 JSON 객체 형태로 `history.jsonl` 파일 끝에 누적(`O_APPEND`) 기록됩니다.
* 보안을 위해 사용자가 입력한 오답 비밀번호나 실제 비밀번호 원문은 이력 파일에 남기지 않습니다.

**`history.jsonl` 구조 예시 (이해를 돕기 위한 가상 데이터):**
```json
{"time":"2026-12-16 21:10:05 +0900","event":"SETUP_DONE","fail_count":0}
{"time":"2026-12-16 21:11:20 +0900","event":"AUTH_FAIL","fail_count":1}
{"time":"2026-12-16 21:11:42 +0900","event":"UNLOCKED","fail_count":0}
```

---

## 8. 테스트 구성

통합 애플리케이션 구동 전, 각 하드웨어 드라이버의 독립적인 동작을 검증하기 위해 `tests/` 디렉터리에 단위 테스트 프로그램을 구성했습니다.

* **로터리 인코더 입력 테스트 (`tests/rotary/`):**
  * `/dev/rotary_encoder` 노드를 열어 다이얼 시계 방향(`ROTARY_CW`), 반시계 방향(`ROTARY_CCW`), 버튼 클릭(`ROTARY_CLICK`) 이벤트가 `poll()` 및 `read()`를 통해 정확히 수신되고 바운싱 없이 한 칸씩 카운트되는지 검증합니다.
* **16x2 LCD 출력 테스트 (`tests/lcd/test_lcd.c`):**
  * `/dev/safe_lcd` 노드에 대해 일반 문자열 출력, 구분자(`|`)를 개행(`\n`)으로 변환한 2줄 출력, `ioctl(LCD_CLEAR)` 화면 초기화, CGRAM 커스텀 아이콘(`\x01`, `\x02`, `\x03`) 렌더링을 검증합니다.
* **액티브 부저 동작 테스트 (`tests/buzzer/`):**
  * `/dev/buzzer_dev` 노드에 `ioctl(BUZZER_SET_PATTERN)`과 `ioctl(BUZZER_STOP)`을 전달하여 짧은 비프음과 연속 토글 패턴이 메인 스레드 블로킹 없이 정상 출력 및 정지되는지 검증합니다.
* **통합 애플리케이션 테스트 (`app/main_app`):**
  * 3개 커널 모듈을 동시에 적재한 상태에서 초기 비밀번호 설정, 잠금/해제 전환, 연속 3회 오류 경보 및 10초 차단, 프로세스 재시작 후 `state.json` 상태 복원과 `history.jsonl` 기록 여부를 통합 검증합니다.

---

## 9. 보안 설계 및 한계점

본 프로젝트는 리눅스 커널 드라이버와 시스템 프로그래밍 학습을 목적으로 구현되었으며, 코드 수준에서 반영된 보호 기법과 구조적 한계점은 다음과 같습니다.

* **파일 접근 권한 및 경로 보호:**
  * 데이터 디렉터리(`/home/pi/safe_data`)는 소유자 전용 권한(`0700`)으로 생성되며, 상태 및 이력 파일 역시 소유자만 읽고 쓸 수 있는 권한(`0600`)으로 생성됩니다. 또한 `open()`, `openat()`, `fstatat()` 호출 시 `O_NOFOLLOW`와 `AT_SYMLINK_NOFOLLOW` 플래그를 적용해 심볼릭 링크를 통한 파일 변조를 차단하고 실행 사용자 UID(`st.st_uid == geteuid()`)를 확인합니다.
* **프로그램 중복 실행 방지 (`flock`):**
  * `storage_open()` 실행 시 `/home/pi/safe_data` 디렉터리의 파일 디스크립터(`dir_fd`)에 `flock(dir_fd, LOCK_EX | LOCK_NB)`를 호출하여 잠금을 획득합니다. 이미 다른 인스턴스가 실행 중이면 즉시 에러를 반환해 중복 실행으로 인한 상태 파일 덮어쓰기를 방지하며, 종료 시 `storage_close()`(또는 프로세스 종료 시 커널의 `fd` 정리)를 통해 잠금이 해제됩니다.
* **무차별 대입 시도 완화:**
  * 연속 3회 비밀번호 오류 시 5초간의 청각 경보와 함께 총 10초간 모든 다이얼 입력을 차단하여 연속적인 무작위 대입 시도를 지연시킵니다.
* **한계점 (평문 저장):**
  * 현재 `state.json`에는 3단계 비밀번호(`"12-34-56"`)가 별도의 암호화나 단방향 해시(SHA-256 등) 처리 없이 평문 문자열로 저장됩니다. 따라서 타겟 보드의 `root` 권한이나 동일 계정 권한을 탈취한 공격자가 파일 시스템을 직접 열람할 경우 비밀번호가 노출될 수 있는 한계가 있습니다.

---

## 10. 빌드 및 실행 방법

### 10.1 크로스 컴파일 (Ubuntu VM 환경)

모든 드라이버 및 애플리케이션 `Makefile`은 `ARCH=arm64`, `CROSS_COMPILE=aarch64-linux-gnu-` 환경 기준으로 작성되어 있습니다.

```bash
# 1. 커널 디바이스 드라이버 3종 빌드 (각 Makefile 내 KDIR 경로를 로컬 커널 소스에 맞게 지정)
make -C drivers/rotary
make -C drivers/lcd
make -C drivers/buzzer

# 2. 부품별 단위 테스트 앱 빌드
make -C tests/rotary
make -C tests/lcd
make -C tests/buzzer

# 3. 통합 메인 애플리케이션 빌드
make -C app
```

### 10.2 타겟 보드 실행 (Raspberry Pi 4B)

빌드된 커널 모듈(`.ko`)과 실행 파일(`main_app`)을 라즈베리파이로 전송한 뒤 아래 순서대로 실행합니다.

```bash
# 1. 커널 모듈 3종 적재 (/dev/rotary_encoder, /dev/safe_lcd, /dev/buzzer_dev 자동 생성)
sudo insmod rotary_irq_driver.ko
sudo insmod lcd_safe_driver.ko
sudo insmod buzzer_hrtimer_driver.ko

# 2. 디바이스 노드 생성 확인
ls -l /dev/rotary_encoder /dev/safe_lcd /dev/buzzer_dev

# 3. 통합 메인 애플리케이션 실행 (데이터 디렉터리 권한 일치를 위해 일반 사용자 또는 일관된 권한으로 실행)
./main_app

# 4. 종료 후 커널 모듈 해제
sudo rmmod buzzer_hrtimer_driver
sudo rmmod lcd_safe_driver
sudo rmmod rotary_irq_driver
```