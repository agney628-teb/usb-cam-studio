// USB Cam Studio - Real-Time Native Video Engine
// Pipeline: TCP_NODELAY Annex-B H.264 -> Bounded latest-packet buffer ->
//           Windows Media Foundation H.264 MFT (D3D11/DXVA HW accel + SW fallback) ->
//           Fast Transform -> Shared Memory NV12 (Virtual Camera) + Optional BGRA Preview.

#define USBCAM_ENGINE_EXPORTS
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <strmif.h>
#include <codecapi.h>
#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <mutex>
#include <vector>
#include <string>
#include <thread>
#include <condition_variable>
#include <chrono>
#include <cstring>
#include <cstdio>

#include "UsbCamEngine.h"
#include "ColorConvert.h"
#include "../../protocol/UsbCamProtocol.h"
#include "../common/SharedFrameBuffer.h"
#include "../common/Logger.h"

// Ensure GUIDs are defined cleanly across both MinGW-w64 and MSVC
DEFINE_GUID(USBCAM_CLSID_CMSH264DecoderMFT,
    0x62ce7e72, 0x4c71, 0x4d20, 0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d);
DEFINE_GUID(USBCAM_IID_ICodecAPI,
    0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda);
DEFINE_GUID(USBCAM_CODECAPI_AVLowLatencyMode,
    0x9c27891a, 0xed7a, 0x40e1, 0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee);
DEFINE_GUID(USBCAM_MF_LOW_LATENCY,
    0x9c27891a, 0xed7a, 0x40e1, 0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee);
DEFINE_GUID(USBCAM_MF_SA_D3D11_AWARE,
    0x206b4fc8, 0xfcf9, 0x4c51, 0xaf, 0xe3, 0x97, 0x64, 0x36, 0x9e, 0x33, 0xa0);
DEFINE_GUID(USBCAM_MF_TRANSFORM_ASYNC_UNLOCK,
    0xe5666d6b, 0x3422, 0x4eb6, 0xa4, 0x21, 0xda, 0x7d, 0xb1, 0xf8, 0xe2, 0x07);
DEFINE_GUID(USBCAM_MFT_MESSAGE_NOTIFY_BEGIN_STREAMING_ID, 0,0,0,0,0,0,0,0,0,0,0);

