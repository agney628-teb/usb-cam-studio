using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace UsbCamStudio.Native;

/// <summary>
/// Detects native USB UVC webcams (e.g., Android 14+ devices switched into USB Webcam mode)
/// and checks whether USB Cam Studio Virtual Camera is registered in Windows.
/// Uses SetupAPI/Registry cleanly without heavy external WMI dependencies.
/// </summary>
public static class NativeUvcDetector
{
    public const string VirtualCamClsid = "{7A6B4C12-91E4-4D3A-B8E1-5C2F0A9D8E41}";
    public const string VirtualCamName = "USB Cam Studio Virtual Camera";
    private const string VideoCatPath = @"Software\Classes\CLSID\{860BB310-5D01-11d0-BD3B-00A0C911CE86}\Instance\" + VirtualCamClsid;

    public static bool IsVirtualCameraRegistered()
    {
        using var hkcu = Registry.CurrentUser.OpenSubKey(VideoCatPath);
        if (hkcu != null) return true;
        using var hklm = Registry.LocalMachine.OpenSubKey(VideoCatPath);
        return hklm != null;
    }

    /// <summary>
    /// Scans Windows PnP registry for USB UVC webcam devices exposed by connected smartphones.
    /// Returns the friendly name if a non-built-in Android/UVC webcam is found, else null.
    /// </summary>
    public static string? DetectAndroidUvcCamera()
    {
        try
        {
            string[] keywords = { "android", "pixel", "samsung", "xiaomi", "redmi", "oneplus", "realme", "oppo", "vivo", "motorola", "uvc camera", "usb webcam" };
            using var usbKey = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Enum\USB");
            if (usbKey == null) return null;

            foreach (var vidPid in usbKey.GetSubKeyNames())
            {
                // Skip common laptop internal webcam VIDs if clearly labeled
                using var devKey = usbKey.OpenSubKey(vidPid);
                if (devKey == null) continue;
                foreach (var inst in devKey.GetSubKeyNames())
                {
                    using var instKey = devKey.OpenSubKey(inst);
                    if (instKey == null) continue;
                    var cls = instKey.GetValue("Class") as string;
                    if (!string.Equals(cls, "Camera", StringComparison.OrdinalIgnoreCase) &&
                        !string.Equals(cls, "Image", StringComparison.OrdinalIgnoreCase))
                        continue;

                    var friendly = (instKey.GetValue("FriendlyName") as string) ?? (instKey.GetValue("DeviceDesc") as string) ?? "";
                    var lower = friendly.ToLowerInvariant();
                    if (lower.Contains("integrated") || lower.Contains("hp hd") || lower.Contains("easycamera") || lower.Contains("virtual"))
                        continue;

                    foreach (var kw in keywords)
                    {
                        if (lower.Contains(kw))
                            return friendly.Contains(';') ? friendly[(friendly.LastIndexOf(';') + 1)..] : friendly;
                    }
                }
            }
        }
        catch { }
        return null;
    }

    public static bool RegisterVirtualCamera(string vcamDllPath, bool perUserOnly, out string error)
    {
        error = string.Empty;
        if (!System.IO.File.Exists(vcamDllPath))
        {
            error = $"Virtual camera library not found:\n{vcamDllPath}";
            return false;
        }
        try
        {
            var args = perUserOnly ? $"/s /n /i:user \"{vcamDllPath}\"" : $"/s \"{vcamDllPath}\"";
            var psi = new System.Diagnostics.ProcessStartInfo
            {
                FileName = "regsvr32.exe",
                Arguments = args,
                UseShellExecute = false,
                CreateNoWindow = true
            };
            using var proc = System.Diagnostics.Process.Start(psi);
            proc?.WaitForExit(10_000);
            if (proc?.ExitCode == 0 && IsVirtualCameraRegistered())
                return true;

            error = $"regsvr32 returned code {proc?.ExitCode}.";
            return false;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }
}
