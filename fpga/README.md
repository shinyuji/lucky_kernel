# FPGA (logiccap_ip) — 구현과 실행 방법

KR260 로직 분석기의 FPGA 파트 전체다. 8채널을 연속 수집해 64 KiB마다 TLAST를 붙여 AXI DMA로 보내는 IP(`logiccap_ip`), 시험용 testbench, Vivado 스크립트, 보드에 올리는 파일이 들어 있다.

설계 근거 문서: RTL 상세 설계 v1, 인터페이스 명세(2026-11-20), 공용 인터페이스(UAPI) 페이지.

> **아직 한 번도 돌려 보지 않은 코드다.** 이 코드를 만든 환경에는 시뮬레이터와 Vivado가 없었다. 그래서 **1단계 시뮬레이션에서 PASS가 나오는지부터 확인**하고, 오류가 나면 출력 전체를 가져와 고친다.

---

## 0. 폴더 구조

```text
fpga/
├─ rtl/                      IP 소스 (Verilog-2001)
│  ├─ logiccap_ip.v          최상위 (= lc_top). 하위 모듈 연결만
│  ├─ lc_input_sync.v        2-FF 입력 동기화
│  ├─ lc_sample_tick.v       sample_ce 생성 (SAMPLE_DIV)
│  ├─ lc_src_mux.v           외부 입력 / counter8 선택
│  ├─ lc_packer.v            4샘플 → 32bit, BRAM 쓰기, 오버런 검출
│  ├─ lc_bram_pp.v           뱅크 A/B BRAM (읽기 지연 2)
│  ├─ lc_bank_ctrl.v         뱅크 FULL 장부, A↔B 교대
│  ├─ lc_stream_tx.v         BRAM → AXIS, TLAST, CHUNKS_SENT
│  ├─ lc_ctrl_fsm.v          상태 0~5
│  └─ lc_axil_regs.v         AXI4-Lite 레지스터, irq
├─ tb/
│  ├─ tb_logiccap_ip.v       통합 시험 T1~T8 (스스로 PASS/FAIL 판정)
│  └─ tb_lc_sample_tick.v    sample_ce 간격 시험
├─ sim/
│  ├─ run_xsim.bat           Windows + Vivado 시뮬레이터
│  ├─ run_xsim.sh            Linux + Vivado 시뮬레이터
│  ├─ run_iverilog.sh        Icarus Verilog (선택)
│  ├─ wave.tcl               파형 창에 띄울 신호 목록
│  └─ files_rtl.txt          컴파일할 RTL 목록
├─ constr/
│  ├─ logiccap_ooc.xdc       IP 단독 합성용 100 MHz 클록
│  └─ kr260_top.xdc          보드용: din 전압·false_path, Pmod 핀(빈칸)
├─ vivado/
│  ├─ run.bat                Windows에서 아래 스크립트 실행
│  ├─ run.sh / env.sh        Linux·WSL2에서 실행 / Vivado 2026.1 찾기
│  ├─ create_project.tcl     GUI로 열어 볼 RTL 프로젝트
│  ├─ common.tcl             공통 설정 (파트 xck26-sfvc784-2LV-c)
│  ├─ ooc_synth.tcl          IP 단독 합성 → 자원·타이밍 보고서
│  ├─ package_ip.tcl         IP 패키징 → build/ip_repo
│  ├─ build_bd.tcl           KR260 Block Design 생성 (PS + IP + AXI DMA)
│  └─ build_bitstream.tcl    합성·구현·비트스트림·XSA·.bit.bin
└─ board/
   ├─ logiccap.dtsi          Device Tree overlay (xmutil용)
   ├─ shell.json             xmutil용 설정
   └─ regtest.py             드라이버 없이 레지스터 시험 (/dev/mem)
```

빌드 결과물은 모두 `fpga/build/` 아래에 생긴다. Git에는 올리지 않는다(`.gitignore`에 `fpga/build/` 추가).

---

## 1. 준비 — 팀 개발환경 (Jira SCRUM-7)

| 항목 | 값 |
| --- | --- |
| Vivado | **2026.1** (Vitis 2026.1 설치에 포함). KR260(K26) 칩은 2022.1 이상에만 있으므로 2020.2 등 구버전으로는 시뮬레이션만 가능 |
| KR260 보드 파일 | Vivado → Tools → Vivado Store → Boards → "Kria KR260 Robotics Starter Kit" 설치 (4단계 build_bd부터 필요) |
| AXI DMA | **Scatter Gather 모드, S2MM만, Buffer Length 26 bit** (드라이버와 확정) |
| 실행 위치 | Windows(cmd) 또는 WSL2/Linux(bash). 둘 다 같은 Tcl을 쓴다 |

