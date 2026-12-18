# RP2040 NOR Flash 파일 저장소

최대 8 MiB의 QSPI NOR Flash에 파일을 32개까지 저장합니다. 파일은 단일 이름으로 조회하며, 이름은 UTF-8 기준 1~19바이트입니다. 파일 생성 후에는 읽기만 가능하고 전체 초기화는 FORMAT으로 수행합니다.

## UF2 빌드와 다운로드

Windows에서 GNU Make와 기본 개발 도구 경로 `D:\etc\pico`를 사용합니다. Makefile은 Pico SDK의 MinGW Makefiles 빌드를 설정하며, 기본 `pico` 보드의 산출물은 `build-make/pico/rp1_fsto.uf2`입니다.

```powershell
make
```

`PICO_TOOLS`, `PICO_BOARD`, `BUILD_DIR`, `JOBS`는 `make` 명령줄에서 지정할 수 있습니다. `make clean`은 해당 구성의 빌드 산출물을 정리합니다.

QSPI NOR Flash가 탑재된 RP2040 보드를 BOOTSEL 모드로 USB에 연결한 뒤 다음 명령으로 UF2를 빌드하고 기록합니다. `picotool`이 기록된 내용을 검증하고 펌웨어 실행을 요청합니다.

```powershell
make flash
```

CMSIS-DAP SWD 프로브로 다운로드하려면 `.\flash.ps1 -Elf .\build-make\pico\rp1_fsto.elf`를 실행합니다. 펌웨어 이미지는 소거 경계가 정렬된 512 KiB 예약 구역 안에 배치됩니다.

## 시리얼 연결

| 인터페이스 | 기본 설정 | 용도 |
| --- | --- | --- |
| USB CDC 0 | Main data, 인터페이스 0/1, MI_00 | 파일 전송 |
| USB CDC 1 | Debug, 인터페이스 2/3, MI_02 | 상태 조회, 로그, 진단 |

Windows에서는 `py -m serial.tools.list_ports -v`와 장치 관리자의 하드웨어 ID에서 `VID_CAFE&PID_4021`에 해당하는 두 COM 포트를 확인합니다. 파일 전송 도구는 `MI_00`에, 디버그 터미널은 `MI_02`에 연결합니다. USB CDC 통신을 시작하려면 포트를 연 프로그램에서 DTR을 올립니다. `CAFE:4021`은 개발용 USB 식별자입니다.

두 COM 포트가 안 보이면 보드를 BOOTSEL 모드로 연결해 `picotool info`로 감지 여부를 확인합니다. BOOTSEL이 감지되면 `make flash` 후 애플리케이션 모드에서 두 COM 포트를 다시 확인합니다. BOOTSEL도 감지되지 않으면 데이터 전송이 되는 USB 케이블로 PC에 직접 연결해 확인합니다.

```powershell
py -m pip install pyserial
py nor_fs_host.py --port COM12 ping
py nor_fs_host.py --port COM12 mount 0615
py nor_fs_host.py --port COM12 list
py nor_fs_host.py --port COM12 put local.bin --name remote.bin
py nor_fs_host.py --port COM12 get remote.bin --output downloaded.bin
py nor_fs_host.py --port COM12 format 4827 --yes
py nor_fs_host.py --port COM12 mount 4827
```

### Debug CLI

초기 키는 `0615`입니다. FORMAT은 마운트 여부와 관계없이 실행할 수 있습니다. 파일과 기존 키를 소거하고 새 키를 Flash에 저장합니다. 이후 마운트에는 재부팅 후에도 새 키를 사용합니다. 키는 공백을 제외한 인쇄 가능 ASCII 문자(`0x21`~`0x7E`) 1~32개입니다.

Debug CLI를 잠금 해제하려면 Debug 포트에서 `mount <key>`를 입력합니다. 성공하면 `OK`와 프롬프트가 표시됩니다. `format DEADBEEF <new_key>`와 `bootsel`은 부팅 직후에도 사용할 수 있습니다. 포트를 닫았다 다시 열어도 마운트와 잠금 해제 상태는 재부팅까지 유지됩니다.

| 명령 | 기능 |
| --- | --- |
| `mount <key>` | 부팅 후 파일시스템 마운트 및 CLI 잠금 해제 |
| `help` | 명령 목록 표시 |
| `stat` | Flash 크기, 마운트 상태와 사용량 표시 |
| `stat <파일명>` | 파일 크기, CRC32, Flash 오프셋 표시 |
| `list` | 파일 목록 표시 |
| `cat <파일명>` | 파일 내용을 저장된 바이트 그대로 출력한 뒤 상태 표시 |
| `format DEADBEEF <new_key>` | 파일시스템 영역 소거 및 새 마운트 키 설정 |
| `bootsel` | 마운트와 관계없이 USB BOOTSEL 모드로 재시작 |

터미널에서 줄 끝은 CR 또는 LF를 사용합니다. Main data 포트의 파일 명령은 초기 마운트가 끝난 뒤 사용할 수 있습니다.

## Flash 배치와 복구

| 물리 오프셋 | 내용 |
| --- | --- |
| `0x000000–0x07FFFF` | 펌웨어 예약 영역 |
| `0x080000–0x080FFF` | 4 KiB 메타데이터 섹터 |
| `0x081000`부터 감지한 Flash 끝까지 | 파일 데이터 영역, 최대 7,860,224바이트 |

