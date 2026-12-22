namespace UsbCamStudio.Models;

public static class Protocol
{
    public const ushort DefaultPort = 27189;

    public const ushort CTRL_SWITCH_CAMERA = 1;
    public const ushort CTRL_AUTOFOCUS     = 2;
    public const ushort CTRL_MANUAL_FOCUS  = 3;
    public const ushort CTRL_EXPOSURE_COMP = 4;
    public const ushort CTRL_WHITE_BALANCE = 5;
    public const ushort CTRL_ZOOM          = 6;
    public const ushort CTRL_FLASHLIGHT    = 7;
    public const ushort CTRL_BRIGHTNESS    = 8;
    public const ushort CTRL_CONTRAST      = 9;
    public const ushort CTRL_BITRATE       = 10;
    public const ushort CTRL_TRIGGER_AF    = 11;

    public const byte PERF_ULTRA_LOW_LATENCY = 0;
    public const byte PERF_BALANCED          = 1;
    public const byte PERF_HIGH_QUALITY      = 2;

    public const byte CAMERA_BACK  = 0;
    public const byte CAMERA_FRONT = 1;
}

public sealed class ResolutionOption
{
    public ushort Width { get; init; }
    public ushort Height { get; init; }
    public string Label => $"{Width} × {Height}";
    public override string ToString() => Label;
}

public sealed class PerfModeOption
{
    public byte Code { get; init; }
    public string Name { get; init; } = "";
    public string Description { get; init; } = "";
    public override string ToString() => Name;
}

public static class StreamPresets
{
    public static readonly ResolutionOption[] Resolutions =
    {
        new() { Width = 640,  Height = 480  },
        new() { Width = 1280, Height = 720  },
        new() { Width = 1920, Height = 1080 },
    };

    public static readonly byte[] FrameRates = { 24, 30, 60 };

    public static readonly PerfModeOption[] PerfModes =
    {
        new() { Code = Protocol.PERF_ULTRA_LOW_LATENCY, Name = "Ultra Low Latency", Description = "Minimal buffering, latest-frame priority, HW accel" },
        new() { Code = Protocol.PERF_BALANCED,          Name = "Balanced",          Description = "Stable FPS, crisp quality, moderate resources" },
        new() { Code = Protocol.PERF_HIGH_QUALITY,      Name = "High Quality",      Description = "Higher bitrate and maximum supported fidelity" },
    };

    public static readonly string[] WhiteBalanceModes =
    {
        "Auto", "Incandescent", "Fluorescent", "Daylight", "Cloudy", "Shade"
    };

    public static readonly int[] Rotations = { 0, 90, 180, 270 };

    public static uint RecommendBitrateBps(ushort width, byte fps, byte perfMode)
    {
        uint baseBps = width switch
        {
            >= 1920 => 6_500_000u,
            >= 1280 => 4_200_000u,
            _       => 2_200_000u
        };
        if (fps >= 60) baseBps = (uint)(baseBps * 1.35);
        else if (fps <= 24) baseBps = (uint)(baseBps * 0.85);

        return perfMode switch
        {
            Protocol.PERF_ULTRA_LOW_LATENCY => (uint)(baseBps * 0.85),
            Protocol.PERF_HIGH_QUALITY      => (uint)(baseBps * 1.50),
            _                               => baseBps
        };
    }
}
