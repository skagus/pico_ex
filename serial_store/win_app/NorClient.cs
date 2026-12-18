using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Ports;
using System.Linq;
using System.Text;

namespace NorExplorer
{
    internal sealed class DeviceFile
    {
        public readonly byte[] WireName;
        public readonly string Name;
        public readonly uint Size;
        public readonly uint Crc;

        public DeviceFile(byte[] name, uint size, uint crc)
        {
            WireName = name;
            int end = Array.IndexOf(name, (byte)0);
            Name = Encoding.UTF8.GetString(name, 0, end < 0 ? name.Length : end);
            Size = size;
            Crc = crc;
        }
    }

    internal sealed class DeviceException : IOException
    {
        public readonly byte Status;

        public DeviceException(byte status, string message) : base(message)
        {
            Status = status;
        }
    }

    internal sealed class NorClient : IDisposable
    {
        private enum Command : byte
        {
            Ping = 1, List, PutBegin, PutData, PutEnd, GetBegin, GetData, GetEnd, Format, Mount
        }

        private const int NameSize = 20;
        private const int ChunkSize = 1024;
        private const int MaxSize = 8 * 1024 * 1024;
        private static readonly byte[] Empty = new byte[0];
        private static readonly string[] StatusNames =
        {
            "OK", "IO", "ARG", "NOT_MOUNTED", "BUSY", "EXISTS", "NOT_FOUND",
            "FULL", "CRC", "SIZE", "SEQUENCE", "FRAME"
        };
        private static readonly uint[] CrcTable = CreateCrcTable();
        private readonly List<byte> received = new List<byte>();
        private readonly byte[] readBuffer = new byte[2048];
        private readonly IDisposable connection;
        private readonly Stream transport;

        public bool TransferPending { get; private set; }

        public NorClient(string portName)
        {
            var port = new SerialPort(portName, 115200)
            {
                DtrEnable = true,
                ReadTimeout = 50,
                WriteTimeout = 2000
            };
            try
            {
                port.Open();
                connection = port;
                transport = port.BaseStream;
                Request(Command.Ping);
            }
            catch
            {
                port.Dispose();
                throw;
            }
        }

        internal NorClient(Stream transport)
        {
            connection = this.transport = transport;
        }

        public void Dispose()
        {
            connection.Dispose();
        }

        public static byte[] EncodeKey(string key)
        {
            if (key.Length < 1 || key.Length > 32 || key.Any(c => c < 0x21 || c > 0x7e))
                throw new ArgumentException("키는 공백을 제외한 인쇄 가능 ASCII 문자 1~32개여야 합니다.");
            return Encoding.ASCII.GetBytes(key);
        }

        public void Mount(byte[] key)
        {
            Request(Command.Mount, key);
        }

        public void Format(byte[] key)
        {
            byte[] payload = new byte[4 + key.Length];
            WriteUInt(payload, 0, 0xdeadbeef, 4);
            key.CopyTo(payload, 4);
            Request(Command.Format, payload, 900000, 1);
        }

        public DeviceFile[] ListFiles()
        {
            byte[] data = Request(Command.List);
            if (data.Length == 0 || data[0] > 32 || data.Length != 1 + data[0] * 28)
                throw new IOException("파일 목록 응답 길이가 잘못되었습니다.");

            var files = new DeviceFile[data[0]];
            for (int i = 0; i < files.Length; i++)
            {
                int offset = 1 + i * 28;
                var name = new byte[NameSize];
                Buffer.BlockCopy(data, offset, name, 0, NameSize);
                files[i] = new DeviceFile(name, ReadUInt(data, offset + 20, 4), ReadUInt(data, offset + 24, 4));
            }
            return files;
        }