펌웨어는 JEDEC 용량 코드로 Flash 크기를 확인합니다. 512 KiB 펌웨어 구역 이후부터 실제 Flash 끝까지 사용하며, 최대 사용 오프셋은 8 MiB입니다. 2 MiB Flash에서는 데이터에 1,568,768바이트를 사용할 수 있습니다. Flash는 4 KiB 섹터 소거와 256바이트 페이지 프로그램을 지원해야 합니다. 메타데이터 본문과 커밋 바이트를 단계적으로 기록하므로 동일 페이지에 대한 추가 프로그램을 허용하는 부품이 필요합니다. FORMAT은 메타데이터 섹터와 데이터 영역을 순차 소거합니다.

40바이트 메타데이터 엔트리는 `name[20]`, `data_offset:u32`, `size:u32`, `data_crc32:u32`, `meta_crc32:u32`, 예약 3바이트, `state:u8` 순입니다. 주소는 파일시스템 파티션 기준이며 정수는 little-endian입니다. 메타데이터 CRC는 처음 32바이트에 적용합니다. 초기값은 모두 `0xFF`이며 커밋 시 마지막 바이트에 `0x5A`를 기록합니다.

마운트할 때 메타데이터와 주소 범위를 검사하고 유효한 이후 슬롯도 찾아냅니다. 기록 흔적이 있는 미커밋 슬롯은 소모 처리되고, 커밋된 데이터 끝 이후에 기록 흔적이 있으면 마지막으로 변경된 페이지 다음부터 파일을 배치합니다. 파일의 데이터 CRC32는 끝까지 읽을 때 검사합니다.

FORMAT은 메타데이터 섹터의 마지막 페이지에 다음 46바이트 헤더를 기록합니다. 수치 필드는 little-endian입니다.

| 오프셋 | 필드 | 내용 |
| --- | --- | --- |
| 0 | Magic (4바이트) | ASCII `SNFS` |
| 4 | 포맷 버전 (2바이트) | `1` |
| 6 | 볼륨 크기 (4바이트) | 메타데이터 섹터를 포함한 파일시스템 파티션 크기(바이트) |
| 10 | 마운트 키 (32바이트) | 짧은 키의 남은 공간은 `0x00`으로 채움 |
| 42 | CRC32 (4바이트) | 헤더의 처음 42바이트에 적용 |

마운트할 때 Magic, 포맷 버전, 볼륨 크기, CRC32를 검사합니다. 기존 8바이트 키 레코드가 있는 볼륨도 기존 키로 마운트할 수 있습니다. FORMAT 도중 전원이 차단되어 헤더가 불완전하면 FORMAT을 다시 실행할 수 있습니다.

## 전송 규격

`AA 55 | CMD:u8 | LEN:u16 | PAYLOAD[LEN] | CRC32:u32` 형식입니다. CRC32는 IEEE 802.3 방식으로 CMD, LEN, PAYLOAD에 적용하고, 다중 바이트 값은 little-endian입니다. 응답의 CMD는 `0x7F`이며 페이로드는 요청 CMD 1바이트, 상태 1바이트, 아래의 응답 데이터 순입니다. 파일명 필드는 NUL로 패딩한 20바이트입니다.

| CMD | 요청 데이터 | 성공 응답 데이터 |
| --- | --- | --- |
| `01 PING` | 없음 | 없음 |
| `02 LIST` | 없음 | 파일 개수 `u8`, 반복 `name[20], size:u32, crc32:u32` |
| `03 PUT_BEGIN` | `name[20], size:u32` | 없음 |
| `04 PUT_DATA` | `seq:u16, data[1..1024]` | `seq:u16` |
| `05 PUT_END` | 없음 | `size:u32, crc32:u32` |
| `06 GET_BEGIN` | `name[20]` | `size:u32, crc32:u32` |
| `07 GET_DATA` | `seq:u16, req_len:u16` (1~1024) | `seq:u16, data[0..1024]` |
| `08 GET_END` | 없음 | `read_bytes:u32, running_crc32:u32` |
| `09 FORMAT` | `0xDEADBEEF:u32, new_key[1..32]` | 없음 |
| `0A MOUNT` | `key[1..32]` | 없음 |

전송할 때는 키의 실제 ASCII 바이트만 보내며, NUL이나 패딩을 붙이지 않습니다. MOUNT는 이미 마운트된 경우에도 현재 키를 검사합니다. 키가 맞고 읽기나 쓰기가 없으면 `OK`를 반환합니다.

상태 값 0~11은 순서대로 `OK, IO, ARG, NOT_MOUNTED, BUSY, EXISTS, NOT_FOUND, FULL, CRC, SIZE, SEQUENCE, FRAME`입니다. 각 인터페이스는 한 번에 한 요청을 전송하고 응답을 기다립니다. 시퀀스는 0에서 시작합니다. 동일 요청을 재전송하면 직전 성공 응답을 재사용합니다. 각 포트는 독립 세션을 사용하며, 장치 전체에서 한 번에 하나의 쓰기만 허용합니다. 활성 읽기 또는 쓰기가 있는 동안 FORMAT과 수동 mount는 BUSY를 반환합니다. 응답이 오지 않는 전송은 약 30초 후 세션이 해제됩니다.

## 모의 NOR 검증

호스트용 GCC로 다음을 실행합니다.

```powershell
New-Item -ItemType Directory -Force build | Out-Null
gcc -std=c11 -Wall -Wextra -Werror -Isrc tests/test_nor.c src/simple_nor_fs.c src/nor_protocol.c -o build/test_nor.exe
.\build\test_nor.exe
```

데이터·메타데이터·커밋 기록 중단, 재마운트, CRC 오류, 파일 슬롯 상한, 데이터 전송 중 포맷·마운트 차단 및 중복 프레임 재응답을 검증합니다.