namespace {

inline int64_t QpcNowUs() {
    static LARGE_INTEGER freq = {};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (now.QuadPart * 1000000LL) / freq.QuadPart;
}

template <typename T>
void SafeRelease(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

bool RecvExact(SOCKET s, uint8_t* buf, size_t len, const std::atomic<bool>& running) {
    size_t got = 0;
    while (got < len && running.load()) {
        int n = recv(s, reinterpret_cast<char*>(buf + got), static_cast<int>(len - got), 0);
        if (n > 0) {
            got += static_cast<size_t>(n);
        } else if (n == 0) {
            return false;
        } else {
            int err = WSAGetLastError();
            if (err == WSAETIMEDOUT) continue;
            return false;
        }
    }
    return got == len;
}

bool SendAll(SOCKET s, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    size_t sent = 0;
    while (sent < len) {
        int n = send(s, reinterpret_cast<const char*>(p + sent), static_cast<int>(len - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

// Parse H.264 SPS/PPS presence and check for IDR slice (type 5)
bool ContainsNalType(const uint8_t* data, size_t size, uint8_t targetType) {
    for (size_t i = 0; i + 4 < size; ++i) {
        if (data[i] == 0 && data[i + 1] == 0) {
            size_t scLen = 0;
            if (data[i + 2] == 1) scLen = 3;
            else if (i + 5 < size && data[i + 2] == 0 && data[i + 3] == 1) scLen = 4;
            if (scLen > 0) {
                uint8_t nalType = data[i + scLen] & 0x1F;
                if (nalType == targetType) return true;
                i += scLen;
            }
        }
    }
    return false;
}

struct VideoPacketItem {
    std::vector<uint8_t> data;
    uint64_t timestampUs = 0;
    uint16_t flags = 0;
    uint32_t seq = 0;
};

class H264MfDecoder {
public:
    H264MfDecoder() = default;
    ~H264MfDecoder() { Shutdown(); }

    bool Init(uint32_t width, uint32_t height, bool preferHw) {
        Shutdown();
        m_width = width;
        m_height = height;
        m_reqHeight = height;
        m_stride = width;
        m_hwActive = false;
        m_decoderName = "Uninitialized";

        if (preferHw && TryInitD3D11()) {
            if (TryCreateDecoder(true)) {
                m_hwActive = true;
                usbcam::LogMessage("Engine", "Initialized HW H.264 decoder: %s", m_decoderName.c_str());
                return true;
            }
            SafeRelease(m_dxgiManager);
            SafeRelease(m_d3dContext);
            SafeRelease(m_d3dDevice);
        }

        // Software fallback (always available on Windows 10/11)
        if (TryCreateDecoder(false)) {
            m_hwActive = false;
            usbcam::LogMessage("Engine", "Initialized SW H.264 decoder: %s", m_decoderName.c_str());
            return true;
        }

        usbcam::LogMessage("Engine", "Failed to create any H.264 MFT decoder.");
        return false;
    }

    bool IsHwAccel() const { return m_hwActive; }
    const std::string& DecoderName() const { return m_decoderName; }
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    uint32_t Stride() const { return m_stride; }

    // Feeds one Annex-B H.264 packet into MFT and extracts any ready NV12 frame(s).
    // Returns true if outNV12 contains a newly decoded frame.
    bool DecodePacket(const uint8_t* annexB, size_t size, int64_t tsUs,
                      std::vector<uint8_t>& outNV12, uint32_t& outW, uint32_t& outH,
                      uint32_t& outStride, double& outDecodeMs) {
        if (!m_decoder || !annexB || size == 0) return false;
        int64_t tStart = QpcNowUs();

        IMFSample* inSample = nullptr;
        IMFMediaBuffer* inBuf = nullptr;
        HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(size), &inBuf);
        if (FAILED(hr)) return false;

        BYTE* pData = nullptr;
        hr = inBuf->Lock(&pData, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            memcpy(pData, annexB, size);
            inBuf->Unlock();
            inBuf->SetCurrentLength(static_cast<DWORD>(size));
        } else {
            SafeRelease(inBuf);
            return false;
        }

        hr = MFCreateSample(&inSample);
        if (SUCCEEDED(hr)) {
            inSample->AddBuffer(inBuf);
            inSample->SetSampleTime(tsUs * 10LL); // 100ns units
            hr = m_decoder->ProcessInput(0, inSample, 0);
        }
        SafeRelease(inBuf);
        SafeRelease(inSample);

        if (FAILED(hr) && hr != MF_E_NOTACCEPTING) {
            return false;
        }

        bool gotFrame = false;
        for (int tries = 0; tries < 4; ++tries) {
            DWORD status = 0;
            MFT_OUTPUT_DATA_BUFFER outData = {};
            MFT_OUTPUT_STREAM_INFO info = {};
            m_decoder->GetOutputStreamInfo(0, &info);

            bool mftProvides = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            IMFSample* outSample = nullptr;
            if (!mftProvides) {
                DWORD cbSize = info.cbSize ? info.cbSize : (m_width * m_height * 2u);
                MFCreateSample(&outSample);
                IMFMediaBuffer* outBuf = nullptr;
                MFCreateMemoryBuffer(cbSize, &outBuf);
                outSample->AddBuffer(outBuf);
                SafeRelease(outBuf);
                outData.pSample = outSample;
            }

            hr = m_decoder->ProcessOutput(0, 1, &outData, &status);
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                SafeRelease(outData.pEvents);
                SafeRelease(outSample);
                if (!ConfigureOutputType()) break;
                continue;
            }
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                SafeRelease(outData.pEvents);
                SafeRelease(outSample);
                break;
            }
            if (SUCCEEDED(hr) && outData.pSample) {
                if (CopySampleToNV12(outData.pSample, outNV12, outW, outH, outStride)) {
                    gotFrame = true;
                }
            }
            SafeRelease(outData.pEvents);
            if (mftProvides) {
                SafeRelease(outData.pSample);
            } else {
                SafeRelease(outSample);
            }
            if (FAILED(hr)) break;
        }

        outDecodeMs = static_cast<double>(QpcNowUs() - tStart) / 1000.0;
        return gotFrame;
    }

    void Flush() {
        if (m_decoder) {
            m_decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        }
    }

    void Shutdown() {
        if (m_decoder) {
            m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            SafeRelease(m_decoder);
        }
        SafeRelease(m_dxgiManager);
        SafeRelease(m_d3dContext);
        SafeRelease(m_d3dDevice);
        m_hwActive = false;
    }

private:
    bool TryInitD3D11() {
        D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
        D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
        UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                       levels, 3, D3D11_SDK_VERSION,
                                       &m_d3dDevice, &chosen, &m_d3dContext);
        if (FAILED(hr)) {
            flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   levels, 3, D3D11_SDK_VERSION,
                                   &m_d3dDevice, &chosen, &m_d3dContext);
            if (FAILED(hr)) return false;
        }

        ID3D10Multithread* mt = nullptr;
        if (SUCCEEDED(m_d3dDevice->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&mt)))) {
            mt->SetMultithreadProtected(TRUE);
            SafeRelease(mt);
        }