        public void Put(string path)
        {
            var name = new UTF8Encoding(false, true).GetBytes(Path.GetFileName(path));
            if (name.Length < 1 || name.Length >= NameSize ||
                name.Any(c => c < 32 || c == 47 || c == 92 || c == 127))
                throw new IOException("장치 파일명은 UTF-8 기준 1~19바이트여야 하며 경로 구분자와 제어 문자를 사용할 수 없습니다.");

            using (var source = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                if (source.Length > MaxSize)
                    throw new IOException("파일 크기가 8 MiB를 초과합니다.");
                uint size = (uint)source.Length;
                var begin = new byte[NameSize + 4];
                name.CopyTo(begin, 0);
                WriteUInt(begin, NameSize, size, 4);
                Request(Command.PutBegin, begin);
                TransferPending = true;

                uint crc = uint.MaxValue;
                for (uint offset = 0, sequence = 0; offset < size; sequence++)
                {
                    int length = (int)Math.Min(ChunkSize, size - offset);
                    var payload = new byte[length + 2];
                    int filled = 0;
                    while (filled < length)
                    {
                        int read = source.Read(payload, filled + 2, length - filled);
                        if (read == 0)
                            throw new IOException("전송 중 로컬 파일 크기가 줄었습니다.");
                        filled += read;
                    }
                    WriteUInt(payload, 0, sequence, 2);
                    Request(Command.PutData, payload, accept: reply =>
                        reply.Length == 2 && ReadUInt(reply, 0, 2) == sequence);
                    crc = UpdateCrc(crc, payload, 2, length);
                    offset += (uint)length;
                }
                if (source.ReadByte() != -1)
                    throw new IOException("전송 중 로컬 파일 크기가 늘었습니다.");
                byte[] result = Request(Command.PutEnd);
                TransferPending = false;
                VerifyTransfer(result, size, ~crc);
            }
        }

        public void Get(DeviceFile file, string destination)
        {
            if (File.Exists(destination))
                throw new IOException("같은 이름의 파일이 이미 있습니다. " + destination);
            string temp = Path.Combine(Path.GetDirectoryName(destination), ".nor-" + Guid.NewGuid().ToString("N") + ".part");
            try
            {
                using (var output = new FileStream(temp, FileMode.CreateNew, FileAccess.Write))
                    Get(file, output);
                File.Move(temp, destination);
            }
            finally
            {
                File.Delete(temp);
            }
        }

        public void Get(DeviceFile file, Stream output)
        {
            byte[] info = Request(Command.GetBegin, file.WireName);
            TransferPending = true;
            VerifyTransfer(info, file.Size, file.Crc);
            if (file.Size > MaxSize)
                throw new IOException("장치가 보낸 파일 크기가 범위를 초과합니다.");

            uint crc = uint.MaxValue;
            for (uint offset = 0, sequence = 0; offset < file.Size; sequence++)
            {
                uint length = Math.Min(ChunkSize, file.Size - offset);
                var payload = new byte[4];
                WriteUInt(payload, 0, sequence, 2);
                WriteUInt(payload, 2, length, 2);
                byte[] reply = Request(Command.GetData, payload, accept: data =>
                    data.Length >= 2 && ReadUInt(data, 0, 2) == sequence);
                if (reply.Length != length + 2)
                    throw new IOException("다운로드 블록 길이가 잘못되었습니다.");
                output.Write(reply, 2, (int)length);
                crc = UpdateCrc(crc, reply, 2, (int)length);
                offset += length;
            }
            byte[] result = Request(Command.GetEnd);
            TransferPending = false;
            VerifyTransfer(result, file.Size, file.Crc);
            if (~crc != file.Crc)
                throw new IOException("다운로드 CRC32가 일치하지 않습니다.");
        }

        private static void VerifyTransfer(byte[] reply, uint size, uint crc)
        {
            if (reply.Length != 8 || ReadUInt(reply, 0, 4) != size || ReadUInt(reply, 4, 4) != crc)
                throw new IOException("전송 크기 또는 CRC32가 일치하지 않습니다. 장치 목록을 새로 고쳐 확인하세요.");
        }

