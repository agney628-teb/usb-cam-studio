using System.Diagnostics;

namespace UsbCamStudio.Services;

/// <summary>
/// Measures real process CPU% and RAM working set without external performance counters.
/// </summary>
public sealed class PerfMonitor
{
    private readonly Process _proc = Process.GetCurrentProcess();
    private DateTime _lastTime = DateTime.UtcNow;
    private TimeSpan _lastCpu = TimeSpan.Zero;

    public PerfMonitor()
    {
        _lastCpu = _proc.TotalProcessorTime;
    }

    public (double CpuPercent, double RamMB) Sample()
    {
        _proc.Refresh();
        var now = DateTime.UtcNow;
        var cpu = _proc.TotalProcessorTime;
        double elapsedMs = (now - _lastTime).TotalMilliseconds;
        double cpuUsedMs = (cpu - _lastCpu).TotalMilliseconds;
        _lastTime = now;
        _lastCpu = cpu;

        double cpuPct = elapsedMs > 0
            ? Math.Clamp((cpuUsedMs / (Environment.ProcessorCount * elapsedMs)) * 100.0, 0.0, 100.0)
            : 0.0;
        double ramMb = _proc.WorkingSet64 / (1024.0 * 1024.0);
        return (cpuPct, ramMb);
    }
}
