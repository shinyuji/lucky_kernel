# 검증 기록 — 2026-11-30

## 환경과 범위

- Windows 호스트의 기존 Ubuntu WSL2, Linux 6.6.87.2-microsoft-standard-WSL2+.
- GCC/G++ 15.2.0, CMake, Python 3.14.4.
- 가상 모드의 실제 TCP 소켓을 사용했습니다. FPGA·커널 드라이버는 아직 없어 KR260 실장치 시험은 수행하지 않았습니다.
- 기존 Qt UI와 수신 코드는 이번 작업에서 변경하지 않았습니다.

## 자동 시험

| 검사 | 결과 |
|---|---|
| Protocol/UAPI/고정 큐/2스레드 버퍼 소유권/부분 send | 통과 |
| TCP 통합 시험 20개 테스트 메서드 및 오류별 하위 경우 | 통과 |
| 기존 UART/SPI/I²C 디코더를 이용한 가상 신호 정답 대조 | 통과 |
| AddressSanitizer + UndefinedBehaviorSanitizer에서 위 3개 시험 그룹 | 통과, 보고된 메모리·UB 오류 없음 |
| Windows Python → WSL Ubuntu 실제 접속, 3프레임 counter8 및 STOP_ACK | 통과 |

통합 시험은 10회 재시작, 분할·합체 명령, 잘못된 헤더·설정, 중복/파이프라이닝 거부, CONFIG/START 대기 및 실행 중 STOP, 서버 자체 오류 뒤 늦은 STOP 합류, STOP 재시도/격리, START 실패 정리, 연결 단절·재접속, 두 번째 클라이언트 거부, 버퍼 고갈, 송신 무진행, 3초 초과 STOP 대기, sequence 순환과 공개 시험 클라이언트를 포함합니다.

## 60초 연속 전송

가상 counter8 입력을 실제 10MHz에 해당하는 주기로 생성하여 모든 DATA 바이트와 sequence를 대조했습니다.

| 지표 | 결과 |
|---|---|
| 수신 측정 시간 | 60.084초 |
| 완성 DATA 프레임 | 573 |
| 대조한 payload | 600,834,048 bytes |
| 평균 payload 처리율 | 10.000 MB/s (십진 단위) |
| sequence 불일치 | 0 |
| payload 불일치 | 0 |
| STOP ioctl/API 호출 | 초기 1회 + 세션 종료 1회 |
| 세션 종료 판정 read | 1회 |

이 수치는 WSL 가상 데이터의 전송 검증 결과입니다. 실제 FPGA 샘플링 정확도·DMA 처리율·KR260 네트워크 성능 또는 100MHz 달성을 뜻하지 않습니다.

## 남은 실장치·Qt 검증

- 실제 드라이버와 공유 헤더 동일성 및 aarch64에서의 ABI/빌드 확인.
- KR260에서 open → 초기 STOP → CONFIG/START → poll/read → STOP/판정 read.
- 실제 DMA·FPGA 오류, STOP 지연·실패·격리, 장치 제거, STOP 후 재시작.
- Windows Qt의 바이너리 수신/FSM 구현과 실제 파형·디코딩·기록 연결.
- 실보드 10MHz 연속 무결성 및 성능, 이후 100MHz 지원·측정.