        hr = MFCreateDXGIDeviceManager(&m_resetToken, &m_dxgiManager);
        if (FAILED(hr)) return false;
        hr = m_dxgiManager->ResetDevice(m_d3dDevice, m_resetToken);
        return SUCCEEDED(hr);
    }

    bool TryCreateDecoder(bool tryHw) {
        HRESULT hr = CoCreateInstance(USBCAM_CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof(IMFTransform), reinterpret_cast<void**>(&m_decoder));
        if (FAILED(hr) || !m_decoder) return false;

        IMFAttributes* attrs = nullptr;
        if (SUCCEEDED(m_decoder->GetAttributes(&attrs)) && attrs) {
            // Set MF_LOW_LATENCY directly on the MFT attributes as well as ICodecAPI
            attrs->SetUINT32(USBCAM_MF_LOW_LATENCY, 1);
            UINT32 d3dAware = 0;
            attrs->GetUINT32(USBCAM_MF_SA_D3D11_AWARE, &d3dAware);
            if (tryHw && d3dAware && m_dxgiManager) {
                HRESULT hrMgr = m_decoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                                          reinterpret_cast<ULONG_PTR>(m_dxgiManager));
                if (FAILED(hrMgr)) {
                    SafeRelease(attrs);
                    SafeRelease(m_decoder);
                    return false;
                }
                m_decoderName = "Microsoft H264 MFT (D3D11/DXVA HW)";
            } else if (tryHw) {
                SafeRelease(attrs);
                SafeRelease(m_decoder);
                return false;
            } else {
                m_decoderName = "Microsoft H264 MFT (Software)";
            }
            SafeRelease(attrs);
        } else if (tryHw) {
            SafeRelease(m_decoder);
            return false;
        } else {
            m_decoderName = "Microsoft H264 MFT (Software)";
        }

        // Enable real-time low-latency mode (disables decoder frame reordering buffer)
        ICodecAPI* codecApi = nullptr;
        if (SUCCEEDED(m_decoder->QueryInterface(USBCAM_IID_ICodecAPI, reinterpret_cast<void**>(&codecApi))) && codecApi) {
            VARIANT var;
            VariantInit(&var);
            var.vt = VT_BOOL;
            var.boolVal = VARIANT_TRUE;
            codecApi->SetValue(&USBCAM_CODECAPI_AVLowLatencyMode, &var);
            SafeRelease(codecApi);
        }

        // Configure H.264 input type
        IMFMediaType* inType = nullptr;
        hr = MFCreateMediaType(&inType);
        if (FAILED(hr)) { SafeRelease(m_decoder); return false; }
        inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        MFSetAttributeSize(inType, MF_MT_FRAME_SIZE, m_width, m_height);
        inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = m_decoder->SetInputType(0, inType, 0);
        SafeRelease(inType);
        if (FAILED(hr)) { SafeRelease(m_decoder); return false; }

        if (!ConfigureOutputType()) {
            SafeRelease(m_decoder);
            return false;
        }

        m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        return true;
    }

    bool ConfigureOutputType() {
        for (DWORD i = 0; ; ++i) {
            IMFMediaType* outType = nullptr;
            HRESULT hr = m_decoder->GetOutputAvailableType(0, i, &outType);
            if (FAILED(hr)) break;
            GUID subtype = {};
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (subtype == MFVideoFormat_NV12) {
                hr = m_decoder->SetOutputType(0, outType, 0);
                if (SUCCEEDED(hr)) {
                    UINT32 w = 0, h = 0;
                    if (SUCCEEDED(MFGetAttributeSize(outType, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
                        m_width = w;
                        m_height = h;
                    }
                    UINT32 stride = 0;
                    if (SUCCEEDED(outType->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) && stride >= m_width) {
                        m_stride = stride;
                    } else {
                        m_stride = m_width;
                    }
                    SafeRelease(outType);
                    return true;
                }
            }
            SafeRelease(outType);
        }
        return false;
    }

    bool CopySampleToNV12(IMFSample* sample, std::vector<uint8_t>& outNV12,
                          uint32_t& outW, uint32_t& outH, uint32_t& outStride) {
        IMFMediaBuffer* buf = nullptr;
        HRESULT hr = sample->ConvertToContiguousBuffer(&buf);
        if (FAILED(hr) || !buf) return false;

        // Read actual negotiated width/height from current output media type
        IMFMediaType* curType = nullptr;
        if (SUCCEEDED(m_decoder->GetOutputCurrentType(0, &curType)) && curType) {
            UINT32 w = 0, h = 0;
            if (SUCCEEDED(MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
                m_width = w; m_height = h;
            }
            UINT32 stride = 0;
            if (SUCCEEDED(curType->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) && stride >= m_width) {
                m_stride = stride;
            } else {
                m_stride = m_width;
            }
            SafeRelease(curType);
        }

        bool copied = false;
        IMF2DBuffer* buf2d = nullptr;
        if (SUCCEEDED(buf->QueryInterface(__uuidof(IMF2DBuffer), reinterpret_cast<void**>(&buf2d))) && buf2d) {
            BYTE* scan0 = nullptr;
            LONG pitch = 0;
            if (SUCCEEDED(buf2d->Lock2D(&scan0, &pitch)) && scan0 && pitch > 0) {
                uint32_t validH = (m_height == 1088 && m_reqHeight == 1080) ? 1080 : m_height;
                size_t dstSize = static_cast<size_t>(m_width) * validH * 3u / 2u;
                outNV12.resize(dstSize);
                uint8_t* dstY = outNV12.data();
                uint8_t* dstUV = dstY + static_cast<size_t>(m_width) * validH;
                for (uint32_t y = 0; y < validH; ++y) {
                    memcpy(dstY + static_cast<size_t>(y) * m_width, scan0 + static_cast<size_t>(y) * pitch, m_width);
                }
                const uint8_t* srcUV = scan0 + static_cast<size_t>(pitch) * m_height;
                for (uint32_t y = 0; y < validH / 2u; ++y) {
                    memcpy(dstUV + static_cast<size_t>(y) * m_width, srcUV + static_cast<size_t>(y) * pitch, m_width);
                }
                buf2d->Unlock2D();
                outW = m_width; outH = validH; outStride = m_width;
                copied = true;
            }
            SafeRelease(buf2d);
        }

        if (!copied) {
            BYTE* pData = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(buf->Lock(&pData, &maxLen, &curLen)) && pData) {
                size_t needed = static_cast<size_t>(m_stride) * m_height * 3u / 2u;
                if (curLen >= needed || curLen >= static_cast<size_t>(m_width) * m_height * 3u / 2u) {
                    uint32_t actualStride = (curLen >= needed) ? m_stride : m_width;
                    uint32_t validH = (m_height == 1088 && m_reqHeight == 1080) ? 1080 : m_height;
                    size_t dstSize = static_cast<size_t>(m_width) * validH * 3u / 2u;
                    outNV12.resize(dstSize);
                    uint8_t* dstY = outNV12.data();
                    uint8_t* dstUV = dstY + static_cast<size_t>(m_width) * validH;
                    for (uint32_t y = 0; y < validH; ++y) {
                        memcpy(dstY + static_cast<size_t>(y) * m_width, pData + static_cast<size_t>(y) * actualStride, m_width);
                    }
                    const uint8_t* srcUV = pData + static_cast<size_t>(actualStride) * m_height;
                    for (uint32_t y = 0; y < validH / 2u; ++y) {
                        memcpy(dstUV + static_cast<size_t>(y) * m_width, srcUV + static_cast<size_t>(y) * actualStride, m_width);
                    }
                    outW = m_width; outH = validH; outStride = m_width;
                    copied = true;
                }
                buf->Unlock();
            }
        }

        SafeRelease(buf);
        return copied;
    }

    IMFTransform*          m_decoder = nullptr;
    ID3D11Device*          m_d3dDevice = nullptr;
    ID3D11DeviceContext*   m_d3dContext = nullptr;
    IMFDXGIDeviceManager*  m_dxgiManager = nullptr;
    UINT                   m_resetToken = 0;
    uint32_t               m_width = 1280;
    uint32_t               m_height = 720;
    uint32_t               m_reqHeight = 720;
    uint32_t               m_stride = 1280;
    bool                   m_hwActive = false;
    std::string            m_decoderName;
};

struct EngineState {
    std::atomic<bool> initialized{false};
    std::atomic<bool> running{false};
    std::atomic<bool> previewEnabled{true};

    std::mutex cbMutex;
    UsbCam_PreviewCallback   previewCb = nullptr;   void* previewUser = nullptr;
    UsbCam_StateCallback     stateCb = nullptr;     void* stateUser = nullptr;
    UsbCam_HelloCallback     helloCb = nullptr;     void* helloUser = nullptr;
    UsbCam_TelemetryCallback telemetryCb = nullptr; void* telemetryUser = nullptr;

    std::mutex sendMutex;
    SOCKET sock = INVALID_SOCKET;

    std::thread netThread;
    std::thread decThread;

    // Bounded packet queue (max 3 pending NAL packets for ultra-low latency; drops stale deltas on pressure)
    std::mutex qMutex;
    std::condition_variable qCv;
    std::vector<VideoPacketItem> packetQueue;
    std::vector<uint8_t> cachedCsd;
    bool waitingForKeyframe = true;

    // Transform settings
    std::atomic<int32_t> flipH{0};
    std::atomic<int32_t> flipV{0};
    std::atomic<int32_t> rotationDeg{0};
    std::atomic<int32_t> brightness{0};
    std::atomic<int32_t> contrast{0};

    // Real-time stats
    std::mutex statsMutex;
    UsbCam_Stats stats = {};
    int64_t clockOffsetUs = 0;
    bool    hasClockSync = false;
    int64_t bestRttUs = INT64_MAX;
    int64_t lastBitrateTickUs = 0;
    uint64_t bytesInWindow = 0;
    uint32_t framesInWindow = 0;
    int64_t lastFpsTickUs = 0;

    usbcam::SharedFrameWriter shmWriter;

    void NotifyState(int32_t state, const char* msg) {
        UsbCam_StateCallback cb = nullptr; void* ud = nullptr;
        { std::lock_guard<std::mutex> lk(cbMutex); cb = stateCb; ud = stateUser; }
        if (cb) cb(state, msg, ud);
    }

    bool SendPacket(uint8_t type, uint16_t flags, const void* payload, uint32_t payloadSize) {
        std::lock_guard<std::mutex> lk(sendMutex);
        if (sock == INVALID_SOCKET) return false;
        usbcam::PacketHeader hdr = {};
        hdr.magic = usbcam::PROTOCOL_MAGIC;
        hdr.version = usbcam::PROTOCOL_VERSION;
        hdr.type = type;
        hdr.flags = flags;
        hdr.timestampUs = static_cast<uint64_t>(QpcNowUs());
        hdr.sequence = 0;
        hdr.payloadSize = payloadSize;
        if (!SendAll(sock, &hdr, sizeof(hdr))) return false;
        if (payloadSize > 0 && payload) {
            if (!SendAll(sock, payload, payloadSize)) return false;
        }
        return true;
    }
};

EngineState g_engine;

void DecodeLoop(uint16_t reqWidth, uint16_t reqHeight, uint8_t reqFps, uint8_t perfMode) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    H264MfDecoder decoder;
    bool preferHw = (perfMode != usbcam::PERF_HIGH_QUALITY) ? true : true;
    if (!decoder.Init(reqWidth, reqHeight, preferHw)) {
        g_engine.NotifyState(4, "Failed to initialize H.264 decoder (Media Foundation).");
        CoUninitialize();
        return;
    }

    {
        std::lock_guard<std::mutex> lk(g_engine.statsMutex);
        g_engine.stats.hwAccelActive = decoder.IsHwAccel() ? 1 : 0;
        strncpy(g_engine.stats.decoderName, decoder.DecoderName().c_str(), sizeof(g_engine.stats.decoderName) - 1);
    }

    std::vector<uint8_t> decodedNV12;
    std::vector<uint8_t> transformNV12;
    std::vector<uint8_t> previewBGRA;
    std::vector<uint8_t> mergedBuf;

    g_engine.shmWriter.SetActive(true, reqWidth, reqHeight, reqFps);
    int64_t lastDecodedUs = QpcNowUs();
    int64_t lastIdrReqUs = 0;

    while (g_engine.running.load()) {
        VideoPacketItem pkt;
        bool hasPkt = false;
        {
            std::unique_lock<std::mutex> lk(g_engine.qMutex);
            g_engine.qCv.wait_for(lk, std::chrono::milliseconds(50), [] {
                return !g_engine.running.load() || !g_engine.packetQueue.empty();
            });
            if (!g_engine.running.load()) break;
            if (!g_engine.packetQueue.empty()) {
                pkt = std::move(g_engine.packetQueue.front());
                g_engine.packetQueue.erase(g_engine.packetQueue.begin());
                hasPkt = true;
            }
        }
        if (!hasPkt) {
            int64_t idleNowUs = QpcNowUs();
            // Request an IDR keyframe if no frame has decoded for >1.5s while connected
            if ((idleNowUs - lastDecodedUs) > 1500000 && (idleNowUs - lastIdrReqUs) > 1000000) {
                lastIdrReqUs = idleNowUs;
                g_engine.SendPacket(usbcam::PKT_REQUEST_KEYFRAME, 0, nullptr, 0);
            }
            g_engine.shmWriter.Heartbeat();
            continue;
        }

        const uint8_t* feedPtr = pkt.data.data();
        size_t feedSize = pkt.data.size();

        bool isKeyframe = (pkt.flags & usbcam::FLAG_KEYFRAME) != 0 || ContainsNalType(feedPtr, feedSize, 5);
        if (isKeyframe && !g_engine.cachedCsd.empty() && !ContainsNalType(feedPtr, feedSize, 7)) {
            std::lock_guard<std::mutex> lk(g_engine.qMutex);
            mergedBuf.clear();
            mergedBuf.insert(mergedBuf.end(), g_engine.cachedCsd.begin(), g_engine.cachedCsd.end());
            mergedBuf.insert(mergedBuf.end(), pkt.data.begin(), pkt.data.end());
            feedPtr = mergedBuf.data();
            feedSize = mergedBuf.size();
        }

        uint32_t outW = 0, outH = 0, outStride = 0;
        double decodeMs = 0.0;
        bool gotFrame = decoder.DecodePacket(feedPtr, feedSize, static_cast<int64_t>(pkt.timestampUs),
                                             decodedNV12, outW, outH, outStride, decodeMs);
        if (!gotFrame || outW == 0 || outH == 0) {
            int64_t failNowUs = QpcNowUs();
            if ((failNowUs - lastDecodedUs) > 1500000 && (failNowUs - lastIdrReqUs) > 1000000) {
                lastIdrReqUs = failNowUs;
                g_engine.SendPacket(usbcam::PKT_REQUEST_KEYFRAME, 0, nullptr, 0);
            }
            continue;
        }
        lastDecodedUs = QpcNowUs();

        bool fh = g_engine.flipH.load() != 0;
        bool fv = g_engine.flipV.load() != 0;
        int  rot = g_engine.rotationDeg.load();
        int  bri = g_engine.brightness.load();
        int  con = g_engine.contrast.load();

        const uint8_t* finalNV12 = decodedNV12.data();
        uint32_t finalW = outW, finalH = outH;
        if (fh || fv || (rot % 360) != 0 || bri != 0 || con != 0) {
            transformNV12.resize(static_cast<size_t>(outW) * outH * 3u / 2u);
            usbcam::TransformNV12(decodedNV12.data(), outW, outH, outStride,
                                  transformNV12.data(), finalW, finalH, fh, fv, rot, bri, con);
            finalNV12 = transformNV12.data();
        }

        // Publish directly to shared memory for DirectShow Virtual Camera
        g_engine.shmWriter.WriteNV12(finalNV12, finalW, finalH, finalW, static_cast<int64_t>(pkt.timestampUs));

        // Optional BGRA32 preview callback (skipped when preview is disabled to save CPU/RAM)
        if (g_engine.previewEnabled.load()) {
            UsbCam_PreviewCallback cb = nullptr; void* ud = nullptr;
            { std::lock_guard<std::mutex> lk(g_engine.cbMutex); cb = g_engine.previewCb; ud = g_engine.previewUser; }
            if (cb) {
                uint32_t strideBGRA = finalW * 4u;
                previewBGRA.resize(static_cast<size_t>(strideBGRA) * finalH);
                usbcam::NV12ToBGRA32(finalNV12, finalW, finalH, previewBGRA.data(), strideBGRA, false);
                cb(previewBGRA.data(), finalW, finalH, strideBGRA, static_cast<int64_t>(pkt.timestampUs), ud);
            }
        }

        // Update real measured performance metrics
        int64_t nowUs = QpcNowUs();
        {
            std::lock_guard<std::mutex> lk(g_engine.statsMutex);
            g_engine.stats.totalDecodedFrames++;
            g_engine.stats.decodeTimeMs = g_engine.stats.decodeTimeMs * 0.8 + decodeMs * 0.2;
            g_engine.stats.currentWidth = finalW;
            g_engine.stats.currentHeight = finalH;
            g_engine.stats.isStreaming = 1;
            g_engine.framesInWindow++;

            if (g_engine.lastFpsTickUs == 0) g_engine.lastFpsTickUs = nowUs;
            int64_t dtUs = nowUs - g_engine.lastFpsTickUs;
            if (dtUs >= 500000) {
                g_engine.stats.decodedFps = (g_engine.framesInWindow * 1000000.0) / static_cast<double>(dtUs);
                g_engine.framesInWindow = 0;
                g_engine.lastFpsTickUs = nowUs;
            }

            if (g_engine.hasClockSync && pkt.timestampUs > 0) {
                int64_t estDeviceNowUs = nowUs + g_engine.clockOffsetUs;
                double latMs = static_cast<double>(estDeviceNowUs - static_cast<int64_t>(pkt.timestampUs)) / 1000.0;
                if (latMs >= 0.5 && latMs < 2000.0) {
                    if (g_engine.stats.estimatedLatencyMs <= 0.1) g_engine.stats.estimatedLatencyMs = latMs;
                    else g_engine.stats.estimatedLatencyMs = g_engine.stats.estimatedLatencyMs * 0.75 + latMs * 0.25;
                }
            }
        }
    }

    decoder.Shutdown();
    g_engine.shmWriter.SetActive(false, 0, 0, 0);
    CoUninitialize();
}

