using System.IO;

namespace UsbCamStudio.Services;

public static class AppLogger
{
    private static readonly object LockObj = new();
    public static string LogDirectory { get; } = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "USB Cam Studio", "logs");

    public static string LogFilePath { get; } = Path.Combine(LogDirectory, "desktop.log");

    public static void Info(string message) => Write("INFO", message);
    public static void Warn(string message) => Write("WARN", message);
    public static void Error(string message, Exception? ex = null)
        => Write("ERROR", ex == null ? message : $"{message}: {ex}");

    private static void Write(string level, string message)
    {
        try
        {
            lock (LockObj)
            {
                Directory.CreateDirectory(LogDirectory);
                // Simple log rotation at 2 MB
                var fi = new FileInfo(LogFilePath);
                if (fi.Exists && fi.Length > 2 * 1024 * 1024)
                {
                    var backup = LogFilePath + ".old";
                    if (File.Exists(backup)) File.Delete(backup);
                    File.Move(LogFilePath, backup);
                }
                File.AppendAllText(LogFilePath, $"[{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff}] [{level}] {message}{Environment.NewLine}");
            }
        }
        catch { }
    }
}
