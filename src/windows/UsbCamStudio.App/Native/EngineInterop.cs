using System.Runtime.InteropServices;

namespace UsbCamStudio.Native;

public static class EngineInterop
{
    private const string DllName = "UsbCamStudioEngine.dll";

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    public delegate void PreviewCallback(
        IntPtr bgraData,
        uint width,
        uint height,
        uint strideBytes,
        long timestampUs,
        IntPtr userData);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    public delegate void StateCallback(
        int state,
        [MarshalAs(UnmanagedType.LPStr)] string message,
        IntPtr userData);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    public delegate void HelloCallback(
        [MarshalAs(UnmanagedType.LPStr)] string jsonInfo,
        IntPtr userData);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    public delegate void TelemetryCallback(
        byte batteryPercent,
        byte thermalStatus,
        short batteryTempTenthsC,
        ushort zoomHundredths,
        ushort maxZoomHundredths,
        byte cameraFacing,
        byte capabilitiesFlags,
        uint droppedCaptureFrames,
        uint encodedFpsTenths,
        uint actualBitrateBps,
        IntPtr userData);

    [StructLayout(LayoutKind.Sequential, Pack = 4, CharSet = CharSet.Ansi)]
    public struct UsbCamStats
    {
        public double DecodedFps;
        public double EstimatedLatencyMs;
        public double DecodeTimeMs;
        public uint BitrateBps;
        public uint DroppedFrames;
        public uint TotalDecodedFrames;
        public uint CurrentWidth;
        public uint CurrentHeight;
        public int HwAccelActive;
        public int IsConnected;
        public int IsStreaming;

        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string DecoderName;
    }

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern int UsbCam_Init();

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_Shutdown();

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_SetPreviewCallback(PreviewCallback? cb, IntPtr userData);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_SetPreviewEnabled(int enabled);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_SetStateCallback(StateCallback? cb, IntPtr userData);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_SetHelloCallback(HelloCallback? cb, IntPtr userData);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_SetTelemetryCallback(TelemetryCallback? cb, IntPtr userData);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall, CharSet = CharSet.Ansi)]
    public static extern int UsbCam_ConnectAndStart(
        string host,
        ushort port,
        ushort width,
        ushort height,
        byte fps,
        byte cameraFacing,
        byte perfMode,
        uint bitrateBps,
        ushort keyframeSec);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_Stop();

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern int UsbCam_SendControl(ushort controlId, int value);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern int UsbCam_RequestKeyframe();

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_SetTransform(int flipH, int flipV, int rotationDeg, int brightness, int contrast);

    [DllImport(DllName, CallingConvention = CallingConvention.StdCall)]
    public static extern void UsbCam_GetStats(out UsbCamStats outStats);
}