void NetworkLoop(std::string host, uint16_t port, usbcam::StartStreamPayload startReq) {
    g_engine.NotifyState(1, "Connecting to Android companion app over USB...");

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        g_engine.NotifyState(4, "Failed to create TCP socket.");
        g_engine.running.store(false);
        return;
    }

    int nodelay = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    int rcvBuf = 128 * 1024; // bounded socket buffer avoids stale kernel-side latency queue
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));
    DWORD rcvTimeoutMs = 400;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeoutMs), sizeof(rcvTimeoutMs));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, host.c_str(), &addr.sin_addr);

    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        g_engine.NotifyState(4, "Could not connect to USB Cam Studio on phone. Make sure the Android app is open.");
        g_engine.running.store(false);
        return;
    }

    {
        std::lock_guard<std::mutex> lk(g_engine.sendMutex);
        g_engine.sock = s;
    }
    {
        std::lock_guard<std::mutex> lk(g_engine.statsMutex);
        g_engine.stats.isConnected = 1;
        g_engine.hasClockSync = false;
        g_engine.bestRttUs = INT64_MAX;
        g_engine.bytesInWindow = 0;
        g_engine.lastBitrateTickUs = QpcNowUs();
    }

    g_engine.NotifyState(2, "Connected over USB. Starting camera stream...");

    // Send START_STREAM command + initial PING for clock sync
    g_engine.SendPacket(usbcam::PKT_START_STREAM, 0, &startReq, sizeof(startReq));
    usbcam::PingPongPayload ping = { static_cast<uint64_t>(QpcNowUs()), 0 };
    g_engine.SendPacket(usbcam::PKT_PING, 0, &ping, sizeof(ping));

    int64_t lastPingUs = QpcNowUs();
    std::vector<uint8_t> payload;
    const size_t maxQueueLen = (startReq.perfMode == usbcam::PERF_ULTRA_LOW_LATENCY) ? 1 :
                               (startReq.perfMode == usbcam::PERF_BALANCED ? 2 : 3);

    while (g_engine.running.load()) {
        int64_t nowUs = QpcNowUs();
        if (nowUs - lastPingUs >= 500000) {
            usbcam::PingPongPayload p = { static_cast<uint64_t>(nowUs), 0 };
            g_engine.SendPacket(usbcam::PKT_PING, 0, &p, sizeof(p));
            lastPingUs = nowUs;
        }

        usbcam::PacketHeader hdr = {};
        if (!RecvExact(s, reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr), g_engine.running)) {
            if (g_engine.running.load()) {
                g_engine.NotifyState(0, "USB stream disconnected.");
            }
            break;
        }

        if (hdr.magic != usbcam::PROTOCOL_MAGIC || hdr.version != usbcam::PROTOCOL_VERSION ||
            hdr.payloadSize > usbcam::MAX_PAYLOAD_SIZE) {
            g_engine.NotifyState(4, "Protocol framing error — stream closed.");
            break;
        }

        if (hdr.payloadSize > 0) {
            payload.resize(hdr.payloadSize);
            if (!RecvExact(s, payload.data(), hdr.payloadSize, g_engine.running)) break;
        }

        switch (hdr.type) {
            case usbcam::PKT_HELLO: {
                std::string json(reinterpret_cast<const char*>(payload.data()), hdr.payloadSize);
                UsbCam_HelloCallback cb = nullptr; void* ud = nullptr;
                { std::lock_guard<std::mutex> lk(g_engine.cbMutex); cb = g_engine.helloCb; ud = g_engine.helloUser; }
                if (cb) cb(json.c_str(), ud);
                break;
            }
            case usbcam::PKT_VIDEO_PACKET: {
                // Measure real bitrate
                {
                    std::lock_guard<std::mutex> lk(g_engine.statsMutex);
                    g_engine.bytesInWindow += hdr.payloadSize + sizeof(hdr);
                    int64_t dt = QpcNowUs() - g_engine.lastBitrateTickUs;
                    if (dt >= 500000) {
                        g_engine.stats.bitrateBps = static_cast<uint32_t>(
                            (g_engine.bytesInWindow * 8ULL * 1000000ULL) / static_cast<uint64_t>(dt));
                        g_engine.bytesInWindow = 0;
                        g_engine.lastBitrateTickUs = QpcNowUs();
                    }
                    if (g_engine.stats.isStreaming == 0) {
                        g_engine.stats.isStreaming = 1;
                    }
                }

                if ((hdr.flags & usbcam::FLAG_CODEC_CONFIG) != 0) {
                    std::lock_guard<std::mutex> lk(g_engine.qMutex);
                    g_engine.cachedCsd.assign(payload.begin(), payload.end());
                    g_engine.NotifyState(3, "Streaming live");
                } else if ((hdr.flags & usbcam::FLAG_KEYFRAME) != 0) {
                    g_engine.NotifyState(3, "Streaming live");
                }

                // Latest-frame priority: if decode queue is full, drop outdated non-keyframe deltas
                VideoPacketItem item;
                item.data.assign(payload.begin(), payload.end());
                item.timestampUs = hdr.timestampUs;
                item.flags = hdr.flags;
                item.seq = hdr.sequence;

                bool needIdr = false;
                {
                    std::lock_guard<std::mutex> lk(g_engine.qMutex);
                    bool isKey = (hdr.flags & usbcam::FLAG_KEYFRAME) != 0 ||
                                 (hdr.flags & usbcam::FLAG_CODEC_CONFIG) != 0;
                    if (g_engine.packetQueue.size() >= maxQueueLen) {
                        if (isKey) {
                            // Fresh keyframe arrived: clear all outdated buffered frames immediately
                            std::lock_guard<std::mutex> slk(g_engine.statsMutex);
                            g_engine.stats.droppedFrames += static_cast<uint32_t>(g_engine.packetQueue.size());
                            g_engine.packetQueue.clear();
                            g_engine.waitingForKeyframe = false;
                        } else {
                            // Drop oldest non-keyframe to avoid building up latency queue
                            g_engine.packetQueue.erase(g_engine.packetQueue.begin());
                            std::lock_guard<std::mutex> slk(g_engine.statsMutex);
                            g_engine.stats.droppedFrames++;
                            if (g_engine.stats.droppedFrames % 15 == 0) needIdr = true;
                        }
                    }
                    g_engine.packetQueue.push_back(std::move(item));
                }
                g_engine.qCv.notify_one();
                if (needIdr) {
                    g_engine.SendPacket(usbcam::PKT_REQUEST_KEYFRAME, 0, nullptr, 0);
                }
                break;
            }
            case usbcam::PKT_TELEMETRY: {
                if (hdr.payloadSize >= sizeof(usbcam::TelemetryPayload)) {
                    const auto* t = reinterpret_cast<const usbcam::TelemetryPayload*>(payload.data());
                    UsbCam_TelemetryCallback cb = nullptr; void* ud = nullptr;
                    { std::lock_guard<std::mutex> lk(g_engine.cbMutex); cb = g_engine.telemetryCb; ud = g_engine.telemetryUser; }
                    if (cb) {
                        cb(t->batteryPercent, t->thermalStatus, t->batteryTempTenthsC,
                           t->zoomHundredths, t->maxZoomHundredths, t->cameraFacing,
                           t->capabilitiesFlags, t->droppedCaptureFrames,
                           t->encodedFpsTenths, t->actualBitrateBps, ud);
                    }
                }
                break;
            }
            case usbcam::PKT_PONG: {
                if (hdr.payloadSize >= sizeof(usbcam::PingPongPayload)) {
                    const auto* pong = reinterpret_cast<const usbcam::PingPongPayload*>(payload.data());
                    int64_t t2 = QpcNowUs();
                    int64_t rtt = t2 - static_cast<int64_t>(pong->hostTimestampUs);
                    if (rtt >= 0 && rtt < 500000) {
                        std::lock_guard<std::mutex> lk(g_engine.statsMutex);
                        // Keep minimum-RTT clock offset estimate (NTP-style) to avoid jitter bias
                        if (!g_engine.hasClockSync || rtt <= g_engine.bestRttUs) {
                            g_engine.bestRttUs = rtt;
                            g_engine.clockOffsetUs = static_cast<int64_t>(pong->deviceTimestampUs) -
                                                     (static_cast<int64_t>(pong->hostTimestampUs) + rtt / 2);
                            g_engine.hasClockSync = true;
                        } else {
                            // Slowly decay bestRttUs so offset tracks clock drift over long sessions
                            g_engine.bestRttUs += 100;
                        }
                    }
                }
                break;
            }
            case usbcam::PKT_ERROR: {
                std::string msg(reinterpret_cast<const char*>(payload.data()), hdr.payloadSize);
                g_engine.NotifyState(4, msg.c_str());
                break;
            }
            default:
                break;
        }
    }

    // Graceful teardown
    g_engine.SendPacket(usbcam::PKT_STOP_STREAM, 0, nullptr, 0);
    {
        std::lock_guard<std::mutex> lk(g_engine.sendMutex);
        if (g_engine.sock != INVALID_SOCKET) {
            closesocket(g_engine.sock);
            g_engine.sock = INVALID_SOCKET;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_engine.statsMutex);
        g_engine.stats.isConnected = 0;
        g_engine.stats.isStreaming = 0;
        g_engine.stats.decodedFps = 0.0;
        g_engine.stats.bitrateBps = 0;
        g_engine.stats.estimatedLatencyMs = 0.0;
    }
    g_engine.running.store(false);
    g_engine.qCv.notify_all();
}

} // namespace

