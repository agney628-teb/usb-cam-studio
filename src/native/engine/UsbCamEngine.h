#pragma once
// USB Cam Studio - Native Video Engine C ABI (P/Invoke friendly)

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
  #if defined(USBCAM_ENGINE_EXPORTS)
    #define USBCAM_API __declspec(dllexport)
  #else
    #define USBCAM_API __declspec(dllimport)
  #endif
#else
  #define USBCAM_API
#endif

typedef void (__stdcall *UsbCam_PreviewCallback)(
    const uint8_t* bgraData,
    uint32_t width,
    uint32_t height,
    uint32_t strideBytes,
    int64_t timestampUs,
    void* userData);

typedef void (__stdcall *UsbCam_StateCallback)(
    int32_t state,         // 0=Disconnected, 1=Connecting, 2=Connected, 3=Streaming, 4=Error
    const char* message,
    void* userData);

typedef void (__stdcall *UsbCam_HelloCallback)(
    const char* jsonInfo,
    void* userData);

typedef void (__stdcall *UsbCam_TelemetryCallback)(
    uint8_t batteryPercent,
    uint8_t thermalStatus,
    int16_t batteryTempTenthsC,
    uint16_t zoomHundredths,
    uint16_t maxZoomHundredths,
    uint8_t cameraFacing,
    uint8_t capabilitiesFlags,
    uint32_t droppedCaptureFrames,
    uint32_t encodedFpsTenths,
    uint32_t actualBitrateBps,
    void* userData);

#pragma pack(push, 4)
struct UsbCam_Stats {
    double   decodedFps;
    double   estimatedLatencyMs;   // Measured via PING/PONG clock sync (0 if no sync yet)
    double   decodeTimeMs;
    uint32_t bitrateBps;
    uint32_t droppedFrames;
    uint32_t totalDecodedFrames;
    uint32_t currentWidth;
    uint32_t currentHeight;
    int32_t  hwAccelActive;        // 1=Hardware DXVA/D3D11, 0=Software fallback
    int32_t  isConnected;
    int32_t  isStreaming;
    char     decoderName[128];
};
#pragma pack(pop)

USBCAM_API int32_t __stdcall UsbCam_Init(void);
USBCAM_API void    __stdcall UsbCam_Shutdown(void);

USBCAM_API void __stdcall UsbCam_SetPreviewCallback(UsbCam_PreviewCallback cb, void* userData);
USBCAM_API void __stdcall UsbCam_SetPreviewEnabled(int32_t enabled);
USBCAM_API void __stdcall UsbCam_SetStateCallback(UsbCam_StateCallback cb, void* userData);
USBCAM_API void __stdcall UsbCam_SetHelloCallback(UsbCam_HelloCallback cb, void* userData);
USBCAM_API void __stdcall UsbCam_SetTelemetryCallback(UsbCam_TelemetryCallback cb, void* userData);

USBCAM_API int32_t __stdcall UsbCam_ConnectAndStart(
    const char* host,
    uint16_t port,
    uint16_t width,
    uint16_t height,
    uint8_t  fps,
    uint8_t  cameraFacing,
    uint8_t  perfMode,
    uint32_t bitrateBps,
    uint16_t keyframeSec);

USBCAM_API void __stdcall UsbCam_Stop(void);

USBCAM_API int32_t __stdcall UsbCam_SendControl(uint16_t controlId, int32_t value);
USBCAM_API int32_t __stdcall UsbCam_RequestKeyframe(void);

USBCAM_API void __stdcall UsbCam_SetTransform(
    int32_t flipH,
    int32_t flipV,
    int32_t rotationDeg,
    int32_t brightness,
    int32_t contrast);

USBCAM_API void __stdcall UsbCam_GetStats(struct UsbCam_Stats* outStats);

#ifdef __cplusplus
}
#endif
