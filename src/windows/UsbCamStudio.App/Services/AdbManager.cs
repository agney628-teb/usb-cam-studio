using System.Diagnostics;
using System.IO;
using System.Text.RegularExpressions;
using UsbCamStudio.Models;

namespace UsbCamStudio.Services;

public sealed class AdbManager
{
    public const string CompanionPackage = "com.usbcamstudio.app";
    public const string CompanionActivity = "com.usbcamstudio.app/.MainActivity";

    public string? AdbPath { get; private set; }
    public bool IsAdbAvailable => !string.IsNullOrEmpty(AdbPath) && File.Exists(AdbPath);

    public AdbManager()
    {
        AdbPath = LocateAdb();
        if (AdbPath != null) AppLogger.Info($"Using ADB: {AdbPath}");
        else AppLogger.Warn("ADB executable not found.");
    }

    private static string? LocateAdb()
    {
        var baseDir = AppDomain.CurrentDomain.BaseDirectory;
        string[] candidates =
        {
            Path.Combine(baseDir, "platform-tools", "adb.exe"),
            Path.Combine(baseDir, "adb.exe"),
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), @"Android\Sdk\platform-tools\adb.exe")
        };

        foreach (var c in candidates)
        {
            if (File.Exists(c)) return c;
        }

        // Check PATH
        var pathEnv = Environment.GetEnvironmentVariable("PATH") ?? string.Empty;
        foreach (var dir in pathEnv.Split(';', StringSplitOptions.RemoveEmptyEntries))
        {
            try
            {
                var p = Path.Combine(dir.Trim(), "adb.exe");
                if (File.Exists(p)) return p;
            }
            catch { }
        }
        return null;
    }

    public static string? LocateCompanionApk()
    {
        var baseDir = AppDomain.CurrentDomain.BaseDirectory;
        string[] candidates =
        {
            Path.Combine(baseDir, "android", "UsbCamStudio.apk"),
            Path.Combine(baseDir, "UsbCamStudio.apk"),
            Path.Combine(baseDir, "..", "android", "UsbCamStudio.apk"),
            Path.Combine(baseDir, "..", "..", "android", "UsbCamStudio.apk")
        };
        foreach (var c in candidates)
        {
            var full = Path.GetFullPath(c);
            if (File.Exists(full)) return full;
        }
        return null;
    }

    public async Task<DeviceInfo?> DetectDeviceAsync(CancellationToken ct = default)
    {
        if (!IsAdbAvailable) return null;

        var res = await RunAdbAsync("devices -l", 5000, ct);
        if (res.ExitCode != 0) return null;

        foreach (var rawLine in res.StdOut.Split('\n', StringSplitOptions.RemoveEmptyEntries))
        {
            var line = rawLine.Trim();
            if (string.IsNullOrEmpty(line) || line.StartsWith("List of devices") || line.StartsWith("*"))
                continue;

            var parts = Regex.Split(line, @"\s+");
            if (parts.Length < 2) continue;

            var serial = parts[0];
            var stateStr = parts[1].ToLowerInvariant();
            var state = stateStr switch
            {
                "device"       => AdbDeviceState.Device,
                "unauthorized" => AdbDeviceState.Unauthorized,
                "offline"      => AdbDeviceState.Offline,
                _              => AdbDeviceState.Unknown
            };

            var info = new DeviceInfo
            {
                Serial = serial,
                State = state,
                Model = ExtractTag(line, "model:")?.Replace('_', ' ') ?? "Android Device"
            };

            if (state == AdbDeviceState.Device)
            {
                var brand = (await RunAdbAsync($"-s \"{serial}\" shell getprop ro.product.manufacturer", 3000, ct)).StdOut.Trim();
                var model = (await RunAdbAsync($"-s \"{serial}\" shell getprop ro.product.model", 3000, ct)).StdOut.Trim();
                if (!string.IsNullOrWhiteSpace(brand)) info.Manufacturer = brand;
                if (!string.IsNullOrWhiteSpace(model))
                {
                    info.Model = string.IsNullOrWhiteSpace(brand) || model.StartsWith(brand, StringComparison.OrdinalIgnoreCase)
                        ? model
                        : $"{brand} {model}";
                }
                var pkg = (await RunAdbAsync($"-s \"{serial}\" shell pm path {CompanionPackage}", 3000, ct)).StdOut;
                info.IsCompanionInstalled = pkg.Contains("package:");
            }
            return info;
        }
        return null;
    }

    public async Task<bool> SetupPortForwardAsync(string serial, ushort port, CancellationToken ct = default)
    {
        if (!IsAdbAvailable) return false;
        var res = await RunAdbAsync($"-s \"{serial}\" forward tcp:{port} tcp:{port}", 5000, ct);
        if (res.ExitCode == 0)
        {
            AppLogger.Info($"ADB forward established: tcp:{port} -> tcp:{port} ({serial})");
            return true;
        }
        AppLogger.Warn($"ADB forward failed: {res.StdErr} {res.StdOut}");
        return false;
    }

    public async Task<bool> LaunchCompanionAppAsync(string serial, CancellationToken ct = default)
    {
        if (!IsAdbAvailable) return false;
        var res = await RunAdbAsync($"-s \"{serial}\" shell am start -n {CompanionActivity}", 5000, ct);
        return res.ExitCode == 0 && !res.StdOut.Contains("Error");
    }

    public async Task<(bool Ok, string Message)> InstallCompanionApkAsync(string serial, string apkPath, CancellationToken ct = default)
    {
        if (!IsAdbAvailable) return (false, "ADB is not available.");
        if (!File.Exists(apkPath)) return (false, $"APK not found: {apkPath}");

        AppLogger.Info($"Installing companion APK on {serial}: {apkPath}");
        var res = await RunAdbAsync($"-s \"{serial}\" install -r -g \"{apkPath}\"", 60_000, ct);
        var combined = (res.StdOut + "\n" + res.StdErr).Trim();
        if (res.ExitCode == 0 && combined.Contains("Success", StringComparison.OrdinalIgnoreCase))
            return (true, "USB Cam Studio companion app installed successfully.");
        return (false, string.IsNullOrWhiteSpace(combined) ? "APK installation failed." : combined);
    }

    private static string? ExtractTag(string line, string tag)
    {
        int idx = line.IndexOf(tag, StringComparison.OrdinalIgnoreCase);
        if (idx < 0) return null;
        int start = idx + tag.Length;
        int end = line.IndexOf(' ', start);
        return end < 0 ? line[start..] : line[start..end];
    }

    private async Task<(int ExitCode, string StdOut, string StdErr)> RunAdbAsync(string args, int timeoutMs, CancellationToken ct)
    {
        if (!IsAdbAvailable) return (-1, "", "ADB missing");
        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = AdbPath!,
                Arguments = args,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true
            };
            using var proc = Process.Start(psi);
            if (proc == null) return (-1, "", "Failed to start ADB");

            using var cts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            cts.CancelAfter(timeoutMs);
            var outTask = proc.StandardOutput.ReadToEndAsync(cts.Token);
            var errTask = proc.StandardError.ReadToEndAsync(cts.Token);
            await proc.WaitForExitAsync(cts.Token);
            return (proc.ExitCode, await outTask, await errTask);
        }
        catch (Exception ex)
        {
            return (-1, "", ex.Message);
        }
    }
}