// ============================================================================
// C ABI Exports
// ============================================================================

extern "C" {

USBCAM_API int32_t __stdcall UsbCam_Init(void) {
    if (g_engine.initialized.load()) return 1;

    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        WSACleanup();
        return 0;
    }

    if (!g_engine.shmWriter.OpenOrCreate()) {
        usbcam::LogMessage("Engine", "Warning: could not open shared memory buffer.");
    }

    g_engine.initialized.store(true);
    usbcam::LogMessage("Engine", "UsbCamStudioEngine initialized.");
    return 1;
}

USBCAM_API void __stdcall UsbCam_Shutdown(void) {
    UsbCam_Stop();
    if (!g_engine.initialized.load()) return;
    g_engine.shmWriter.Close();
    MFShutdown();
    WSACleanup();
    g_engine.initialized.store(false);
}

USBCAM_API void __stdcall UsbCam_SetPreviewCallback(UsbCam_PreviewCallback cb, void* userData) {
    std::lock_guard<std::mutex> lk(g_engine.cbMutex);
    g_engine.previewCb = cb;
    g_engine.previewUser = userData;
}

USBCAM_API void __stdcall UsbCam_SetPreviewEnabled(int32_t enabled) {
    g_engine.previewEnabled.store(enabled != 0);
}

