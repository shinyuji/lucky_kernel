# UART / SPI / I2C 순수 C++ 디코더

C++17 표준 라이브러리만 사용합니다. Qt, TCP, 파일 저장, GUI 스레드에 의존하지 않습니다.
`decoder.cpp`와 `include/logic/decoder.h`를 가져가거나 CMake 타깃 `logic_decoders`를 링크합니다.

## 빌드

Qt 없이 이 폴더만 독립 빌드할 수 있습니다.

```sh
cmake -S decoders -B build-decoders -DCMAKE_BUILD_TYPE=Release
cmake --build build-decoders --config Release
```

현재 Qt 앱은 `CaptureClient`의 작업 스레드에서 `CaptureDecodeSession`을 통해 이 라이브러리를 사용하고 해석 결과를 파형 화면으로 전달합니다.
다른 Qt 프로젝트에서는 다음처럼 연결합니다.

```cmake
add_subdirectory(decoders)
target_link_libraries(my_qt_app PRIVATE logic_decoders)
```

## 호출 예시

```cpp
#include <logic/decoder.h>

logic::UartConfig config;
config.channel = 0;
config.sampleRate = 10000000;
config.baud = 115200;

logic::UartDecoder uart(config, [](const logic::Event& event) {
    // 값을 복사하여 기록하거나 UI 전달용 배치에 추가한다.
    // event.begin / sampleRate : 세션 내 상대 시작 시간(초)
    // event.value : 숫자 값. ASCII/HEX 표시는 호출 측에서 결정한다.
});

// TCP 헤더를 제거하고 길이/sequence를 검증한 DATA payload만 전달한다.
uart.feed(payloadPointer, payloadSize);
// 다음 DATA에서도 동일한 uart 인스턴스를 계속 사용한다.
// STOP 시 마지막 데이터까지 넣은 후:
uart.finish();
// 새 수집 시작 시:
uart.reset();
```

SPI는 `SpiConfig` / `SpiDecoder`, I2C는 `I2cConfig` / `I2cDecoder`를 사용합니다.
UART RX/TX는 인스턴스를 각각 만들고 같은 샘플을 전달합니다. 여러 통신 그룹도 인스턴스를 따로 만듭니다.
그룹 ID와 설정 스냅샷은 콜백 캡처 등 호출 측에서 이벤트에 연결합니다.

## 입력·시간·수명 계약

- 한 샘플은 `uint8_t`이며 bit 0~7이 CH0~CH7입니다. 시간순으로 빈틈없이 입력해야 합니다.
- `feed`는 임의 길이를 허용하며 입력 배열을 보관하지 않습니다. 호출이 끝나면 입력 버퍼를 재사용해도 됩니다.
- 패킷 경계에서는 `finish`나 `reset`을 호출하지 않습니다. 디코딩 상태는 다음 입력으로 이어집니다.
- `reset(firstSample)`은 진행 상태를 버리고 새 세션을 시작합니다. 기본 위치는 0입니다.
- `finish`는 세션 끝에서 호출하며 미완성 단어는 `Kind::Error / Error::Truncated`로 알립니다. 새 세션 전에는 `reset`이 필요합니다.
- 입력 누락/sequence 오류는 이 라이브러리 밖에서 검출합니다. 누락된 샘플을 이어 붙이지 말고 수집을 정지하거나 상태를 초기화해야 합니다.
- 위치는 64비트 누적 샘플 인덱스입니다. `begin`은 포함, `end`는 제외하는 구간입니다. TCP의 32비트 sequence 순환에 의존하지 않습니다.
- UART 구간은 시작 비트부터 stop bit 끝까지입니다. SPI/I2C 값 구간은 첫 샘플링 엣지부터 마지막 엣지를 포함하는 샘플까지입니다. 물리 트랜잭션 전체 구간과는 다릅니다.
- 이벤트 콜백은 `feed`/`finish` 안에서 동기 실행됩니다. 이벤트 참조를 보관하지 말고 복사해야 합니다. 콜백 재진입, 예외 발생, 디코더 변경은 지원하지 않습니다.
- 한 인스턴스는 한 스레드가 소유해야 합니다. Qt에서는 작업 스레드에서 호출하고, UI에는 이벤트를 묶어 전달하세요. 이벤트마다 queued signal을 보내는 방식은 고속 입력에서 병목이 될 수 있습니다.
- 내부 메모리는 고정 크기입니다. 출력 큐, 저장 공간, 역압력 정책은 호출 측 책임입니다.

