# 8MB SPI NOR Flash 파일시스템 및 USB CDC 파일 전송 설계
## 1. 파일시스템 컨셉 설계
### 요구사항 요약
-	플랫 구조(Flat Namespace): 폴더/디렉터리 계층 없이 모든 파일을 루트 단일 영역에 관리합니다.
-	쓰기 전용(Write-Once) & Append/삭제 없음: 한 번 기록된 파일은 수정·삭제·확장하지 않으며, 용량이 부족해지면 전체 포맷(erase)으로 초기화합니다.
-	대상 매체: 내장 Flash 이용.
-	최대 파일 수: 32개.
-	전원 차단 내성: 메타데이터 무결성(meta_crc32), 데이터 무결성(data_crc32), 커밋 마커(state = 0x5A), 미커밋 데이터 영역 스킵 복구를 적용합니다.
### 물리 메모리 레이아웃
-	메타데이터 섹터 : 사용가능한 첫 sector.(4KB)
-	40바이트 고정 엔트리 × 최대 32개 = 1,280바이트 사용, 나머지 영역은 예비 공간(0xFF)으로 둡니다.
-	데이터 영역 : 이후 남은 공간.
-	첫 섹터(meta) 다음 sector부터 순차적으로 파일 페이로드를 기록합니다.
### 전원 차단 복구 전략
1.	기록 순서 강제: 파일 데이터 기록 → 메타데이터 본문 기록 → 마지막에 state = 0x5A 커밋 바이트 기록 순서를 따릅니다.
2.	마운트 시 메타데이터 검증: state == 0x5A이고 meta_crc32가 일치하는 엔트리까지만 유효 파일로 인정합니다.
3.	미커밋 잔여 데이터 건너뛰기: 마지막 유효 파일 끝 주소(last_committed_end) 이후부터 플래시 끝까지 0xFF가 아닌 바이트를 탐색하고, 해당 바이트가 속한 256B 페이지의 다음 페이지 경계로 next_data_addr를 정렬해 1 -> 0 플래시 특성으로 인한 덮어쓰기 손상을 방지합니다.

## 2. 파일시스템 C 구현 요약 (simple_nor_fs.h / simple_nor_fs.c)
### 주요 API
-	fs_mount(ctx, key): 키 검증, 메타데이터 스캔, meta_crc32 검증, next_data_addr 복원 및 256-엔트리 CRC32 테이블 초기화.
-	fs_format(ctx, new_key): 파일시스템 영역을 4KB 섹터 단위로 소거하고 메타데이터 섹터 마지막 페이지에 46바이트 헤더를 기록합니다. 헤더는 Magic(`SNFS`, 4B), 포맷 버전(2B), 볼륨 크기(4B), 키(32B), 헤더 CRC32(4B) 순입니다.
-	fs_fopen_write(ctx, fp, name) / fs_fwrite(fp, buf, len) / fs_fclose(fp):
-	256B 스테이징 버퍼(stage_buf)를 활용해 작은 청크 쓰기를 모아서 처리하고, 페이지 경계 래핑을 방지하도록 분할 기록합니다.
-	스트리밍 누적 CRC32와 크기를 계산한 뒤 fs_fclose()에서 메타데이터와 0x5A 커밋 마커를 기록합니다.
-	fs_fopen_read(ctx, fp, name) / fs_fread(fp, buf, buf_size, out_read) / fs_fclose_read(fp):
-	청크 단위 스트리밍 읽기를 수행하며 누적 CRC32를 계산하고, 끝까지 읽은 경우 expected_crc와 대조해 FS_ERR_CRC 여부를 반환합니다.
-	fs_read_file(...) / fs_stat(...): 원샷 읽기 및 파일 메타데이터 조회.

## 3. USB CDC 파일 전송 프로토콜
### USB CDC 포트 구성
-	USB CDC: USB 전송 계층이 패킷 CRC, 재전송, 버퍼 기반 흐름 제어를 담당하고 전송 속도가 빠르므로 프로토콜 오버헤드를 줄일 수 있으나, 바이트 스트림 경계 구분을 위한 프레이밍과 종단 간(End-to-End) CRC32 검증은 유지하는 것이 안전합니다.
- USB CDC Main data는 바이너리 파일 전송에 사용하고, Debug는 로그와 CLI에 사용합니다. 두 포트가 사용하는 Flash 접근은 fs_lock / fs_unlock 및 write_busy로 직렬화합니다.
### 바이너리 프레임 구조
-	SOF (2B): 0xAA, 0x55
-	CMD (1B): 명령 코드
-	0x01 PING
-	0x02 LIST
-	0x03 PUT_BEGIN (name[20] + total_size(4B))
-	0x04 PUT_DATA (seq(2B) + data[N]) — 중복 seq 재수신 시 재기록 없이 ACK 재응답
-	0x05 PUT_END — fs_fclose() 후 final_size(4B) + final_crc32(4B) 반환
-	0x06 GET_BEGIN (name[20]) — fs_fopen_read() 후 total_size(4B) + expected_crc32(4B) 반환
-	0x07 GET_DATA (seq(2B) + req_len(2B)) — fs_fread() 후 seq(2B) + data[M] 반환
-	0x08 GET_END — fs_fclose_read() 후 read_bytes(4B) + running_crc32(4B) 반환
-	0x09 FORMAT (magic(4B) = 0xDEADBEEF + new_key(ASCII 1~32B))
-	0x0A MOUNT (key(ASCII 1~32B), 초기값 `0615`)
-	0x7F RSP (req_cmd(1B) + status(1B) + payload...)
-	LEN (2B, little-endian): 페이로드 길이
-	PAYLOAD (LEN B)
-	CRC32 (4B, little-endian): CMD + LEN + PAYLOAD에 대한 IEEE 802.3 CRC32
### Python 호스트 툴 (nor_fs_host.py)
-	pyserial 기반으로 --port에 지정된 USB CDC Main data 포트에 접속해 ping, mount <key>, list, format, put, get 명령을 수행하고 전송 전후 CRC32를 검증합니다.

## 4. 개발환경
### HW 플랫폼
- rp2040,
- 기존 src/ 위치의 sched.c, sched.h, switch.S (stackful cooperative scheduler) 사용, 필요한 경우, 수정 가능.
- command line 다운로드 (not UMS)
- 개발툴 위치  D:\etc\pico\
- Makefile project 생성할 것.
- rp2040 출력은 uf2

### 디버그 지원
- USB CDC 포트 2개를 사용합니다. CDC 0은 Main data 통신용이고, CDC 1은 Debug 로그와 CLI용입니다.
- Debug CDC CLI에서 `stat`, `list`, `format DEADBEEF <new_key>`, `cat <파일명>`을 지원합니다.
- 부팅 후 Debug CDC에서 `mount <key>`를 실행해 파일시스템을 마운트하고 CLI를 잠금 해제합니다. 초기 키는 `0615`이며, 포맷 후에는 새 키를 사용합니다. `format DEADBEEF <new_key>`와 `bootsel`은 부팅 직후에도 사용할 수 있습니다. 포트를 닫아도 재부팅 전까지 잠금 해제 상태를 유지합니다.