USBCAM_API void __stdcall UsbCam_SetStateCallback(UsbCam_StateCallback cb, void* userData) {
    std::lock_guard<std::mutex> lk(g_engine.cbMutex);
    g_engine.stateCb = cb;
    g_engine.stateUser = userData;
}

USBCAM_API void __stdcall UsbCam_SetHelloCallback(UsbCam_HelloCallback cb, void* userData) {
    std::lock_guard<std::mutex> lk(g_engine.cbMutex);
    g_engine.helloCb = cb;
    g_engine.helloUser = userData;
}

USBCAM_API void __stdcall UsbCam_SetTelemetryCallback(UsbCam_TelemetryCallback cb, void* userData) {
    std::lock_guard<std::mutex> lk(g_engine.cbMutex);
    g_engine.telemetryCb = cb;
    g_engine.telemetryUser = userData;
}

USBCAM_API int32_t __stdcall UsbCam_ConnectAndStart(
    const char* host, uint16_t port, uint16_t width, uint16_t height,
    uint8_t fps, uint8_t cameraFacing, uint8_t perfMode,
    uint32_t bitrateBps, uint16_t keyframeSec) {
    if (!g_engine.initialized.load()) {
        if (!UsbCam_Init()) return 0;
    }
    UsbCam_Stop();

    {
        std::lock_guard<std::mutex> lk(g_engine.qMutex);
        g_engine.packetQueue.clear();
        g_engine.cachedCsd.clear();
        g_engine.waitingForKeyframe = true;
    }
    {
        std::lock_guard<std::mutex> lk(g_engine.statsMutex);
        ZeroMemory(&g_engine.stats, sizeof(g_engine.stats));
        g_engine.framesInWindow = 0;
        g_engine.lastFpsTickUs = 0;
        g_engine.bytesInWindow = 0;
        g_engine.lastBitrateTickUs = 0;
    }

    usbcam::StartStreamPayload req = {};
    req.width = width ? width : 1280;
    req.height = height ? height : 720;
    req.fps = fps ? fps : 30;
    req.codec = usbcam::CODEC_H264;
    req.cameraFacing = cameraFacing;
    req.perfMode = perfMode;
    req.bitrateBps = bitrateBps ? bitrateBps : 6000000u;
    req.keyframeSec = keyframeSec ? keyframeSec : 1u;

    g_engine.running.store(true);
    std::string hostStr = (host && host[0]) ? host : "127.0.0.1";
    g_engine.decThread = std::thread(DecodeLoop, req.width, req.height, req.fps, req.perfMode);
    g_engine.netThread = std::thread(NetworkLoop, hostStr, port ? port : usbcam::DEFAULT_STREAM_PORT, req);
    return 1;
}

