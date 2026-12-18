using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Windows.Forms;
using FILETIME = System.Runtime.InteropServices.ComTypes.FILETIME;
using IDataObject = System.Runtime.InteropServices.ComTypes.IDataObject;

namespace NorExplorer
{
    internal sealed class DeviceFileDrop : StandardOleMarshalObject, IDataObject
    {
        private const int NotImplemented = unchecked((int)0x80004001);
        private const int InvalidFormat = unchecked((int)0x80040064);
        private const int InvalidIndex = unchecked((int)0x80040068);
        private const int InvalidMedium = unchecked((int)0x80040069);
        private const int AdvisingUnsupported = unchecked((int)0x80040003);
        private const uint DescriptorFlags = 0x80000040; // FD_UNICODE | FD_FILESIZE
        private const uint MovableZeroedMemory = 0x0042;

        private static readonly short DescriptorFormat = unchecked((short)DataFormats.GetFormat("FileGroupDescriptorW").Id);
        private static readonly short ContentsFormat = unchecked((short)DataFormats.GetFormat("FileContents").Id);
        private static readonly int DescriptorSize = Marshal.SizeOf(typeof(FileDescriptor));
        private readonly string[] names;
        private readonly uint[] sizes;
        private readonly byte[][] contents;
        private Func<int, byte[]> download;

        public Exception Error { get; private set; }

        public DeviceFileDrop(string[] names, uint[] sizes, Func<int, byte[]> download)
        {
            this.names = names;
            this.sizes = sizes;
            this.download = download;
            contents = new byte[names.Length][];
        }

        public void EndDrag()
        {
            download = null;
        }

        public int QueryGetData(ref FORMATETC format)
        {
            if (format.dwAspect != DVASPECT.DVASPECT_CONTENT || format.ptd != IntPtr.Zero)
                return InvalidFormat;
            if (format.cfFormat == DescriptorFormat)
                return (format.tymed & TYMED.TYMED_HGLOBAL) != 0 ? 0 : InvalidMedium;
            if (format.cfFormat != ContentsFormat)
                return InvalidFormat;
            // Some drop targets query the format with lindex = -1 before choosing a file.
            if (format.lindex < -1 || format.lindex >= names.Length)
                return InvalidIndex;
            return (format.tymed & TYMED.TYMED_ISTREAM) != 0 ? 0 : InvalidMedium;
        }

        public void GetData(ref FORMATETC format, out STGMEDIUM medium)
        {
            Marshal.ThrowExceptionForHR(QueryGetData(ref format));
            if (format.cfFormat == DescriptorFormat)
            {
                medium = new STGMEDIUM { tymed = TYMED.TYMED_HGLOBAL, unionmember = CreateDescriptors() };
                return;
            }
            if (format.lindex == -1 && names.Length != 1)
                throw new COMException("파일 순번이 필요합니다.", InvalidIndex);

            int index = Math.Max(0, format.lindex);
            if (Error != null)
                throw new COMException(Error.Message, Error.HResult);
            if (contents[index] == null && download == null)
                throw new COMException("드래그가 종료되었습니다.", InvalidFormat);
            try
            {
                byte[] data = contents[index] ?? (contents[index] = download(index));
                medium = new STGMEDIUM { tymed = TYMED.TYMED_ISTREAM, unionmember = CreateContents(data) };
            }
            catch (Exception error)
            {
                Error = error;
                throw new COMException(error.Message, error.HResult);
            }
        }

        private static IntPtr CreateContents(byte[] data)
        {
            IntPtr pointer = SHCreateMemStream(data, (uint)data.Length);
            if (pointer == IntPtr.Zero)
                throw new OutOfMemoryException();
            try
            {
                var stream = (IStream)Marshal.GetObjectForIUnknown(pointer);
                try
                {
                    // IDataObject::GetData returns the byte range up to the current stream position.
                    stream.Seek(data.Length, 0, IntPtr.Zero);
                }
                finally
                {
                    Marshal.ReleaseComObject(stream);
                }
                return pointer;
            }
            catch
            {
                Marshal.Release(pointer);
                throw;
            }
        }

