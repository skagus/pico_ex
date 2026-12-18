#!/usr/bin/env python3
"""RP2040 USB CDC 데이터 포트 파일 전송."""

import argparse
import os
from pathlib import Path
import struct
import sys
import tempfile
import time
import zlib

SOF = b"\xaa\x55"
PING, LIST, PUT_BEGIN, PUT_DATA, PUT_END, GET_BEGIN, GET_DATA, GET_END, FORMAT, MOUNT = range(1, 11)
RSP = 0x7F
NAME_SIZE = 20
KEY_SIZE = 32
CHUNK = 1024
MAX_RESPONSE = CHUNK + 4
FORMAT_MAGIC = 0xDEADBEEF
FRAME_ERROR = 11
STATUS = (
    "OK", "IO", "ARG", "NOT_MOUNTED", "BUSY", "EXISTS", "NOT_FOUND", "FULL",
    "CRC", "SIZE", "SEQUENCE", "FRAME",
)


class ProtocolError(Exception):
    pass


def make_frame(cmd, payload):
    body = struct.pack("<BH", cmd, len(payload)) + payload
    return SOF + body + struct.pack("<I", zlib.crc32(body))


def file_name(name):
    raw = name.encode("utf-8")
    if not 1 <= len(raw) < NAME_SIZE or any(
        ch < 32 or ch in (47, 92, 127) for ch in raw
    ):
        raise ProtocolError("파일명은 UTF-8 기준 1~19바이트이며 경로 구분자와 제어 문자를 사용할 수 없습니다.")
    return raw.ljust(NAME_SIZE, b"\0")


def mount_key(text):
    if not 1 <= len(text) <= KEY_SIZE or any(not 0x21 <= ord(ch) <= 0x7E for ch in text):
        raise ProtocolError(f"키는 공백을 제외한 인쇄 가능 ASCII 문자 1~{KEY_SIZE}개여야 합니다.")
    return text.encode("ascii")