## 지원 범위

### UART

- 5~9 데이터 비트, LSB first, parity None/Even/Odd/Mark/Space, stop 1/1.5/2, 논리 반전.
- 시작 비트 중앙 확인 후 각 비트 중앙에서 샘플링하며 비정수 samples/bit를 지원합니다.
- 최소 4 samples/bit를 검증합니다. 이는 정확도를 보장하는 조건이 아니며 실제 클록 오차·노이즈 조건 검증이 필요합니다.
- 패리티/stop 오류가 있어도 `Data`와 해당 오류를 함께 반환합니다. 두 오류가 겹치면 Framing을 우선합니다.
- 긴 break는 프레이밍 오류로 처리하며 별도 Break 이벤트는 없습니다. 노이즈 필터·자동 baud 감지는 없습니다.
- 첫 샘플이 low이면 그 위치를 시작 후보로 취급합니다. 통신 중간부터 수집한 첫 문자는 신뢰할 수 없으므로 idle 이후의 프레임으로 검증하세요.

### SPI

- CPOL/CPHA 4모드, MSB/LSB first, 1~32비트, MOSI/MISO 독립 값 출력.
- 데이터 채널 중 하나 이상 필수. 사용하지 않는 MOSI/MISO/CS는 -1.
- CS active low/high 지원. CS 해제 시 미완성 word를 오류로 출력합니다.
- CS 없는 경우 관측된 첫 유효 샘플링 엣지부터 N비트씩 묶습니다. 중간부터 수집하면 word 경계가 어긋날 수 있습니다. 자동 정렬은 하지 않습니다.
- 첫 샘플이 이미 CS 활성 상태여도 다음 유효 엣지부터 시작하므로 첫 word 정렬은 보장하지 않습니다.
- CS와 클록이 같은 샘플에서 변하면 그 엣지는 해석하지 않습니다. 신호 setup/hold를 구별할 수 있는 샘플링 속도를 사용하세요.

### I2C

- START, Repeated START, STOP, 7비트 주소와 R/W, 8비트 데이터, 각 바이트의 ACK/NACK.
- SCL 엣지 기반으로 clock stretching을 허용합니다. 샘플 시작 시 진행 중인 트랜잭션은 다음 START까지 무시합니다.
- 10비트 주소 prefix는 `UnsupportedAddress`로 표시합니다. 해당 트랜잭션의 후속 바이트도 정상 Data로 해석하지 않습니다. 다음 START부터 다시 판정합니다.
- STOP/repeated START 준비를 위한 SCL 상승은 데이터 1비트와 구별할 수 없으므로 그 뒤 START/STOP이 오면 해당 단일 후보 비트를 버립니다. 그보다 긴 미완성 바이트는 Truncated입니다.
- 글리치 필터, 버스 중재 진단, SMBus PEC, 자동 프로토콜 판별은 제공하지 않습니다. SDA/SCL이 동일 샘플에서 변하는 모호한 신호의 START/STOP은 추측하지 않습니다.

## 사용 시 확인 사항

실제 장치 입력의 정확도, 장시간 수집 및 처리율은 사용하는 하드웨어와 수집 환경에서 확인해야 합니다.
원시 신호를 보관하지 않으므로 설정을 바꿔 과거 신호를 재디코딩하려면 호출 측에 원시 샘플이 있어야 합니다.