        private IntPtr CreateDescriptors()
        {
            // FILEGROUPDESCRIPTORW starts with the item count followed by the FILEDESCRIPTORW array.
            IntPtr memory = GlobalAlloc(MovableZeroedMemory, (UIntPtr)(sizeof(uint) + names.Length * DescriptorSize));
            if (memory == IntPtr.Zero)
                throw new OutOfMemoryException();
            try
            {
                IntPtr pointer = GlobalLock(memory);
                if (pointer == IntPtr.Zero)
                    throw new OutOfMemoryException();
                try
                {
                    Marshal.WriteInt32(pointer, names.Length);
                    for (int i = 0; i < names.Length; i++)
                    {
                        var descriptor = new FileDescriptor { Flags = DescriptorFlags, SizeLow = sizes[i], Name = names[i] };
                        Marshal.StructureToPtr(descriptor, IntPtr.Add(pointer, sizeof(uint) + i * DescriptorSize), false);
                    }
                }
                finally
                {
                    GlobalUnlock(memory);
                }
                return memory;
            }
            catch
            {
                GlobalFree(memory);
                throw;
            }
        }

        public IEnumFORMATETC EnumFormatEtc(DATADIR direction)
        {
            if (direction != DATADIR.DATADIR_GET)
                throw new COMException(null, NotImplemented);
            var formats = new[]
            {
                new FORMATETC { cfFormat = DescriptorFormat, dwAspect = DVASPECT.DVASPECT_CONTENT, lindex = -1, tymed = TYMED.TYMED_HGLOBAL },
                new FORMATETC { cfFormat = ContentsFormat, dwAspect = DVASPECT.DVASPECT_CONTENT, lindex = -1, tymed = TYMED.TYMED_ISTREAM }
            };
            IEnumFORMATETC enumerator;
            Marshal.ThrowExceptionForHR(SHCreateStdEnumFmtEtc((uint)formats.Length, formats, out enumerator));
            return enumerator;
        }

        public void GetDataHere(ref FORMATETC format, ref STGMEDIUM medium)
        {
            throw new COMException(null, NotImplemented);
        }

        public int GetCanonicalFormatEtc(ref FORMATETC input, out FORMATETC output)
        {
            output = input;
            output.ptd = IntPtr.Zero;
            return 0x00040130; // DATA_S_SAMEFORMATETC
        }

        public void SetData(ref FORMATETC format, ref STGMEDIUM medium, bool release)
        {
            throw new COMException(null, NotImplemented);
        }

        public int DAdvise(ref FORMATETC format, ADVF advf, IAdviseSink sink, out int connection)
        {
            connection = 0;
            return AdvisingUnsupported;
        }

        public void DUnadvise(int connection)
        {
            throw new COMException(null, AdvisingUnsupported);
        }

        public int EnumDAdvise(out IEnumSTATDATA enumerator)
        {
            enumerator = null;
            return AdvisingUnsupported;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct FileDescriptor
        {
            public uint Flags;
            public Guid ClassId;
            public int Width, Height, X, Y;
            public uint Attributes;
            public FILETIME CreationTime, AccessTime, WriteTime;
            public uint SizeHigh, SizeLow;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)]
            public string Name;
        }

        [DllImport("kernel32.dll")]
        private static extern IntPtr GlobalAlloc(uint flags, UIntPtr bytes);

        [DllImport("kernel32.dll")]
        private static extern IntPtr GlobalLock(IntPtr memory);

        [DllImport("kernel32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GlobalUnlock(IntPtr memory);

        [DllImport("kernel32.dll")]
        private static extern IntPtr GlobalFree(IntPtr memory);

        [DllImport("shlwapi.dll")]
        private static extern IntPtr SHCreateMemStream(byte[] bytes, uint size);

        [DllImport("shell32.dll")]
        private static extern int SHCreateStdEnumFmtEtc(uint count, [In] FORMATETC[] formats, out IEnumFORMATETC enumerator);
    }
}
