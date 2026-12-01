# Lucky Kernel TCP Server

KR260 Linux용 C 서버입니다. 동일한 네트워크·FSM·송신·버퍼 코드를 사용하고 장치 입력만 `--mock` 또는 `--device`로 선택합니다. Qt와 독립적으로 빌드합니다.

## 기준 문서

- [TCP/Qt 설계·Wire Protocol·4~7절 구현/시험 계획](https://packetkimjunpyo.atlassian.net/wiki/spaces/SCRUM/pages/2719746)
- [공용 인터페이스 및 공유 헤더](https://packetkimjunpyo.atlassian.net/wiki/spaces/SCRUM/pages/2424833)
- [커널 드라이버 계약](https://packetkimjunpyo.atlassian.net/wiki/spaces/SCRUM/pages/4423681)
- [FPGA 샘플 형식·START/STOP 순서](https://packetkimjunpyo.atlassian.net/wiki/spaces/SCRUM/pages/3112965)

2026-11-30 조회한 본문을 기준으로 합니다. `include/logiccap_uapi.h`는 공용 인터페이스 0절의 헤더를 그대로 가져왔습니다. 실제 드라이버가 준비되면 반드시 같은 헤더를 사용해야 합니다. TCP CONFIG payload(8B)를 `la_config`(12B)로 변환하며, 예약 필드 0 및 capture_size_kib=1024를 설정합니다.

## 빌드

Linux의 C11 컴파일러, CMake, pthread가 필요합니다. 테스트에는 Python 3가 필요하며, 저장소의 기존 디코더가 있으면 C++17 컴파일러로 신호 대조 검사도 빌드합니다.

```bash
cd /mnt/d/Final_project/lucky_kernel/tcp_server  # WSL Ubuntu
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

KR260에서도 복사한 소스 폴더에서 같은 명령으로 네이티브 빌드합니다. 보드에 Qt가 필요하지 않습니다. Python 테스트 도구가 없는 배포 환경에서는 `-DBUILD_TESTING=OFF`로 서버만 빌드할 수 있습니다.

## 가상 모드 실행

```bash
# 전송 무결성 확인용. 실제 10MHz에 해당하는 약 10MB/s를 생성합니다.
./build/tcp_server --mock --pattern counter8 --port 5000

# UART/SPI/I2C를 동시에 포함한 정답 신호
./build/tcp_server --mock --pattern protocols --port 5000
```

서버는 `LISTEN 0.0.0.0 5000 mock`을 출력합니다. 백엔드를 반드시 명시해야 하며, 가상 모드 실패 시 실장치 모드로 자동 전환하지 않습니다. 기본 IPv4 바인딩 주소는 0.0.0.0이며 `--bind 127.0.0.1`로 로컬 시험만 허용할 수 있습니다. Windows에서 WSL 서버에 접속할 때는 우선 127.0.0.1:5000을 사용하고, 해당 환경에서 localhost 전달이 지원되지 않으면 WSL IP로 접속합니다.

Qt v2(`../qt_v2/lucky_kernel`)는 CONFIG/START/STOP 및 바이너리 DATA 수신을 지원합니다. Windows에서 Qt v2를 다시 빌드하고 TCP / 127.0.0.1 / 5000으로 연결한 뒤 수집 시작·취소를 사용할 수 있습니다. 상세 동작과 현재 지원 범위는 Qt v2의 README.md를 참고하세요. 아래 Python 클라이언트는 Qt 없이 서버만 확인할 때 사용할 수 있습니다.

```bash
# WSL/Linux: 새 터미널에서 실행
python3 tools/smoke_client.py --host 127.0.0.1 --frames 10 --counter8

# Windows Python에서도 같은 스크립트 사용 가능
# python tools/smoke_client.py --host 127.0.0.1 --frames 10 --counter8
```

정상 결과는 CONFIG_ACK=0, START_ACK=0, DATA 프레임 통계, STOP_ACK=0입니다. `--pattern protocols` 서버를 검사할 때는 `--counter8`을 빼세요. 종료는 Ctrl+C이며 서버는 장치 정리를 완료한 뒤 종료합니다. 장시간 STOP ioctl은 fd close나 프로세스 내 타이머로 취소하지 않습니다.

## 가상 프로토콜 신호의 정답

20,000샘플(10MHz에서 2ms) 주기로 반복합니다. 샘플 한 바이트의 bit k가 CHk이며, DATA 프레임 경계에서 신호를 초기화하지 않습니다.

| 통신 | 채널·설정 | 한 주기의 정답 |
|---|---|---|
| UART RX | CH0, 115200 baud, 8N1, 반전 없음 | `LK\n` |
| UART TX | CH2, 115200 baud, 8N1, 반전 없음 | `OK\n` |
| SPI | CLK CH3, MOSI CH1, MISO CH5, CS CH4(active low), CPOL=0/CPHA=0, MSB first, 8bit | MOSI 0xA5 / MISO 0x3C |
| I²C | SDA CH6, SCL CH7, 7bit 주소 | START, 0x50 Write, 0x37, Repeated START, 0x50 Read, 0xC9, NACK, STOP |

I²C의 주소와 첫 데이터는 ACK, 마지막 읽기 데이터는 NACK입니다. UART RX/TX는 독립적으로 해석합니다. counter8 모드는 `sample[n] = n mod 256`이며 START마다 n=0으로 초기화합니다.

## 실장치 모드

```bash
# FPGA/overlay/드라이버가 준비된 KR260에서만 실행
./build/tcp_server --device --device-path /dev/logiccap0 --port 5000
```

Device Worker가 O_RDONLY|O_NONBLOCK으로 장치를 열고 초기 STOP을 확인한 뒤에만 listen합니다. 장치가 없거나 초기 정지에 실패하면 포트를 열지 않고 실패합니다. 실제 FPGA 레지스터나 DMA MMIO를 서버가 직접 조작하지 않습니다. GET_STATUS는 수집 경로에서 호출하지 않습니다.

현재 실제 드라이버 소스·로드된 장치가 없어 실보드 검증은 수행하지 않았습니다. 실장치 백엔드는 문서 UAPI에 맞춰 작성했으며, 실제 헤더/드라이버와의 ABI 대조와 KR260 검증이 남아 있습니다.

## 구현 불변 조건

- Network(main) 1개 + Device Worker(pthread) 1개. 소켓과 Driver fd는 각각 전담합니다.
- Command 원형 큐 4개, Result 원형 큐 8개(DATA 최대 4 + 제어 결과 여유 4).
- User Buffer 1MiB × 4, FREE → FILLING → QUEUED → SENDING → FREE. 파일을 경유하지 않습니다.
- 큐·소유권·STOP 상태만 공통 mutex로 보호하며 ioctl/read/poll/send 중에는 mutex를 잡지 않습니다.
- STOP은 일반 명령 FIFO와 분리해 우선 접수합니다. 진행 중인 CONFIG/START 호출을 취소하지 않고 반환 후 정지합니다.
- 부분 read를 누적하고, DATA sequence는 START 성공 시 0부터 uint32로 순환합니다. START_ACK를 DATA보다 먼저 보냅니다.
- STOP에서 미송신/미완성 데이터는 폐기하고 실제 첫 바이트가 전송된 DATA만 끝까지 보냅니다. ERROR → 최종 STOP_ACK 순서를 유지합니다.
- 성공한 START 세션의 STOP 성공 뒤에만 양수 count의 판정용 read를 1회 수행합니다. 초기 STOP, START 실패 정리, STOP 최종 실패는 제외합니다.
- STOP ETIMEDOUT은 1회만 재시도합니다. STOP EIO 또는 재시도 소진은 장치를 사용 불가로 격리하고 CONFIG/START를 차단합니다. 자동 재시작·드라이버 재로드·재부팅은 하지 않습니다.
- 정상 STOP 후 TCP 연결을 유지합니다. 단절 후 장치 정리가 완료될 때까지 새 클라이언트 수집을 허용하지 않습니다.
- 서버 송신은 실제 송신 중 3초 무진행이면 연결을 종료합니다. STOP ioctl/STOP_ACK 대기에는 절대 시간제한이 없습니다.
- 다른 스레드의 STOP과 첫 send의 물리적 시각을 완전히 원자화하지는 않습니다. 문서 4.10.5절대로 Network가 STOP gate를 확인한 뒤 새 DATA 송신을 시작하지 않는 기준입니다.

## 자동 시험

`ctest`는 다음을 실행합니다.

1. UAPI 크기·ioctl 번호, Little Endian 패킷 파싱, 분할/병합, 큐 순환·예약 슬롯, 2스레드 버퍼 소유권, 부분 send/EAGAIN 및 SIGPIPE 방지.
2. 실제 루프백 TCP 소켓으로 CONFIG/START/STOP, 10회 재시작, 오류·단절·중복 요청, 제어 호출 중 STOP, 송신 지연·버퍼 고갈, 3초 초과 STOP 대기, sequence wrap, 공개 시험 클라이언트 검사.
3. 저장소의 기존 순수 C++ UART/SPI/I²C 디코더로 가상 신호를 해석해 정답과 비교. 1샘플·65,537샘플·1MiB 입력 분할에서도 같아야 합니다.

디코더가 다른 경로에 있으면 `-DLOGIC_DECODER_DIR=/path/to/decoders`를 지정합니다. 디코더가 없는 서버 단독 배포에는 3번 시험이 생략됩니다.

60초 전송 무결성·처리율 확인:

```bash
python3 tests/soak.py ./build/tcp_server 60
```

메모리/정의되지 않은 동작 검사 빌드:

```bash
cmake -S . -B build-sanitize -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build-sanitize --parallel 4
ctest --test-dir build-sanitize --output-on-failure
```

## 오류 주입 옵션 (가상 모드 전용)

`--help`에 전체 옵션이 있습니다. 예:

```bash
./build/tcp_server --mock --mock-error-after 3 --mock-error overrun
./build/tcp_server --mock --mock-stop-error timeout-once
./build/tcp_server --mock --mock-stop-error io
./build/tcp_server --mock --mock-start-error io
./build/tcp_server --mock --mock-control-delay-ms 200 --mock-stop-delay-ms 3300
```

`--mock-chunk`, `--mock-interval-us`, `--mock-sequence-start`, `--send-buffer`는 부분 읽기·지연·순환·역압력을 재현하는 시험용 옵션입니다. 기본 동작은 문서의 10MHz/sequence=0입니다. 임의 프레임 주기나 시작 sequence로 실행한 결과를 실장치 성능 또는 정상 프로토콜 기준으로 사용하지 마세요. Mock은 실제 커널 DMA·IRQ·물리 버스 타이밍을 검증하지 않습니다.

## 파일 역할

| 파일 | 역할 |
|---|---|
| main.c / server.h | 실행 옵션 및 서버 진입 |
| server.c | Network/Device 이벤트 루프, FSM, STOP 조정 |
| protocol.c/.h | 고정 헤더·명령 파서·오류 코드 변환 |
| queues.c/.h | 크기 제한 큐·버퍼 소유권·eventfd 통지 |
| device.c/.h | 공통 장치 API와 real/mock 백엔드 |
| capture.c/.h | 부분 read 및 1MiB 조립 |
| sender.c/.h | ACK/ERROR/DATA 직렬화·부분 송신 |
| patterns.c/.h | counter8 및 UART/SPI/I²C 정답 신호 |
| include/logiccap_uapi.h | Confluence 공용 인터페이스의 공유 ABI |
| tools/smoke_client.py | Windows/Linux에서 쓸 최소 시험 클라이언트 |