class Client:
    def __init__(self, port, timeout):
        self.port = port
        self.timeout = timeout
        self.rx = bytearray()

    def response(self, cmd, deadline):
        while time.monotonic() < deadline:
            start = self.rx.find(SOF)
            if start == -1:
                self.rx[:] = b"\xaa" if self.rx.endswith(b"\xaa") else b""
            elif start:
                del self.rx[:start]
            if len(self.rx) >= 5:
                length = struct.unpack_from("<H", self.rx, 3)[0]
                if not 2 <= length <= MAX_RESPONSE:
                    del self.rx[0]
                    continue
                end = length + 9
                if len(self.rx) >= end:
                    body = self.rx[2:end - 4]
                    check = struct.unpack_from("<I", self.rx, end - 4)[0]
                    if zlib.crc32(body) != check:
                        del self.rx[0]
                        continue
                    del self.rx[:end]
                    if body[0] == RSP and body[3] == cmd:
                        return body[4], bytes(body[5:])
                    continue
            self.rx.extend(self.port.read(min(2048, self.port.in_waiting or 1)))
        raise TimeoutError

    def request(self, cmd, payload=b"", timeout=None, accept=None, attempts=3):
        frame = make_frame(cmd, payload)
        for attempt in range(attempts):
            if attempt:
                self.rx.clear()
            self.port.write(frame)
            deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
            try:
                while True:
                    status, data = self.response(cmd, deadline)
                    if status == FRAME_ERROR:
                        break
                    if status:
                        label = STATUS[status] if status < len(STATUS) else str(status)
                        raise ProtocolError(f"장치 응답 {label} (명령 0x{cmd:02X})")
                    if accept is None or accept(data):
                        return data
            except TimeoutError:
                continue
        raise ProtocolError(f"장치 응답 시간이 초과됐습니다 (명령 0x{cmd:02X}).")

    def mount(self, key):
        self.request(MOUNT, mount_key(key))

    def format(self, new_key):
        payload = struct.pack("<I", FORMAT_MAGIC) + mount_key(new_key)
        self.request(FORMAT, payload, timeout=900, attempts=1)

    def list_files(self):
        data = self.request(LIST)
        if not data or len(data) != 1 + data[0] * 28 or data[0] > 32:
            raise ProtocolError("LIST 응답 길이가 잘못되었습니다.")
        for name, size, crc in struct.iter_unpack("<20sII", data[1:]):
            label = name.split(b"\0", 1)[0].decode("utf-8", errors="replace")
            print(f"{label}\t{size}\t{crc:08X}")

    def put(self, local, remote):
        with local.open("rb") as source:
            total = os.fstat(source.fileno()).st_size
            if total > 8 * 1024 * 1024:
                raise ProtocolError("파일 크기가 8 MiB를 초과합니다.")
            self.request(PUT_BEGIN, file_name(remote) + struct.pack("<I", total))
            sent = crc = seq = 0
            while sent < total:
                chunk = source.read(min(CHUNK, total - sent))
                if not chunk:
                    raise ProtocolError("전송 중 로컬 파일 크기가 줄었습니다.")
                token = struct.pack("<H", seq)
                self.request(PUT_DATA, token + chunk, accept=lambda ack: ack == token)
                sent += len(chunk)
                seq = (seq + 1) & 0xFFFF
                crc = zlib.crc32(chunk, crc)
            if source.read(1):
                raise ProtocolError("전송 중 로컬 파일 크기가 늘었습니다.")
            final = self.request(PUT_END)
            if final != struct.pack("<II", sent, crc):
                raise ProtocolError("업로드 크기 또는 CRC32가 일치하지 않습니다.")
        print(f"{remote}\t{sent}\t{crc:08X}")

    def get(self, remote, local):
        if local.exists():
            raise FileExistsError(f"출력 파일이 이미 있습니다. {local}")
        meta = self.request(GET_BEGIN, file_name(remote))
        if len(meta) != 8:
            raise ProtocolError("GET_BEGIN 응답 길이가 잘못되었습니다.")
        total, expected = struct.unpack("<II", meta)
        if total > 8 * 1024 * 1024:
            raise ProtocolError("장치가 보낸 파일 크기가 범위를 초과합니다.")
        temp = None
        try:
            with tempfile.NamedTemporaryFile(
                dir=local.parent, prefix=".nor-", suffix=".part", delete=False
            ) as output:
                temp = Path(output.name)
                read = crc = seq = 0
                while read < total:
                    length = min(CHUNK, total - read)
                    token = struct.pack("<H", seq)
                    data = self.request(
                        GET_DATA, token + struct.pack("<H", length),
                        accept=lambda reply: reply[:2] == token,
                    )
                    chunk = data[2:]
                    if not 0 < len(chunk) <= length:
                        raise ProtocolError("GET_DATA 응답 길이가 잘못되었습니다.")
                    output.write(chunk)
                    crc = zlib.crc32(chunk, crc)
                    read += len(chunk)
                    seq = (seq + 1) & 0xFFFF
                final = self.request(GET_END)
                if final != struct.pack("<II", read, crc) or crc != expected:
                    raise ProtocolError("다운로드 크기 또는 CRC32가 일치하지 않습니다.")
            if os.name == "nt":
                temp.rename(local)
            else:
                os.link(temp, local)
        finally:
            if temp is not None:
                temp.unlink(missing_ok=True)
        print(f"{local}\t{read}\t{crc:08X}")


def main():
    parser = argparse.ArgumentParser(description="RP2040 NOR Flash 파일 전송")
    parser.add_argument("--port", required=True, help="USB CDC Main data 포트")
    parser.add_argument("--timeout", type=float, default=2.0, help="일반 응답 대기 시간(초)")
    subs = parser.add_subparsers(dest="command", required=True)
    subs.add_parser("ping")
    mount = subs.add_parser("mount", help="키로 Flash 파일시스템 마운트")
    mount.add_argument("key", help="마운트 키")
    subs.add_parser("list")
    fmt = subs.add_parser("format", help="Flash 파일시스템 전체 소거")
    fmt.add_argument("new_key", help="포맷 후 사용할 마운트 키")
    fmt.add_argument("--yes", required=True, action="store_true", help="전체 소거 확인")
    put = subs.add_parser("put")
    put.add_argument("local", type=Path)
    put.add_argument("--name")
    get = subs.add_parser("get")
    get.add_argument("name")
    get.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout은 양수여야 합니다.")
    try:
        import serial

        with serial.Serial(args.port, timeout=0.05, write_timeout=args.timeout) as port:
            client = Client(port, args.timeout)
            client.request(PING)
            if args.command == "ping":
                print("OK")
            elif args.command == "mount":
                client.mount(args.key)
                print("OK")
            elif args.command == "list":
                client.list_files()
            elif args.command == "format":
                client.format(args.new_key)
                print("OK")
            elif args.command == "put":
                client.put(args.local, args.name or args.local.name)
            elif args.command == "get":
                file_name(args.name)
                client.get(args.name, args.output or Path(args.name))
    except (ImportError, OSError, ProtocolError, ValueError) as exc:
        print(f"오류. {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