### Vivado 찾는 방법
실행 스크립트가 2026.1을 아래 위치에서 자동으로 찾는다. 찾으면 첫 줄에 `[info] using ...settings64` 가 나온다.

| OS | 찾는 경로 |
| --- | --- |
| Windows | `C:\AMDDesignTools\2026.1\Vivado`, `C:\Xilinx\2026.1\Vivado`, `C:\Xilinx\Vivado\2026.1` (D: 드라이브도) |
| Linux / WSL2 | `/tools/Xilinx/2026.1/Vivado`, `/tools/Xilinx/Vivado/2026.1`, `/opt/Xilinx/...`, `/opt/amd/...`, `~/Xilinx/...` |

다른 곳에 설치돼 있으면 직접 지정한다.

```bat
:: Windows
set VIVADO_SETTINGS=E:\경로\Vivado\settings64.bat
```
```bash
# Linux / WSL2
export LK_VIVADO_SETTINGS=/경로/Vivado/settings64.sh
```

### 명령 대응표
이하 설명은 Windows 명령으로 쓴다. Linux/WSL2에서는 오른쪽 명령을 쓴다. 기준 폴더는 `lucky_kernel/fpga`.

| Windows (cmd) | Linux / WSL2 (bash) |
| --- | --- |
| `cd %USERPROFILE%\Desktop\lucky_kernel\fpga` | `cd <저장소>/fpga` (WSL에서 Windows 폴더면 `/mnt/c/Users/<id>/Desktop/lucky_kernel/fpga`) |
| `sim\run_xsim.bat` | `bash sim/run_xsim.sh` |
| `sim\run_xsim.bat tb_logiccap_ip gui` | `bash sim/run_xsim.sh tb_logiccap_ip gui` (WSL은 WSLg 필요) |
| `vivado\run.bat <단계>` | `bash vivado/run.sh <단계>` |

> WSL2에서 `/mnt/c/...`(Windows 폴더) 위에서 빌드하면 느리다. 오래 걸리면 `cp -r` 로 WSL 홈(`~/lucky_kernel/fpga`)에 복사해서 돌린다.

### Vivado GUI로 보기
```bat
vivado\run.bat create_project
```
`build\logiccap_rtl\logiccap_rtl.xpr` 를 Vivado에서 연다 (RTL 코드·회로도·시뮬레이션 GUI).

---

## 2. 1단계 — 시뮬레이션 (제일 먼저)

### 2.1 통합 시험

```bat
sim\run_xsim.bat
```

정상이면 마지막 줄이 이렇게 나온다.

```text
==== tb_logiccap_ip start (CHUNK = 64 words) ====
T1 reset values / registers
T2 continuous capture, 12 packets, random TREADY
   packets 12, CHUNKS_SENT 12
T3 STOP in IDLE
T4 restart
T5 START / config write while running
T6 overrun (TREADY = 0)
T7 START with bad config
T8 restart after overrun
==== PASS: tb_logiccap_ip all tests passed ====
```

시뮬레이션에서는 청크를 64 word(256 B)로 줄여 빠르게 돈다(`CHUNK_LOG2 = 6`). 보드용 IP는 14(64 KiB)로 고정이다.

| 시험 | 확인하는 것 |
| --- | --- |
| T1 | 리셋값(IP_ID, ABI, CHUNK_BYTES 등), AW/W가 따로 와도 쓰기 되는지, WSTRB 부분 쓰기, 미사용 주소 0 |
| T2 | counter8로 12패킷 연속 수집. 모든 바이트 n == n mod 256, TLAST 위치, TREADY=0일 때 값 유지, STOP 후 TVALID=0, CHUNKS_SENT == 받은 패킷 수 |
| T3 | IDLE에서 STOP → 오류 없음 |
| T4 | 재시작 → 첫 beat 0x03020100, CHUNKS_SENT 0부터 |
| T5 | 수집 중 START·설정 쓰기 → BAD_COMMAND, 수집 계속, 설정 안 바뀜 |
| T6 | TREADY=0(DMA 멈춤) → STATE 5, OVERRUN, irq=1 → STOP → IDLE |
| T7 | CHANNEL_MASK=0x0F로 START → BAD_CONFIG, IDLE 유지 |
| T8 | 오버런 뒤 재시작 → 정상 |