        private byte[] Request(Command command, byte[] payload = null, int timeout = 2000,
            int attempts = 3, Func<byte[], bool> accept = null)
        {
            payload = payload ?? Empty;
            var frame = new byte[payload.Length + 9];
            frame[0] = 0xaa;
            frame[1] = 0x55;
            frame[2] = (byte)command;
            WriteUInt(frame, 3, (uint)payload.Length, 2);
            payload.CopyTo(frame, 5);
            WriteUInt(frame, frame.Length - 4, ~UpdateCrc(uint.MaxValue, frame, 2, payload.Length + 3), 4);

            for (int attempt = 0; attempt < attempts; attempt++)
            {
                received.Clear();
                transport.Write(frame, 0, frame.Length);
                var clock = Stopwatch.StartNew();
                while (clock.ElapsedMilliseconds < timeout)
                {
                    byte[] response = ReadResponse(command);
                    if (response == null)
                    {
                        try
                        {
                            int count = transport.Read(readBuffer, 0, readBuffer.Length);
                            if (count == 0)
                                throw new EndOfStreamException("장치 연결이 종료되었습니다.");
                            for (int i = 0; i < count; i++)
                                received.Add(readBuffer[i]);
                        }
                        catch (TimeoutException) { }
                        continue;
                    }

                    byte status = response[6];
                    if (status == 11 && attempts > 1)
                        break;
                    if (status != 0)
                    {
                        string label = status < StatusNames.Length ? StatusNames[status] : status.ToString();
                        throw new DeviceException(status, string.Format("장치 응답 {0} (명령 0x{1:X2})", label, (byte)command));
                    }
                    var data = new byte[response.Length - 11];
                    Buffer.BlockCopy(response, 7, data, 0, data.Length);
                    if (accept == null || accept(data))
                        return data;
                }
            }
            throw new TimeoutException(string.Format("장치 응답 시간이 초과되었습니다 (명령 0x{0:X2}).", (byte)command));
        }

        private byte[] ReadResponse(Command command)
        {
            while (received.Count > 0)
            {
                if (received[0] != 0xaa || (received.Count >= 2 && received[1] != 0x55))
                {
                    received.RemoveAt(0);
                    continue;
                }
                if (received.Count < 5)
                    return null;

                int length = received[3] | (received[4] << 8);
                if (length < 2 || length > ChunkSize + 4)
                {
                    received.RemoveAt(0);
                    continue;
                }
                int frameSize = length + 9;
                if (received.Count < frameSize)
                    return null;
                byte[] frame = received.GetRange(0, frameSize).ToArray();
                uint crc = ~UpdateCrc(uint.MaxValue, frame, 2, length + 3);
                if (ReadUInt(frame, frameSize - 4, 4) != crc)
                {
                    received.RemoveAt(0);
                    continue;
                }
                received.RemoveRange(0, frameSize);
                if (frame[2] == 0x7f && frame[5] == (byte)command)
                    return frame;
            }
            return null;
        }

        private static uint ReadUInt(byte[] bytes, int offset, int count)
        {
            uint value = 0;
            for (int i = 0; i < count; i++)
                value |= (uint)bytes[offset + i] << (8 * i);
            return value;
        }

        private static void WriteUInt(byte[] bytes, int offset, uint value, int count)
        {
            for (int i = 0; i < count; i++)
                bytes[offset + i] = (byte)(value >> (8 * i));
        }

        private static uint[] CreateCrcTable()
        {
            var table = new uint[256];
            for (uint i = 0; i < table.Length; i++)
            {
                uint value = i;
                for (int bit = 0; bit < 8; bit++)
                    value = (value >> 1) ^ ((value & 1) != 0 ? 0xedb88320u : 0);
                table[i] = value;
            }
            return table;
        }

        private static uint UpdateCrc(uint crc, byte[] bytes, int offset, int count)
        {
            for (int i = offset; i < offset + count; i++)
                crc = (crc >> 8) ^ CrcTable[(crc ^ bytes[i]) & 0xff];
            return crc;
        }
    }
}