USBCAM_API void __stdcall UsbCam_Stop(void) {
    g_engine.running.store(false);
    g_engine.qCv.notify_all();
    {
        std::lock_guard<std::mutex> lk(g_engine.sendMutex);
        if (g_engine.sock != INVALID_SOCKET) {
            shutdown(g_engine.sock, SD_BOTH);
            closesocket(g_engine.sock);
            g_engine.sock = INVALID_SOCKET;
        }
    }
    if (g_engine.netThread.joinable()) g_engine.netThread.join();
    if (g_engine.decThread.joinable()) g_engine.decThread.join();
    g_engine.shmWriter.SetActive(false, 0, 0, 0);
}

USBCAM_API int32_t __stdcall UsbCam_SendControl(uint16_t controlId, int32_t value) {
    usbcam::CameraControlPayload ctrl = {};
    ctrl.controlId = controlId;
    ctrl.value = value;
    return g_engine.SendPacket(usbcam::PKT_CAMERA_CONTROL, 0, &ctrl, sizeof(ctrl)) ? 1 : 0;
}

USBCAM_API int32_t __stdcall UsbCam_RequestKeyframe(void) {
    return g_engine.SendPacket(usbcam::PKT_REQUEST_KEYFRAME, 0, nullptr, 0) ? 1 : 0;
}

USBCAM_API void __stdcall UsbCam_SetTransform(
    int32_t flipH, int32_t flipV, int32_t rotationDeg,
    int32_t brightness, int32_t contrast) {
    g_engine.flipH.store(flipH);
    g_engine.flipV.store(flipV);
    g_engine.rotationDeg.store(rotationDeg);
    g_engine.brightness.store(brightness);
    g_engine.contrast.store(contrast);
}

USBCAM_API void __stdcall UsbCam_GetStats(struct UsbCam_Stats* outStats) {
    if (!outStats) return;
    std::lock_guard<std::mutex> lk(g_engine.statsMutex);
    *outStats = g_engine.stats;
}

} // extern "C"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}