### 2.2 FAIL이 나오면

- `FAIL:`로 시작하는 줄이 무엇이 틀렸는지 말해 준다(시간, 기대값, 실제값).
- `xvlog failed`, `xelab failed` = 문법·연결 오류. 그 위에 나온 `ERROR:` 줄 전체를 복사해 가져오면 된다.
- 콘솔 출력 전체를 그대로 붙여 넣는 게 가장 빠르다.

### 2.3 파형 보기

```bat
sim\run_xsim.bat tb_logiccap_ip gui
```

Vivado 시뮬레이터 창이 열리고 `wave.tcl`에 적힌 신호(state, sample_ce, bram_we, bank, AXIS, AXI-Lite, irq)가 추가된 채로 끝까지 실행된다. 보는 순서 추천:

1. `state`가 0 → 1 → 2 → 3으로 가는 곳 (START)
2. `sample_ce`가 4클록마다 1 (시뮬레이션은 SAMPLE_DIV = 4)
3. `bram_we`가 sample_ce 4번에 1번
4. `bank_done` 뒤 `full`이 01 → 11 → 10 …
5. `tvalid`/`tready`/`tlast` — tready가 0일 때 tdata가 그대로인지

### 2.4 sample_tick 단독 시험 (선택)

```bat
sim\run_xsim.bat tb_lc_sample_tick
```

---

## 3. 2단계 — IP 단독 합성 (자원·타이밍 확인)

```bat
vivado\run.bat ooc_synth
```

보드 파일 없이 된다. 끝나면 `build\` 아래 보고서를 본다.

| 파일 | 볼 것 | 기대 |
| --- | --- | --- |
| `ooc_utilization.rpt` | Block RAM Tile | 32 근처 (64 KiB × 2) |
| `ooc_utilization.rpt` | CLB LUTs / Registers | 수백 개 수준 |
| `ooc_timing.rpt` | WNS | 0 이상 (100 MHz 만족) |
| `ooc_ram.rpt` | `u_bram_pp/mem` | Block RAM으로 추론됐는지 (LUTRAM이면 안 됨) |

---

## 4. 3단계 — IP 패키징

```bat
vivado\run.bat package_ip
```

`build\ip_repo\logiccap_ip\`에 IP가 생긴다. Block Design에서 이 폴더의 상위(`build\ip_repo`)를 IP Repository로 추가하면 `LuckyKernel logiccap_ip`가 보인다.

인터페이스 확인 (Vivado GUI에서 IP를 더블클릭하거나 Block Design에 올려 보면 보임):

| 인터페이스 | 종류 | 클록 |
| --- | --- | --- |
| s_axi | AXI4-Lite slave, 4 KB | aclk |
| m_axis | AXI4-Stream master, 32 bit | aclk |
| irq | interrupt, LEVEL_HIGH | – |
| aresetn | reset, active-low | aclk |
| din[7:0] | 일반 포트 | – |

**유지 언니에게 넘길 것**: `build\ip_repo` 폴더 통째로(또는 4단계 Block Design 프로젝트).

---

## 5. 4단계 — Block Design (PS + IP + AXI DMA)

> Block Design 담당은 팀에서 정한다. 이 스크립트는 인터페이스 명세 그대로 만든 **기준안**이라, 누가 맡든 여기서 시작하면 주소·IRQ·DMA 설정이 맞는다.

```bat
vivado\run.bat build_bd
```

만드는 것:

| 항목 | 설정 |
| --- | --- |
| PS | KR260 보드 프리셋, M_AXI_HPM0_FPD, S_AXI_HP0_FPD, pl_clk0 100 MHz, pl_ps_irq0 |
| logiccap_0 | s_axi @ **0xA000_0000** (4 KB) |
| axi_dma_0 | SG 모드, S2MM만, Buffer Length 26 bit, S_AXI_LITE @ **0xA001_0000** (64 KB) |
| AXIS | logiccap_0/m_axis → axi_dma_0/S_AXIS_S2MM |
| DDR 쪽 | M_AXI_SG, M_AXI_S2MM → SmartConnect → S_AXI_HP0_FPD |
| 인터럽트 | xlconcat: In0 = logiccap irq (**GIC SPI 89**), In1 = DMA s2mm_introut (**SPI 90**) → pl_ps_irq0 |
| 클록·리셋 | 전부 pl_clk0, 같은 proc_sys_reset |
| din | 외부 포트 `din[7:0]` |

끝나면 콘솔에 주소 표가 찍힌다. 그 값을 `board\logiccap.dtsi`와 맞춘다.

GUI로 확인: `build\lk_system\lk_system.xpr`를 Vivado로 열고 Block Design을 본다.

---

## 6. 5단계 — 비트스트림

Pmod 핀(`constr\kr260_top.xdc`)이 아직 빈칸이면 비트스트림 단계에서 "핀 미지정" 오류가 난다. 핀을 정하기 전 레지스터·DMA 시험용으로는 아래처럼 만든다(입력은 counter8 모드로 시험).

```bat
vivado\run.bat build_bitstream allow_unplaced_io
```

핀을 정한 뒤 최종 빌드:

```bat
vivado\run.bat build_bitstream
```

결과 (`build\out\`):

| 파일 | 용도 |
| --- | --- |
| `logiccap.bit` | 비트스트림 |
| `logiccap.bit.bin` | KR260 Ubuntu `xmutil`용 (bootgen 변환) |
| `logiccap.xsa` | 하드웨어 정보 (드라이버·DT 생성 참고용) |
| `timing.rpt` | WNS ≥ 0 확인 |
| `utilization.rpt` | 전체 자원 |

`bootgen`을 못 찾거나 실행이 막히면(학원 PC 보안 정책 등) 보드에서 `python3 bit2bin.py logiccap.bit logiccap.bit.bin` 으로 변환해도 같다. 또는 Vivado 환경이 잡힌 cmd에서 `build\out`으로 가서 직접 실행한다.

```bat
cd build\out
bootgen -arch zynqmp -image logiccap.bif -process_bitstream bin -w on
```

---

## 7. 6단계 — KR260에 올리기 (Ubuntu, xmutil)

### 7.1 파일 복사 (PC → 보드)

```bat
scp build\out\logiccap.bit.bin board\logiccap.dtsi board\shell.json board\regtest.py ubuntu@<보드IP>:~/logiccap/
```

### 7.2 보드에서

```bash
cd ~/logiccap
dtc -@ -O dtb -o logiccap.dtbo logiccap.dtsi        # 경고 몇 개는 괜찮음

