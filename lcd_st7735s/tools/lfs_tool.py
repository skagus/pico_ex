#!/usr/bin/env python3
"""
LittleFS File Transfer & Management Tool for Raspberry Pi Pico
Usage examples:
    python lfs_tool.py ls
    python lfs_tool.py put local_image.bin /remote_image.bin
    python lfs_tool.py get /remote_file.txt local_file.txt
    python lfs_tool.py cat /remote_file.txt
    python lfs_tool.py rm /remote_file.txt
    python lfs_tool.py mkdir /data
    python lfs_tool.py df
    python lfs_tool.py shell
"""

import sys
import os
import time
import argparse

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    # pico-env.cmd 등의 환경에서 SDK 내장 파이썬이 실행될 때
    # 시스템에 설치된 Python의 site-packages 경로를 자동 탐색하여 추가
    candidate_paths = [
        r"C:\Program Files\Python314\Lib\site-packages",
        r"C:\Program Files\Python313\Lib\site-packages",
        r"C:\Program Files\Python312\Lib\site-packages",
        r"C:\Program Files\Python311\Lib\site-packages",
        os.path.expandvars(r"%LOCALAPPDATA%\Programs\Python\Python314\Lib\site-packages"),
        os.path.expandvars(r"%LOCALAPPDATA%\Programs\Python\Python313\Lib\site-packages"),
        os.path.expandvars(r"%LOCALAPPDATA%\Programs\Python\Python312\Lib\site-packages"),
        os.path.expandvars(r"%LOCALAPPDATA%\Programs\Python\Python311\Lib\site-packages"),
    ]
    for p in candidate_paths:
        if os.path.isdir(p) and p not in sys.path:
            sys.path.append(p)
    try:
        import serial
        import serial.tools.list_ports
    except ImportError:
        print("[Error] 'pyserial' module is not installed.", file=sys.stderr)
        print("Tip: Run with system python or install pyserial:", file=sys.stderr)
        print('  "C:\\Program Files\\Python314\\python.exe" tools/lfs_tool.py <command>', file=sys.stderr)
        print("  or: py -3 tools/lfs_tool.py <command>", file=sys.stderr)
        sys.exit(1)

PROMPT = "lfs:/> "
CHUNK_SIZE = 256
PICO_VID = 0x2E8A

def find_pico_port():
    """연결된 포트 중 Raspberry Pi Pico 또는 첫 번째 USB 직렬 포트를 자동 탐색"""
    ports = list(serial.tools.list_ports.comports())
    if not ports:
        return None

    # 1. VID가 0x2E8A (Raspberry Pi)인 포트 우선 탐색
    for port in ports:
        if port.vid == PICO_VID:
            return port.device

    # 2. 설명에 'Pico' 또는 'Serial'이 포함된 포트 탐색
    for port in ports:
        desc = (port.description or "").lower()
        if "pico" in desc or "usb serial" in desc:
            return port.device

    # 3. 발견된 첫 번째 포트 반환
    return ports[0].device

