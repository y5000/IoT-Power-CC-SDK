using System.Buffers.Binary;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace IoTPowerSample;

internal readonly record struct PpsInfo(bool Known, bool On, bool Supported,
    ushort VoltageMv, ushort CurrentMa, ushort MinVoltageMv, ushort MaxVoltageMv,
    ushort MinCurrentMa, ushort MaxCurrentMa);

internal sealed class DirectDevice : IDisposable
{
    private static readonly Guid UsbGuid = new("a5dcbf10-6530-11d2-901f-00c04fb951ed");
    private IntPtr file = IntPtr.Zero, usb = IntPtr.Zero;
    private byte bulkIn, bulkOut;
    private readonly List<byte> pending = [];
    private double[]? calibration;
    private readonly double[] voltage = new double[800], current = new double[800];
    private uint packetId;
    public PpsInfo Pps { get; private set; }

    [StructLayout(LayoutKind.Sequential)] private struct InterfaceData
    {
        public int Size;
        public Guid Guid;
        public int Flags;
        public IntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)] private struct PipeInfo
    {
        public int Type;
        public byte Id;
        public ushort MaxPacket;
        public byte Interval;
    }

    [StructLayout(LayoutKind.Sequential)] private struct Overlapped
    {
        public IntPtr Internal, InternalHigh;
        public uint Offset, OffsetHigh;
        public IntPtr Event;
    }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr SetupDiGetClassDevs(ref Guid guid, IntPtr enumerator, IntPtr parent, int flags);
    [DllImport("setupapi.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiEnumDeviceInterfaces(IntPtr set, IntPtr device, ref Guid guid, int index, ref InterfaceData data);
    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr set, ref InterfaceData data, IntPtr detail, int size, out int needed, IntPtr info);
    [DllImport("setupapi.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateFile(string path, uint access, uint share, IntPtr security, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CancelIoEx(IntPtr file, IntPtr overlapped);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_Initialize(IntPtr file, out IntPtr usb);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_Free(IntPtr usb);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_QueryInterfaceSettings(IntPtr usb, byte alternate, [Out] byte[] descriptor);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_QueryPipe(IntPtr usb, byte alternate, byte index, out PipeInfo pipe);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_SetPipePolicy(IntPtr usb, byte pipe, uint policy, uint length, ref uint value);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_ReadPipe(IntPtr usb, byte pipe, IntPtr buffer, uint length, IntPtr count, IntPtr overlapped);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_WritePipe(IntPtr usb, byte pipe, IntPtr buffer, uint length, IntPtr count, IntPtr overlapped);
    [DllImport("winusb.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WinUsb_GetOverlappedResult(IntPtr usb, IntPtr overlapped, out uint count, [MarshalAs(UnmanagedType.Bool)] bool wait);

    private static Exception Error(string operation) => new Win32Exception(Marshal.GetLastWin32Error(), operation);

    private static List<(string Id, string Path)> Paths()
    {
        Guid guid = UsbGuid;
        IntPtr set = SetupDiGetClassDevs(ref guid, IntPtr.Zero, IntPtr.Zero, 0x12);
        if (set == new IntPtr(-1)) throw Error("SetupDiGetClassDevs");
        List<(string, string)> paths = [];
        try
        {
            for (int index = 0; ; index++)
            {
                InterfaceData item = new() { Size = Marshal.SizeOf<InterfaceData>() };
                if (!SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, index, ref item))
                {
                    if (Marshal.GetLastWin32Error() == 259) break;
                    throw Error("SetupDiEnumDeviceInterfaces");
                }
                SetupDiGetDeviceInterfaceDetail(set, ref item, IntPtr.Zero, 0, out int needed, IntPtr.Zero);
                if (needed < 10 || needed > 65536) throw new InvalidOperationException("USB 路径长度异常");
                IntPtr detail = Marshal.AllocHGlobal(needed);
                try
                {
                    Marshal.WriteInt32(detail, IntPtr.Size == 8 ? 8 : 6);
                    if (!SetupDiGetDeviceInterfaceDetail(set, ref item, detail, needed, out _, IntPtr.Zero))
                        throw Error("SetupDiGetDeviceInterfaceDetail");
                    string path = Marshal.PtrToStringUni(detail + 4) ?? "";
                    string[] parts = path.Split('#');
                    if (path.Contains("vid_1209", StringComparison.OrdinalIgnoreCase) &&
                        path.Contains("pid_7301", StringComparison.OrdinalIgnoreCase) && parts.Length >= 4)
                        paths.Add((parts[2].ToUpperInvariant(), path));
                }
                finally { Marshal.FreeHGlobal(detail); }
            }
        }
        finally { SetupDiDestroyDeviceInfoList(set); }
        return paths;
    }

    public string[] ListDevices() => Paths().Select(x => x.Id).Distinct().ToArray();

    public void Open(string id)
    {
        if (usb != IntPtr.Zero) throw new InvalidOperationException("设备已连接");
        string path = Paths().FirstOrDefault(x => x.Id == id.ToUpperInvariant()).Path
            ?? throw new InvalidOperationException("找不到设备 " + id);
        file = CreateFile(path, 0xc0000000, 3, IntPtr.Zero, 3, 0x40000000, IntPtr.Zero);
        if (file == new IntPtr(-1)) { file = IntPtr.Zero; throw Error("CreateFile"); }
        try
        {
            if (!WinUsb_Initialize(file, out usb)) throw Error("WinUsb_Initialize");
            byte[] descriptor = new byte[9];
            if (!WinUsb_QueryInterfaceSettings(usb, 0, descriptor)) throw Error("WinUsb_QueryInterfaceSettings");
            for (byte index = 0; index < descriptor[4]; index++)
            {
                if (!WinUsb_QueryPipe(usb, 0, index, out PipeInfo pipe)) throw Error("WinUsb_QueryPipe");
                if (pipe.Type != 2) continue;
                if ((pipe.Id & 0x80) != 0) bulkIn = pipe.Id;
                else bulkOut = pipe.Id;
            }
            if (bulkIn == 0 || bulkOut == 0) throw new InvalidOperationException("缺少 Bulk 端点");
            uint timeout = 500;
            if (!WinUsb_SetPipePolicy(usb, bulkIn, 3, 4, ref timeout)) throw Error("WinUsb_SetPipePolicy");
            pending.Clear(); calibration = null; Pps = default;
            Send(4);
        }
        catch { Close(); throw; }
    }

    private int Transfer(bool read, byte[] buffer)
    {
        using EventWaitHandle signal = new(false, EventResetMode.ManualReset);
        IntPtr overlap = Marshal.AllocHGlobal(Marshal.SizeOf<Overlapped>());
        IntPtr countPointer = Marshal.AllocHGlobal(sizeof(uint));
        GCHandle pinned = GCHandle.Alloc(buffer, GCHandleType.Pinned);
        try
        {
            Marshal.StructureToPtr(new Overlapped { Event = signal.SafeWaitHandle.DangerousGetHandle() }, overlap, false);
            bool done = read ? WinUsb_ReadPipe(usb, bulkIn, pinned.AddrOfPinnedObject(), (uint)buffer.Length, countPointer, overlap)
                             : WinUsb_WritePipe(usb, bulkOut, pinned.AddrOfPinnedObject(), (uint)buffer.Length, countPointer, overlap);
            int error = Marshal.GetLastWin32Error();
            if (!done && error == 997)
            {
                if (!signal.WaitOne(1000))
                {
                    CancelIoEx(file, overlap);
                    WinUsb_GetOverlappedResult(usb, overlap, out _, true);
                    if (read) return 0;
                    throw new TimeoutException("USB 命令超时");
                }
                done = WinUsb_GetOverlappedResult(usb, overlap, out uint completed, false);
                if (done) return (int)completed;
                error = Marshal.GetLastWin32Error();
            }
            if (!done)
            {
                if (read && error is 121 or 1460) return 0;
                throw new Win32Exception(error, read ? "WinUsb_ReadPipe" : "WinUsb_WritePipe");
            }
            return Marshal.ReadInt32(countPointer);
        }
        finally { pinned.Free(); Marshal.FreeHGlobal(countPointer); Marshal.FreeHGlobal(overlap); }
    }

    public void Send(byte command, ushort mv = 0, ushort ma = 0, bool on = true)
    {
        if (usb == IntPtr.Zero) throw new InvalidOperationException("设备未连接");
        byte[] frame = new byte[64];
        frame[0] = 0x55; frame[1] = 0xaa; frame[2] = 0x40; frame[3] = command;
        if (command == 6)
        {
            frame[4] = on ? (byte)1 : (byte)0;
            BinaryPrimitives.WriteUInt16LittleEndian(frame.AsSpan(5, 2), mv);
            BinaryPrimitives.WriteUInt16LittleEndian(frame.AsSpan(7, 2), ma);
        }
        frame[62] = 0x0a; frame[63] = 0x0d;
        if (Transfer(false, frame) != 64) throw new IOException("USB 命令发送不完整");
    }

    public byte ParseNext()
    {
        if (usb == IntPtr.Zero) throw new InvalidOperationException("设备未连接");
        for (int reads = 0; reads < 8; reads++)
        {
            byte kind = NextFrame();
            if (kind != 0) return kind;
            byte[] buffer = new byte[4096];
            int count = Transfer(true, buffer);
            if (count == 0) return 0;
            pending.AddRange(buffer.AsSpan(0, count).ToArray());
            if (pending.Count > 65536) throw new InvalidOperationException("USB 缓冲区超限");
        }
        return 0;
    }

    private byte NextFrame()
    {
        while (pending.Count >= 4)
        {
            int at = pending.FindIndex(0, Math.Max(0, pending.Count-1), x => x == 0xaa);
            while (at >= 0 && (at + 1 >= pending.Count || pending[at+1] != 0x55))
                at = pending.FindIndex(at+1, x => x == 0xaa);
            if (at < 0)
            {
                byte tail = pending[^1]; pending.Clear();
                if (tail == 0xaa) pending.Add(tail);
                return 0;
            }
            if (at > 0) pending.RemoveRange(0, at);
            if (pending.Count < 4) return 0;
            int size = pending[2] | (pending[3] << 8);
            if (size < 8 || size > 4096) { pending.RemoveAt(0); continue; }
            if (pending.Count < size) return 0;
            if (pending[size-2] != 0x0a || pending[size-1] != 0x0d) { pending.RemoveAt(0); continue; }
            byte[] frame = pending.GetRange(0, size).ToArray();
            pending.RemoveRange(0, size);
            if (size == 64 && frame[4] == 4 && frame[5] == 4)
            {
                double[] values = new double[8];
                for (int i = 0; i < 8; i++) values[i] = BitConverter.ToSingle(frame, 6+i*4);
                if (values.Any(x => !double.IsFinite(x)) || new[] { 0, 2, 4, 6 }.Any(i => values[i] <= 0))
                    throw new InvalidOperationException("校准值无效");
                calibration = values; return 4;
            }
            if (size == 64 && frame[4] == 8 && frame[5] == 4)
            {
                ushort Field(int offset) => BinaryPrimitives.ReadUInt16LittleEndian(frame.AsSpan(offset, 2));
                Pps = new(true, frame[6] != 0, frame[7] != 0, Field(8), Field(10), Field(12), Field(14), Field(16), Field(18));
                return 8;
            }
            if (size == 64 && frame[4] == 6 && frame[5] == 4) return 6;
            if (size == 3212 && frame[4] == 1 && frame[5] == 4 && calibration is not null)
            {
                for (int i = 0; i < 800; i++)
                {
                    ushort rawV = BinaryPrimitives.ReadUInt16LittleEndian(frame.AsSpan(6+i*4, 2));
                    ushort rawI = BinaryPrimitives.ReadUInt16LittleEndian(frame.AsSpan(8+i*4, 2));
                    double v = rawV * calibration[0] * 100 + calibration[1];
                    int range = rawI >> 14;
                    double ma = range == 0 ? 0 : ((rawI & 0x0fff) * calibration[range*2] * 100 - v + calibration[range*2+1]) / 1000;
                    if (!double.IsFinite(v) || !double.IsFinite(ma)) throw new InvalidOperationException("采样值无效");
                    voltage[i] = v; current[i] = ma / 1000;
                }
                packetId = BinaryPrimitives.ReadUInt32LittleEndian(frame.AsSpan(3206, 4));
                return 1;
            }
        }
        return 0;
    }

    public uint PacketId() => packetId;
    public (double Voltage, double Current) Sample(int index) => (voltage[index], current[index]);
    public void Close()
    {
        if (usb != IntPtr.Zero) { WinUsb_Free(usb); usb = IntPtr.Zero; }
        if (file != IntPtr.Zero) { CloseHandle(file); file = IntPtr.Zero; }
        bulkIn = bulkOut = 0;
    }
    public void Dispose() => Close();
}
