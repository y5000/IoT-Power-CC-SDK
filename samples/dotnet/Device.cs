using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace IoTPowerSample;

internal sealed class Device : IDisposable
{
    private const string ExpectedHash = "B8FEEF285C137529EDBEE899D753F9BFB565DAF2343718EB48DBF018E256E562";
    private readonly nint library;
    private readonly GetDevices getDevices;
    private readonly FreeString freeString;
    private readonly OpenUsb openUsb;
    private readonly SendInitial sendInitial;
    private readonly Parse parse;
    private readonly GetSample getVoltage;
    private readonly GetSample getCurrent;
    private readonly GetPacketId getPacketId;
    private readonly RequestClose requestClose;
    private bool opened;

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate nint GetDevices();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate void FreeString(nint pointer);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate byte OpenUsb(byte[] deviceId, nuint length);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate void SendInitial();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate byte Parse();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate double GetSample(int index);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate uint GetPacketId();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate void RequestClose();

    public Device(string projectRoot)
    {
        string path = Path.Combine(projectRoot, "IOTPower3.0.0.0", "iot_parser.dll");
        if (!File.Exists(path)) throw new FileNotFoundException("找不到已验证的 iot_parser.dll", path);
        string hash = Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)));
        if (!hash.Equals(ExpectedHash, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("DLL SHA256 不匹配，拒绝加载");
        library = NativeLibrary.Load(path);
        try
        {
            getDevices = Bind<GetDevices>("iot_usb_get_devices");
            freeString = Bind<FreeString>("free_s");
            openUsb = Bind<OpenUsb>("iot_uart_open_usb");
            sendInitial = Bind<SendInitial>("iot_uart_send_initial");
            parse = Bind<Parse>("iot_parse");
            getVoltage = Bind<GetSample>("iot_get_voltage");
            getCurrent = Bind<GetSample>("iot_get_current");
            getPacketId = Bind<GetPacketId>("iot_get_pack_id");
            requestClose = Bind<RequestClose>("iot_uart_request_close");
        }
        catch
        {
            NativeLibrary.Free(library);
            throw;
        }
    }

    private T Bind<T>(string name) where T : Delegate =>
        Marshal.GetDelegateForFunctionPointer<T>(NativeLibrary.GetExport(library, name));

    public string[] ListDevices()
    {
        nint pointer = getDevices();
        string result;
        try
        {
            result = pointer == 0 ? "" : Marshal.PtrToStringAnsi(pointer) ?? "";
        }
        finally
        {
            if (pointer != 0) freeString(pointer);
        }
        return result.Split(',', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
    }

    public void Open(string deviceId)
    {
        byte[] id = Encoding.ASCII.GetBytes(deviceId);
        if (id.Length == 0 || !deviceId.All(c => c <= 0x7f) || openUsb(id, (nuint)id.Length) != 1)
            throw new InvalidOperationException("USB 连接失败：" + deviceId);
        opened = true;
        sendInitial();
    }

    public byte ParseNext() => parse();
    public uint PacketId() => getPacketId();
    // On the tested CC, the DLL current number matches the official client's mA reading.
    // Keep the rest of the sample in SI base units: volts, amperes and watts.
    public (double Voltage, double Current) Sample(int index) => (getVoltage(index), getCurrent(index) / 1000.0);

    public void Close()
    {
        if (!opened) return;
        requestClose();
        opened = false;
    }

    public void Dispose()
    {
        Close();
        NativeLibrary.Free(library);
    }
}