class LfsClient:
    def __init__(self, port, baudrate=115200, timeout=1.0):
        self.port_name = port
        self.baudrate = baudrate
        self.timeout = timeout
        self.ser = None

    def connect(self):
        try:
            self.ser = serial.Serial(self.port_name, self.baudrate, timeout=self.timeout)
            # DTR 설정으로 연결 안정화
            self.ser.dtr = True
            time.sleep(0.1)
            self.sync_prompt()
            return True
        except Exception as e:
            print(f"[Error] Failed to open port '{self.port_name}': {e}", file=sys.stderr)
            return False

    def close(self):
        if self.ser and self.ser.is_open:
            self.ser.close()

    def sync_prompt(self, timeout=3.0):
        """Pico 셸과 동기화하여 프롬프트 대기 상태 확보"""
        self.ser.reset_input_buffer()
        self.ser.write(b"\r\n")
        self.ser.flush()

        start = time.time()
        buf = b""
        while time.time() - start < timeout:
            if self.ser.in_waiting:
                c = self.ser.read(self.ser.in_waiting)
                buf += c
                if PROMPT.encode() in buf:
                    return True
            time.sleep(0.05)
            self.ser.write(b"\r\n")
            self.ser.flush()
        return False

    def exec_command(self, cmd_str, timeout=5.0):
        """일반 셸 명령어 실행 후 결과 반환"""
        self.ser.reset_input_buffer()
        self.ser.write((cmd_str + "\r\n").encode("utf-8"))
        self.ser.flush()

        start = time.time()
        buf = ""
        while time.time() - start < timeout:
            if self.ser.in_waiting:
                chunk = self.ser.read(self.ser.in_waiting).decode("utf-8", errors="replace")
                buf += chunk
                if PROMPT in buf:
                    break
            time.sleep(0.02)

        # echo된 첫 줄 및 프롬프트 제거
        lines = buf.splitlines()
        clean_lines = []
        skip_first = True
        for line in lines:
            if skip_first and cmd_str in line:
                skip_first = False
                continue
            if PROMPT in line:
                line = line.replace(PROMPT, "")
            if line:
                clean_lines.append(line)
        return "\n".join(clean_lines)

    def put_file(self, local_path, remote_path=None):
        """PC -> Pico 파일 업로드"""
        if not os.path.isfile(local_path):
            print(f"[Error] Local file '{local_path}' does not exist.", file=sys.stderr)
            return False

        file_size = os.path.getsize(local_path)
        if not remote_path:
            remote_path = "/" + os.path.basename(local_path)
        if not remote_path.startswith("/"):
            remote_path = "/" + remote_path

        print(f"[Upload] '{local_path}' -> '{remote_path}' ({file_size:,} bytes)")

        # 1. put 명령어 전송
        self.ser.reset_input_buffer()
        cmd = f"put {remote_path} {file_size}\r\n"
        self.ser.write(cmd.encode("utf-8"))
        self.ser.flush()

        # 2. READY 대기
        start = time.time()
        ready = False
        resp = ""
        while time.time() - start < 3.0:
            if self.ser.in_waiting:
                line = self.ser.readline().decode("utf-8", errors="replace")
                resp += line
                if "READY" in resp:
                    ready = True
                    break
                if "ERROR" in resp:
                    print(f"[Error] Pico rejected put: {resp.strip()}", file=sys.stderr)
                    return False
            time.sleep(0.02)

        if not ready:
            print("[Error] Timeout waiting for READY from Pico.", file=sys.stderr)
            return False

        # 3. 바이너리 데이터 전송 (진행률 표시)
        sent = 0
        t0 = time.time()
        with open(local_path, "rb") as f:
            while sent < file_size:
                chunk = f.read(CHUNK_SIZE)
                if not chunk:
                    break
                self.ser.write(chunk)
                sent += len(chunk)

                # 프로그레스 표시
                percent = (sent / file_size) * 100
                bar_len = 30
                filled = int(bar_len * sent // file_size)
                bar = "=" * filled + "-" * (bar_len - filled)
                sys.stdout.write(f"\r  [{bar}] {percent:5.1f}% ({sent:,}/{file_size:,} B)")
                sys.stdout.flush()

                # 버퍼 과부하 방지 약간의 딜레이
                time.sleep(0.001)

        self.ser.flush()
        duration = max(time.time() - t0, 0.001)
        speed = (sent / 1024.0) / duration
        print(f"\n[Upload] Transfer complete. ({speed:.1f} KB/s)")

        # 4. OK 응답 대기
        start = time.time()
        ok_received = False
        while time.time() - start < 5.0:
            if self.ser.in_waiting:
                line = self.ser.readline().decode("utf-8", errors="replace").strip()
                if line.startswith("OK"):
                    ok_received = True
                    break
                if line.startswith("ERROR"):
                    print(f"[Error] Pico reported write error: {line}", file=sys.stderr)
                    return False
            time.sleep(0.05)

        self.sync_prompt()
        if ok_received:
            print(f"[Success] File uploaded to '{remote_path}'")
            return True
        else:
            print("[Warning] No OK confirmation received from Pico.", file=sys.stderr)
            return False

    def get_file(self, remote_path, local_path=None):
        """Pico -> PC 파일 다운로드"""
        if not remote_path.startswith("/"):
            remote_path = "/" + remote_path
        if not local_path:
            local_path = os.path.basename(remote_path)

        print(f"[Download] '{remote_path}' -> '{local_path}'")

        # 1. get 명령어 전송
        self.ser.reset_input_buffer()
        cmd = f"get {remote_path}\r\n"
        self.ser.write(cmd.encode("utf-8"))
        self.ser.flush()

        # 2. SIZE 헤더 대기
        start = time.time()
        file_size = None
        while time.time() - start < 3.0:
            if self.ser.in_waiting:
                line = self.ser.readline().decode("utf-8", errors="replace").strip()
                if line.startswith("SIZE"):
                    parts = line.split()
                    if len(parts) >= 2:
                        file_size = int(parts[1])
                        break
                elif "ERROR" in line:
                    print(f"[Error] Pico error: {line}", file=sys.stderr)
                    return False
            time.sleep(0.02)

        if file_size is None:
            print("[Error] Timeout waiting for file size from Pico.", file=sys.stderr)
            return False

        print(f"[Download] Receiving {file_size:,} bytes...")

        # 3. 데이터 스트림 수신
        received = 0
        t0 = time.time()
        with open(local_path, "wb") as f:
            while received < file_size:
                to_read = min(CHUNK_SIZE, file_size - received)
                chunk = self.ser.read(to_read)
                if not chunk:
                    if time.time() - start > 5.0:
                        print("\n[Error] Read timeout during download.", file=sys.stderr)
                        return False
                    continue
                f.write(chunk)
                received += len(chunk)
                start = time.time()

                # 프로그레스 표시
                percent = (received / file_size) * 100
                bar_len = 30
                filled = int(bar_len * received // file_size)
                bar = "=" * filled + "-" * (bar_len - filled)
                sys.stdout.write(f"\r  [{bar}] {percent:5.1f}% ({received:,}/{file_size:,} B)")
                sys.stdout.flush()

        duration = max(time.time() - t0, 0.001)
        speed = (received / 1024.0) / duration
        print(f"\n[Download] Complete. ({speed:.1f} KB/s)")

        # 4. OK 및 프롬프트 동기화
        time.sleep(0.1)
        self.sync_prompt()
        print(f"[Success] Saved to '{local_path}'")
        return True

    def interactive_shell(self):
        """대화형 인터랙티브 셸 모드"""
        print("\n--- Entering LittleFS Interactive Shell (Type 'exit' or Ctrl+C to quit) ---")
        self.sync_prompt()
        print(PROMPT, end="", flush=True)

        try:
            while True:
                cmd = input()
                if cmd.strip().lower() in ("exit", "quit"):
                    break
                out = self.exec_command(cmd)
                if out:
                    print(out)
                print(PROMPT, end="", flush=True)
        except (KeyboardInterrupt, EOFError):
            print("\nExiting shell.")

def main():
    parser = argparse.ArgumentParser(description="LittleFS File Transfer & Management Tool for RP2040 Pico")
    parser.add_argument("-p", "--port", default=None, help="Serial port (e.g. COM3, /dev/ttyACM0). Auto-detected if not given.")
    parser.add_argument("-b", "--baud", type=int, default=115200, help="Baud rate (default: 115200)")

    subparsers = parser.add_subparsers(dest="command", help="Sub-commands")

    # ls
    p_ls = subparsers.add_parser("ls", help="List directory contents")
    p_ls.add_argument("path", nargs="?", default="/", help="Directory path (default: /)")

    # put
    p_put = subparsers.add_parser("put", help="Upload local file to Pico")
    p_put.add_argument("local_path", help="Local file path")
    p_put.add_argument("remote_path", nargs="?", default=None, help="Destination path on LittleFS")

    # get
    p_get = subparsers.add_parser("get", help="Download file from Pico")
    p_get.add_argument("remote_path", help="File path on LittleFS")
    p_get.add_argument("local_path", nargs="?", default=None, help="Local destination path")

    # cat
    p_cat = subparsers.add_parser("cat", help="View remote file contents")
    p_cat.add_argument("path", help="File path on LittleFS")

    # rm / del
    p_rm = subparsers.add_parser("rm", aliases=["del"], help="Delete a file or empty directory")
    p_rm.add_argument("path", help="Path to delete")

    # cp
    p_cp = subparsers.add_parser("cp", help="Copy a remote file")
    p_cp.add_argument("src", help="Source file path")
    p_cp.add_argument("dst", help="Destination file path")

    # mv
    p_mv = subparsers.add_parser("mv", help="Move or rename a remote file")
    p_mv.add_argument("src", help="Source path")
    p_mv.add_argument("dst", help="Destination path")

    # mkdir
    p_mkdir = subparsers.add_parser("mkdir", help="Create a directory")
    p_mkdir.add_argument("path", help="Directory path")

    # df
    subparsers.add_parser("df", help="Show filesystem disk space usage")

    # format
    subparsers.add_parser("format", help="Format the LittleFS filesystem")

    # shell
    subparsers.add_parser("shell", help="Enter interactive CDC shell mode")

    args = parser.parse_args()

    # 포트 자동 탐색
    port = args.port or find_pico_port()
    if not port:
        print("[Error] No serial port detected. Please specify with -p/--port (e.g. -p COM3).", file=sys.stderr)
        sys.exit(1)

    print(f"[*] Target Port: {port} (Baud: {args.baud})")
    client = LfsClient(port, args.baud)
    if not client.connect():
        sys.exit(1)

    try:
        if args.command == "ls":
            out = client.exec_command(f"ls {args.path}")
            print(out)
        elif args.command == "put":
            client.put_file(args.local_path, args.remote_path)
        elif args.command == "get":
            client.get_file(args.remote_path, args.local_path)
        elif args.command == "cat":
            out = client.exec_command(f"cat {args.path}")
            print(out)
        elif args.command in ("rm", "del"):
            out = client.exec_command(f"del {args.path}")
            print(out)
        elif args.command == "cp":
            out = client.exec_command(f"cp {args.src} {args.dst}")
            print(out)
        elif args.command == "mv":
            out = client.exec_command(f"mv {args.src} {args.dst}")
            print(out)
        elif args.command == "mkdir":
            out = client.exec_command(f"mkdir {args.path}")
            print(out)
        elif args.command == "df":
            out = client.exec_command("df")
            print(out)
        elif args.command == "format":
            confirm = input("Are you sure you want to format LittleFS flash? (y/N): ")
            if confirm.strip().lower() == "y":
                out = client.exec_command("format")
                print(out)
            else:
                print("Format cancelled.")
        elif args.command == "shell":
            client.interactive_shell()
        else:
            # 기본 동작: help
            parser.print_help()
    finally:
        client.close()

if __name__ == "__main__":
    main()