sudo mkdir -p /lib/firmware/xilinx/logiccap
sudo cp logiccap.bit.bin logiccap.dtbo shell.json /lib/firmware/xilinx/logiccap/

sudo xmutil listapps                 # logiccap 이 보이면 OK
sudo xmutil unloadapp                # 기존 앱 내리기
sudo xmutil loadapp logiccap         # PL 로드 + DT overlay 적용
```

확인:

```bash
sudo dmesg | tail -20                # fpga manager 오류가 없어야 함
ls /proc/device-tree/axi/            # logiccap@a0000000, dma@a0010000 이 보이면 overlay 적용됨
```

> `dtc`가 없으면 `sudo apt install device-tree-compiler`.

---

## 8. 7단계 — 레지스터 시험 (드라이버 없이)

```bash
sudo python3 regtest.py
```

기대 출력:

```text
logiccap_ip @ 0xA0000000
  [OK ] IP_ID        = 0x4C4B4C41  (expect 0x4C4B4C41)
  [OK ] ABI          = 0x00020000  (expect 0x00020000)
  [OK ] CHUNK_BYTES  = 0x00010000  (expect 0x00010000)
  ACLK_HZ = 100000000
  [OK ] SCRATCH      = 0x12345678  ...
START (counter8, 10 MHz) for 50 ms without DMA ...
  t= 10 ms  STATE=FILL ...
  t= 20 ms  STATE=ERROR ... ERR_FLAGS=0x1
  ...
  after STOP: STATE=IDLE
