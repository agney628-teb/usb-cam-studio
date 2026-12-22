namespace UsbCamStudio.Models;

public enum AdbDeviceState
{
    None,
    Device,
    Unauthorized,
    Offline,
    Unknown
}

public sealed class DeviceInfo
{
    public string Serial { get; set; } = string.Empty;
    public string Model { get; set; } = "Android Device";
    public string Manufacturer { get; set; } = string.Empty;
    public AdbDeviceState State { get; set; } = AdbDeviceState.None;
    public bool IsCompanionInstalled { get; set; }
    public bool IsNativeUvcAvailable { get; set; }
    public string NativeUvcName { get; set; } = string.Empty;

    public string DisplayName => string.IsNullOrWhiteSpace(Model) ? Serial : Model;
}
