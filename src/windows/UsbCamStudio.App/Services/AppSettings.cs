using System.IO;
using System.Text.Json;
using UsbCamStudio.Models;

namespace UsbCamStudio.Services;

public sealed class AppSettings
{
    public ushort Width { get; set; } = 1280;
    public ushort Height { get; set; } = 720;
    public byte Fps { get; set; } = 30;
    public byte PerfMode { get; set; } = Protocol.PERF_ULTRA_LOW_LATENCY;
    public byte CameraFacing { get; set; } = Protocol.CAMERA_BACK;
    public bool AutoConnect { get; set; } = true;
    public bool MinimizeToTray { get; set; } = true;
    public bool PreviewEnabled { get; set; } = true;
    public bool AutoResolutionFallback { get; set; } = true;
    public bool FlipH { get; set; } = false;
    public bool FlipV { get; set; } = false;
    public int RotationDeg { get; set; } = 0;
    public int Brightness { get; set; } = 0;
    public int Contrast { get; set; } = 0;
    public bool Autofocus { get; set; } = true;
    public int ManualFocus { get; set; } = 500;
    public int ExposureComp { get; set; } = 0;
    public int WhiteBalance { get; set; } = 0;
    public int ZoomHundredths { get; set; } = 100;

    private static readonly string SettingsPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "USB Cam Studio", "settings.json");

    public static AppSettings Load()
    {
        try
        {
            if (File.Exists(SettingsPath))
            {
                var json = File.ReadAllText(SettingsPath);
                return JsonSerializer.Deserialize<AppSettings>(json) ?? new AppSettings();
            }
        }
        catch (Exception ex)
        {
            AppLogger.Error("Failed to load settings, using defaults", ex);
        }
        return new AppSettings();
    }

    public void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath)!);
            var json = JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true });
            File.WriteAllText(SettingsPath, json);
        }
        catch (Exception ex)
        {
            AppLogger.Error("Failed to save settings", ex);
        }
    }

    public void Reset()
    {
        var def = new AppSettings();
        Width = def.Width;
        Height = def.Height;
        Fps = def.Fps;
        PerfMode = def.PerfMode;
        CameraFacing = def.CameraFacing;
        AutoConnect = def.AutoConnect;
        MinimizeToTray = def.MinimizeToTray;
        PreviewEnabled = def.PreviewEnabled;
        AutoResolutionFallback = def.AutoResolutionFallback;
        FlipH = def.FlipH;
        FlipV = def.FlipV;
        RotationDeg = def.RotationDeg;
        Brightness = def.Brightness;
        Contrast = def.Contrast;
        Autofocus = def.Autofocus;
        ManualFocus = def.ManualFocus;
        ExposureComp = def.ExposureComp;
        WhiteBalance = def.WhiteBalance;
        ZoomHundredths = def.ZoomHundredths;
        Save();
    }
}
