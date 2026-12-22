#pragma once
// USB Cam Studio - Binary Streaming Protocol v1
// Transport: Localhost TCP (127.0.0.1:27189) tunneled over USB via ADB forward.
// Byte order: Little-endian (native on ARM64 Android & x64 Windows).

#include <stdint.h>

#ifdef __cplusplus
namespace usbcam {
#endif

static const uint32_t PROTOCOL_MAGIC        = 0x43425355u; // 'USBC' little-endian
static const uint8_t  PROTOCOL_VERSION      = 1u;
static const uint16_t DEFAULT_STREAM_PORT   = 27189u;
static const uint32_t MAX_PAYLOAD_SIZE      = 16u * 1024u * 1024u; // 16 MiB safety cap

// Packet types
enum PacketType : uint8_t {
    PKT_HELLO            = 0x01, // Device -> Host: device info & capabilities (JSON UTF-8)
    PKT_START_STREAM     = 0x02, // Host -> Device: StartStreamPayload
    PKT_STOP_STREAM      = 0x03, // Host -> Device: empty
    PKT_VIDEO_PACKET     = 0x04, // Device -> Host: raw H.264 Annex-B NAL unit(s)
    PKT_CAMERA_CONTROL   = 0x05, // Host -> Device: CameraControlPayload
    PKT_TELEMETRY        = 0x06, // Device -> Host: TelemetryPayload
    PKT_PING             = 0x07, // Host -> Device: PingPongPayload (t1 host QPC us)
    PKT_PONG             = 0x08, // Device -> Host: PingPongPayload (t1 echoed, tDev monotonic us)
    PKT_ERROR            = 0x09, // Device -> Host: UTF-8 error message
    PKT_REQUEST_KEYFRAME = 0x0A, // Host -> Device: force immediate IDR frame
};

// PacketHeader flags
enum PacketFlags : uint16_t {
    FLAG_NONE          = 0x0000,
    FLAG_KEYFRAME      = 0x0001, // IDR / sync frame
    FLAG_CODEC_CONFIG  = 0x0002, // SPS / PPS / CSD
    FLAG_END_OF_STREAM = 0x0004,
};

// Performance modes
enum PerfMode : uint8_t {
    PERF_ULTRA_LOW_LATENCY = 0,
    PERF_BALANCED          = 1,
    PERF_HIGH_QUALITY      = 2,
};

// Camera facing
enum CameraFacing : uint8_t {
    CAMERA_BACK  = 0,
    CAMERA_FRONT = 1,
};

// Video codec
enum VideoCodec : uint8_t {
    CODEC_H264 = 1,
};

// Camera control IDs
enum ControlId : uint16_t {
    CTRL_SWITCH_CAMERA   = 1,  // value = 0 (back) or 1 (front)
    CTRL_AUTOFOCUS       = 2,  // value = 0 (manual), 1 (continuous video AF)
    CTRL_MANUAL_FOCUS    = 3,  // value = 0..1000 (normalized focus distance)
    CTRL_EXPOSURE_COMP   = 4,  // value = EV index (signed int32)
    CTRL_WHITE_BALANCE   = 5,  // value = 0=AUTO,1=INCAND,2=FLUOR,3=DAYLIGHT,4=CLOUDY,5=SHADE
    CTRL_ZOOM            = 6,  // value = zoom * 100 (e.g. 150 = 1.5x)
    CTRL_FLASHLIGHT      = 7,  // value = 0 (off) or 1 (torch on)
    CTRL_BRIGHTNESS      = 8,  // value = -100..100 (software Y adjustment on Windows)
    CTRL_CONTRAST        = 9,  // value = -100..100 (software Y adjustment on Windows)
    CTRL_BITRATE         = 10, // value = bits per second
    CTRL_TRIGGER_AF      = 11, // value = 1 (single AF trigger)
};

#pragma pack(push, 1)

struct PacketHeader {
    uint32_t magic;        // PROTOCOL_MAGIC
    uint8_t  version;      // PROTOCOL_VERSION
    uint8_t  type;         // PacketType
    uint16_t flags;        // PacketFlags
    uint64_t timestampUs;  // Capture timestamp in device monotonic microseconds
    uint32_t sequence;     // Monotonic packet sequence number
    uint32_t payloadSize;  // Size of following payload in bytes
};

struct StartStreamPayload {
    uint16_t width;
    uint16_t height;
    uint8_t  fps;
    uint8_t  codec;          // VideoCodec
    uint8_t  cameraFacing;   // CameraFacing
    uint8_t  perfMode;       // PerfMode
    uint32_t bitrateBps;     // Target bitrate in bps (e.g. 8_000_000)
    uint16_t keyframeSec;    // IDR interval in seconds (e.g. 1 or 2)
    uint16_t reserved;
};

struct CameraControlPayload {
    uint16_t controlId;      // ControlId
    uint16_t reserved;
    int32_t  value;
};

struct TelemetryPayload {
    uint8_t  batteryPercent;       // 0..100
    uint8_t  thermalStatus;        // Android PowerManager thermal status (0=none..6=shutdown)
    int16_t  batteryTempTenthsC;   // e.g. 345 = 34.5 C
    uint16_t zoomHundredths;       // e.g. 100 = 1.00x
    uint16_t maxZoomHundredths;    // e.g. 400 = 4.00x
    uint8_t  cameraFacing;         // Current active camera facing
    uint8_t  capabilitiesFlags;    // bit0=torch, bit1=manualFocus, bit2=af
    uint16_t reserved;
    uint32_t droppedCaptureFrames; // Frames dropped on Android encoder side
    uint32_t encodedFpsTenths;     // e.g. 598 = 59.8 FPS
    uint32_t actualBitrateBps;     // Measured encoder output bps
};

struct PingPongPayload {
    uint64_t hostTimestampUs;      // Echoed verbatim from PING
    uint64_t deviceTimestampUs;    // Filled by Android using elapsedRealtimeNanos()/1000
};

#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(PacketHeader) == 24, "PacketHeader must be 24 bytes");
static_assert(sizeof(StartStreamPayload) == 16, "StartStreamPayload must be 16 bytes");
static_assert(sizeof(CameraControlPayload) == 8, "CameraControlPayload must be 8 bytes");
static_assert(sizeof(TelemetryPayload) == 24, "TelemetryPayload must be 24 bytes");
static_assert(sizeof(PingPongPayload) == 16, "PingPongPayload must be 16 bytes");
} // namespace usbcam
#endif