RESULT: PASS
```

DMA가 돌지 않는 상태라 뱅크 2개(약 13 ms)가 차면 ERROR(오버런)가 나는 게 **정상**이다. 이걸로 확인되는 것은 레지스터 접근, START/STOP, 샘플링·뱅크·오버런 동작이다.

여기까지 되면 FPGA 쪽은 끝이다. 드라이버(유지 언니)가 DMA를 붙이면 실제 데이터가 흐른다.

---

## 9. 8단계 — 드라이버와 함께 시험

드라이버는 신유지 담당(`logiccap.ko`)이다. FPGA 쪽에서 맞춰야 할 것:

| 항목 | FPGA 값 | 드라이버 쪽 |
| --- | --- | --- |
| compatible | (DT에서) `luckykernel,logiccap-1.0` | of_match 테이블과 같아야 함 |
| 레지스터 주소 | 0xA000_0000, 4 KB | `reg` |
| FPGA irq | GIC SPI 89, level-high | `interrupts = <0 89 4>` |
| DMA 채널 | axi_dma_0 S2MM | `dmas = <&axi_dma_0 1>`, `dma-names = "rx"` |
| DMA 길이 | 65,536 B (Buffer Length 26 bit) | 64 KiB 단위 제출 |
| 시험 패턴 | SRC_SEL = 1 → 바이트 n = n mod 256 | `lc_test` 등에서 check 모드 |

드라이버와 함께 첫 시험 순서:

1. `xmutil loadapp logiccap` → `sudo insmod logiccap.ko` → `dmesg`에 probe 성공(IP_ID 확인)
2. counter8 모드로 START → 1 MiB 프레임 몇 개 read → 바이트 n == n mod 256 확인
3. STOP → STATE 0, 재시작 → 데이터 0부터
4. 60초 연속 → 오류 없음, CHUNKS_SENT == dma_done

---

## 10. 문제 해결

| 증상 | 원인 / 해결 |
| --- | --- |
| `xvlog not found` | Vivado `settings64.bat` 경로 확인. 직접 실행 후 다시 |
| 시뮬레이션 `FAIL: timeout waiting for packets` | 데이터가 안 나옴 → 파형에서 state가 FILL/RUN인지, sample_ce, bram_we, send_req 순서로 확인 |
| `FAIL: data 0x... (expected 0x...)` | 바이트 순서·누락. 어느 패킷/beat에서 처음 틀렸는지 보고 그 직전 bank 전환 시점 확인 |
| `FAIL: TDATA/TLAST changed while TREADY=0` | lc_stream_tx FIFO 문제 |
| ooc 보고서에서 BRAM 0개 | `lc_bram_pp`가 LUTRAM/FF로 추론됨 → `ooc_ram.rpt` 확인 |
| WNS < 0 | 타이밍 실패. `ooc_timing.rpt`에서 가장 나쁜 경로(시작/끝 레지스터) 확인 |
| `build_bd`: board files not found | Vivado Store에서 KR260 보드 설치 |
| `part xck26... not available` | 구버전 Vivado. 팀 버전 2026.1로 실행 (`[info] using` 줄 확인) |
| `[warn] Vivado 2026.1 not found` | 설치 경로가 다름 → `VIVADO_SETTINGS` / `LK_VIVADO_SETTINGS` 지정 |
| `build_bd`: apply_bd_automation 오류 | Vivado 버전별 규칙 이름 차이일 수 있음. 오류 줄 전체를 가져와 수정 |
| 비트스트림: NSTD-1 / UCIO-1 | Pmod 핀 미지정. 시험용이면 `allow_unplaced_io`, 최종은 XDC에 핀 입력 |
| `xmutil loadapp` 실패 | 폴더 이름 = dtbo 이름 = `logiccap`인지, `firmware-name`이 `logiccap.bit.bin`인지 |
| regtest에서 IP_ID가 0 또는 0xFFFFFFFF | overlay 미적용(주소 불일치) 또는 PL 미로드. `dmesg`, `/proc/device-tree/axi/` 확인 |
| 보드가 멈춤 (regtest 실행 중) | PL이 안 올라간 상태에서 0xA000_0000 접근. 먼저 `xmutil loadapp` 성공 확인 |

---

## 11. 남은 확인 항목

| # | 항목 | 담당 |
| --- | --- | --- |
| 1 | 시뮬레이션 PASS 확인 (이 코드는 아직 실행 전) | FPGA |
| 2 | Pmod 커넥터·핀 번호 → `constr/kr260_top.xdc` | FPGA |
| 3 | Block Design 최종 담당, 주소·IRQ 번호 확정 → `board/logiccap.dtsi` | FPGA + Driver |
| 4 | DT `clocks = <&zynqmp_clk 71>`(PL0) 확인, DMA 노드를 XSA에서 생성한 것과 비교 | Driver |
| 5 | pl_clk0 실제 주파수 (99.999 MHz 등) → `C_ACLK_HZ` | FPGA |
