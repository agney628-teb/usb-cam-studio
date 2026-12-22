// USB Cam Studio - Pure-COM DirectShow Virtual Camera Source Filter
// Appears as "USB Cam Studio Virtual Camera" in Streamlabs OBS, OBS Studio,
// Zoom, Microsoft Teams, Google Meet, and other DirectShow capture clients.
//
// Zero dependency on legacy DirectShow BaseClasses; builds cleanly on both
// MinGW-w64 (GCC) and MSVC.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <dshow.h>
#include <strmif.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmsystem.h>
#include <olectl.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <cstring>
#include <cstdio>
#include <cstdint>
#include <climits>

#include "UsbCamStudioVCam.h"
#include "../common/SharedFrameBuffer.h"
#include "../common/Logger.h"
#include "../engine/ColorConvert.h"

// Define GUIDs explicitly for clean linking on MinGW-w64 and MSVC
DEFINE_GUID(VCAM_CLSID_VideoInputDeviceCategory,
    0x860bb310, 0x5d01, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
DEFINE_GUID(VCAM_CLSID_MemoryAllocator,
    0x1e651cc0, 0xb199, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(VCAM_MEDIATYPE_Video,
    0x73646976, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(VCAM_MEDIASUBTYPE_NV12,
    0x3231564e, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(VCAM_MEDIASUBTYPE_YUY2,
    0x32595559, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(VCAM_MEDIASUBTYPE_RGB32,
    0xe436eb7e, 0x524f, 0x11ce, 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70);
DEFINE_GUID(VCAM_FORMAT_VideoInfo,
    0x05589f80, 0xc356, 0x11ce, 0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a);
DEFINE_GUID(VCAM_AMPROPSETID_Pin,
    0x9b00f101, 0x1567, 0x11d1, 0xb3, 0xf1, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5);
DEFINE_GUID(VCAM_PIN_CATEGORY_CAPTURE,
    0xfb6c4281, 0x0353, 0x11d1, 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba);

namespace {

HMODULE g_hModule = nullptr;
std::atomic<LONG> g_objCount{0};
std::atomic<LONG> g_lockCount{0};

struct VideoFormatSpec {
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    enum Kind { FMT_NV12 = 0, FMT_YUY2 = 1, FMT_RGB32 = 2 } kind;
};

// Priority order: NV12 (native, zero conversion in OBS/Streamlabs) -> YUY2 -> RGB32
static const VideoFormatSpec kSupportedFormats[] = {
    // NV12
    { 1280, 720,  30, VideoFormatSpec::FMT_NV12 },
    { 1280, 720,  60, VideoFormatSpec::FMT_NV12 },
    { 1280, 720,  24, VideoFormatSpec::FMT_NV12 },
    { 1920, 1080, 30, VideoFormatSpec::FMT_NV12 },
    { 1920, 1080, 60, VideoFormatSpec::FMT_NV12 },
    { 1920, 1080, 24, VideoFormatSpec::FMT_NV12 },
    { 640,  480,  30, VideoFormatSpec::FMT_NV12 },
    { 640,  480,  60, VideoFormatSpec::FMT_NV12 },
    { 640,  480,  24, VideoFormatSpec::FMT_NV12 },
    // YUY2
    { 1280, 720,  30, VideoFormatSpec::FMT_YUY2 },
    { 1280, 720,  60, VideoFormatSpec::FMT_YUY2 },
    { 1280, 720,  24, VideoFormatSpec::FMT_YUY2 },
    { 1920, 1080, 30, VideoFormatSpec::FMT_YUY2 },
    { 1920, 1080, 60, VideoFormatSpec::FMT_YUY2 },
    { 1920, 1080, 24, VideoFormatSpec::FMT_YUY2 },
    { 640,  480,  30, VideoFormatSpec::FMT_YUY2 },
    { 640,  480,  60, VideoFormatSpec::FMT_YUY2 },
    { 640,  480,  24, VideoFormatSpec::FMT_YUY2 },
    // RGB32 (BGRA)
    { 1280, 720,  30, VideoFormatSpec::FMT_RGB32 },
    { 1280, 720,  60, VideoFormatSpec::FMT_RGB32 },
    { 1280, 720,  24, VideoFormatSpec::FMT_RGB32 },
    { 1920, 1080, 30, VideoFormatSpec::FMT_RGB32 },
    { 1920, 1080, 60, VideoFormatSpec::FMT_RGB32 },
    { 1920, 1080, 24, VideoFormatSpec::FMT_RGB32 },
    { 640,  480,  30, VideoFormatSpec::FMT_RGB32 },
    { 640,  480,  60, VideoFormatSpec::FMT_RGB32 },
    { 640,  480,  24, VideoFormatSpec::FMT_RGB32 },
};
static const int kFormatCount = static_cast<int>(sizeof(kSupportedFormats) / sizeof(kSupportedFormats[0]));

inline uint32_t FrameByteSize(const VideoFormatSpec& f) {
    switch (f.kind) {
        case VideoFormatSpec::FMT_NV12:  return (f.width * f.height * 3u) / 2u;
        case VideoFormatSpec::FMT_YUY2:  return f.width * f.height * 2u;
        case VideoFormatSpec::FMT_RGB32: return f.width * f.height * 4u;
    }
    return f.width * f.height * 4u;
}

inline GUID SubtypeFor(VideoFormatSpec::Kind k) {
    switch (k) {
        case VideoFormatSpec::FMT_NV12:  return VCAM_MEDIASUBTYPE_NV12;
        case VideoFormatSpec::FMT_YUY2:  return VCAM_MEDIASUBTYPE_YUY2;
        case VideoFormatSpec::FMT_RGB32: return VCAM_MEDIASUBTYPE_RGB32;
    }
    return VCAM_MEDIASUBTYPE_RGB32;
}

void FreeMediaTypeFields(AM_MEDIA_TYPE& mt) {
    if (mt.cbFormat != 0 && mt.pbFormat != nullptr) {
        CoTaskMemFree(mt.pbFormat);
        mt.pbFormat = nullptr;
        mt.cbFormat = 0;
    }
    if (mt.pUnk != nullptr) {
        mt.pUnk->Release();
        mt.pUnk = nullptr;
    }
}

HRESULT FillMediaType(AM_MEDIA_TYPE* pmt, const VideoFormatSpec& f) {
    if (!pmt) return E_POINTER;
    ZeroMemory(pmt, sizeof(AM_MEDIA_TYPE));

    auto* vih = static_cast<VIDEOINFOHEADER*>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
    if (!vih) return E_OUTOFMEMORY;
    ZeroMemory(vih, sizeof(VIDEOINFOHEADER));

    vih->rcSource = { 0, 0, static_cast<LONG>(f.width), static_cast<LONG>(f.height) };
    vih->rcTarget = vih->rcSource;
    vih->AvgTimePerFrame = 10000000LL / static_cast<LONGLONG>(f.fps ? f.fps : 30);

    uint32_t imgSize = FrameByteSize(f);
    vih->dwBitRate = imgSize * 8u * (f.fps ? f.fps : 30);
    vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vih->bmiHeader.biWidth = static_cast<LONG>(f.width);
    vih->bmiHeader.biHeight = static_cast<LONG>(f.height);
    vih->bmiHeader.biPlanes = 1;
    vih->bmiHeader.biSizeImage = imgSize;

    switch (f.kind) {
        case VideoFormatSpec::FMT_NV12:
            vih->bmiHeader.biBitCount = 12;
            vih->bmiHeader.biCompression = MAKEFOURCC('N','V','1','2');
            break;
        case VideoFormatSpec::FMT_YUY2:
            vih->bmiHeader.biBitCount = 16;
            vih->bmiHeader.biCompression = MAKEFOURCC('Y','U','Y','2');
            break;
        case VideoFormatSpec::FMT_RGB32:
            vih->bmiHeader.biBitCount = 32;
            vih->bmiHeader.biCompression = BI_RGB;
            break;
    }

    pmt->majortype = VCAM_MEDIATYPE_Video;
    pmt->subtype = SubtypeFor(f.kind);
    pmt->bFixedSizeSamples = TRUE;
    pmt->bTemporalCompression = FALSE;
    pmt->lSampleSize = imgSize;
    pmt->formattype = VCAM_FORMAT_VideoInfo;
    pmt->cbFormat = sizeof(VIDEOINFOHEADER);
    pmt->pbFormat = reinterpret_cast<BYTE*>(vih);
    return S_OK;
}

bool MatchMediaTypeToSpec(const AM_MEDIA_TYPE* pmt, VideoFormatSpec& outSpec, const VideoFormatSpec& preferred) {
    if (!pmt) return false;
    if (pmt->majortype != VCAM_MEDIATYPE_Video) return false;

    // Support partial DirectShow media types (e.g. GUID_NULL subtype/formattype during Connect)
    if (pmt->subtype == GUID{} || pmt->formattype == GUID{}) {
        if (pmt->subtype == GUID{}) {
            outSpec = preferred;
            return true;
        }
        VideoFormatSpec::Kind k;
        if (pmt->subtype == VCAM_MEDIASUBTYPE_NV12)       k = VideoFormatSpec::FMT_NV12;
        else if (pmt->subtype == VCAM_MEDIASUBTYPE_YUY2)  k = VideoFormatSpec::FMT_YUY2;
        else if (pmt->subtype == VCAM_MEDIASUBTYPE_RGB32) k = VideoFormatSpec::FMT_RGB32;
        else return false;
        outSpec = preferred;
        outSpec.kind = k;
        return true;
    }

    if (pmt->formattype != VCAM_FORMAT_VideoInfo || !pmt->pbFormat || pmt->cbFormat < sizeof(VIDEOINFOHEADER)) {
        return false;
    }
    const auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(pmt->pbFormat);
    uint32_t w = static_cast<uint32_t>(vih->bmiHeader.biWidth > 0 ? vih->bmiHeader.biWidth : 0);
    uint32_t h = static_cast<uint32_t>(vih->bmiHeader.biHeight > 0 ? vih->bmiHeader.biHeight : -vih->bmiHeader.biHeight);
    if (w == 0 || h == 0) return false;

    VideoFormatSpec::Kind k;
    if (pmt->subtype == VCAM_MEDIASUBTYPE_NV12)       k = VideoFormatSpec::FMT_NV12;
    else if (pmt->subtype == VCAM_MEDIASUBTYPE_YUY2)  k = VideoFormatSpec::FMT_YUY2;
    else if (pmt->subtype == VCAM_MEDIASUBTYPE_RGB32) k = VideoFormatSpec::FMT_RGB32;
    else return false;

    for (int i = 0; i < kFormatCount; ++i) {
        if (kSupportedFormats[i].kind == k &&
            kSupportedFormats[i].width == w &&
            kSupportedFormats[i].height == h) {
            outSpec = kSupportedFormats[i];
            if (vih->AvgTimePerFrame > 0) {
                uint32_t reqFps = static_cast<uint32_t>((10000000LL + vih->AvgTimePerFrame / 2) / vih->AvgTimePerFrame);
                if (reqFps == 24 || reqFps == 30 || reqFps == 60) outSpec.fps = reqFps;
            }
            return true;
        }
    }
    return false;
}

wchar_t* AllocCoString(const wchar_t* s) {
    size_t len = wcslen(s) + 1;
    auto* p = static_cast<wchar_t*>(CoTaskMemAlloc(len * sizeof(wchar_t)));
    if (p) memcpy(p, s, len * sizeof(wchar_t));
    return p;
}

class UsbCamFilter;

// ============================================================================
// IEnumMediaTypes
// ============================================================================
class UsbCamEnumMediaTypes : public IEnumMediaTypes {
public:
    explicit UsbCamEnumMediaTypes(int pos = 0) : m_ref(1), m_pos(pos) { g_objCount++; }
    virtual ~UsbCamEnumMediaTypes() { g_objCount--; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumMediaTypes) {
            *ppv = static_cast<IEnumMediaTypes*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --m_ref;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG cMediaTypes, AM_MEDIA_TYPE** ppMediaTypes, ULONG* pcFetched) override {
        if (!ppMediaTypes) return E_POINTER;
        ULONG fetched = 0;
        while (fetched < cMediaTypes && m_pos < kFormatCount) {
            auto* pmt = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
            if (!pmt) return E_OUTOFMEMORY;
            if (FAILED(FillMediaType(pmt, kSupportedFormats[m_pos]))) {
                CoTaskMemFree(pmt);
                return E_OUTOFMEMORY;
            }
            ppMediaTypes[fetched++] = pmt;
            m_pos++;
        }
        if (pcFetched) *pcFetched = fetched;
        return (fetched == cMediaTypes) ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG cMediaTypes) override {
        m_pos += static_cast<int>(cMediaTypes);
        return (m_pos <= kFormatCount) ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Reset() override { m_pos = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumMediaTypes** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        *ppEnum = new UsbCamEnumMediaTypes(m_pos);
        return S_OK;
    }

private:
    std::atomic<LONG> m_ref;
    int m_pos;
};

// ============================================================================
// Output Capture Pin (IPin + IAMStreamConfig + IKsPropertySet + IQualityControl)
// ============================================================================
class UsbCamPin : public IPin, public IAMStreamConfig, public IKsPropertySet, public IQualityControl {
public:
    explicit UsbCamPin(UsbCamFilter* filter);
    virtual ~UsbCamPin();

    // IUnknown delegates lifetime to parent filter (standard COM aggregation pattern in DirectShow)
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IPin
    HRESULT STDMETHODCALLTYPE Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE ReceiveConnection(IPin*, const AM_MEDIA_TYPE*) override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE Disconnect() override;
    HRESULT STDMETHODCALLTYPE ConnectedTo(IPin** pPin) override;
    HRESULT STDMETHODCALLTYPE ConnectionMediaType(AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE QueryPinInfo(PIN_INFO* pInfo) override;
    HRESULT STDMETHODCALLTYPE QueryDirection(PIN_DIRECTION* pPinDir) override {
        if (!pPinDir) return E_POINTER;
        *pPinDir = PINDIR_OUTPUT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryId(LPWSTR* Id) override {
        if (!Id) return E_POINTER;
        *Id = AllocCoString(L"Capture");
        return *Id ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE QueryAccept(const AM_MEDIA_TYPE* pmt) override {
        VideoFormatSpec s;
        return MatchMediaTypeToSpec(pmt, s, m_currentFmt) ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE EnumMediaTypes(IEnumMediaTypes** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        *ppEnum = new UsbCamEnumMediaTypes(0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EndOfStream() override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE BeginFlush() override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE EndFlush() override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

    // IAMStreamConfig
    HRESULT STDMETHODCALLTYPE SetFormat(AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE GetFormat(AM_MEDIA_TYPE** ppmt) override;
    HRESULT STDMETHODCALLTYPE GetNumberOfCapabilities(int* piCount, int* piSize) override;
    HRESULT STDMETHODCALLTYPE GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt, BYTE* pSCC) override;

    // IKsPropertySet
    HRESULT STDMETHODCALLTYPE Set(REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID, DWORD,
                                  LPVOID pPropData, DWORD cbPropData, DWORD* pcbReturned) override {
        if (guidPropSet != VCAM_AMPROPSETID_Pin) return E_PROP_SET_UNSUPPORTED;
        if (dwPropID != AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
        if (pPropData == nullptr && pcbReturned == nullptr) return E_POINTER;
        if (pcbReturned) *pcbReturned = sizeof(GUID);
        if (pPropData == nullptr) return S_OK;
        if (cbPropData < sizeof(GUID)) return E_UNEXPECTED;
        *reinterpret_cast<GUID*>(pPropData) = VCAM_PIN_CATEGORY_CAPTURE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD* pTypeSupport) override {
        if (guidPropSet != VCAM_AMPROPSETID_Pin) return E_PROP_SET_UNSUPPORTED;
        if (dwPropID != AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
        if (pTypeSupport) *pTypeSupport = KSPROPERTY_SUPPORT_GET;
        return S_OK;
    }

    // IQualityControl
    HRESULT STDMETHODCALLTYPE Notify(IBaseFilter*, Quality) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetSink(IQualityControl*) override { return S_OK; }

    // Lifecycle driven by filter
    void StartStreaming();
    void StopStreaming();

private:
    HRESULT NegotiateAllocator(IMemInputPin* inputPin, const VideoFormatSpec& spec);
    void CaptureThreadProc();

    UsbCamFilter*     m_filter;
    std::mutex        m_mutex;
    IPin*             m_connectedPin = nullptr;
    IMemInputPin*     m_inputPin = nullptr;
    IMemAllocator*    m_allocator = nullptr;
    VideoFormatSpec   m_currentFmt = kSupportedFormats[0]; // default 1280x720@30 NV12
    std::atomic<bool> m_streaming{false};
    std::thread       m_thread;
};

// ============================================================================
// IEnumPins
// ============================================================================
class UsbCamEnumPins : public IEnumPins {
public:
    UsbCamEnumPins(UsbCamPin* pin, int pos = 0) : m_ref(1), m_pin(pin), m_pos(pos) {
        g_objCount++;
        if (m_pin) m_pin->AddRef();
    }
    virtual ~UsbCamEnumPins() {
        if (m_pin) m_pin->Release();
        g_objCount--;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumPins) {
            *ppv = static_cast<IEnumPins*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --m_ref;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG cPins, IPin** ppPins, ULONG* pcFetched) override {
        if (!ppPins) return E_POINTER;
        ULONG fetched = 0;
        if (fetched < cPins && m_pos == 0 && m_pin) {
            m_pin->AddRef();
            ppPins[fetched++] = m_pin;
            m_pos++;
        }
        if (pcFetched) *pcFetched = fetched;
        return (fetched == cPins) ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG cPins) override {
        m_pos += static_cast<int>(cPins);
        return (m_pos <= 1) ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Reset() override { m_pos = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumPins** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        *ppEnum = new UsbCamEnumPins(m_pin, m_pos);
        return S_OK;
    }

private:
    std::atomic<LONG> m_ref;
    UsbCamPin* m_pin;
    int m_pos;
};

// ============================================================================
// Virtual Camera Filter (IBaseFilter + IAMFilterMiscFlags)
// ============================================================================
class UsbCamFilter : public IBaseFilter, public IAMFilterMiscFlags {
public:
    UsbCamFilter() : m_ref(1), m_state(State_Stopped), m_clock(nullptr), m_graph(nullptr) {
        g_objCount++;
        m_name[0] = 0;
        m_pin = new UsbCamPin(this);
    }
    virtual ~UsbCamFilter() {
        m_pin->StopStreaming();
        delete m_pin;
        if (m_clock) m_clock->Release();
        g_objCount--;
    }

    FILTER_STATE CurrentState() const { return m_state.load(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPersist ||
            riid == IID_IMediaFilter || riid == IID_IBaseFilter) {
            *ppv = static_cast<IBaseFilter*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == IID_IAMFilterMiscFlags) {
            *ppv = static_cast<IAMFilterMiscFlags*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --m_ref;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    // IPersist
    HRESULT STDMETHODCALLTYPE GetClassID(CLSID* pClsID) override {
        if (!pClsID) return E_POINTER;
        *pClsID = CLSID_UsbCamStudioVCam;
        return S_OK;
    }

    // IMediaFilter
    HRESULT STDMETHODCALLTYPE Stop() override {
        m_state.store(State_Stopped);
        m_pin->StopStreaming();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Pause() override {
        m_state.store(State_Paused);
        m_pin->StartStreaming();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Run(REFERENCE_TIME) override {
        m_state.store(State_Running);
        m_pin->StartStreaming();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetState(DWORD, FILTER_STATE* State) override {
        if (!State) return E_POINTER;
        *State = m_state.load();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSyncSource(IReferenceClock* pClock) override {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_clock) m_clock->Release();
        m_clock = pClock;
        if (m_clock) m_clock->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSyncSource(IReferenceClock** pClock) override {
        if (!pClock) return E_POINTER;
        std::lock_guard<std::mutex> lk(m_mutex);
        *pClock = m_clock;
        if (m_clock) m_clock->AddRef();
        return S_OK;
    }

    // IBaseFilter
    HRESULT STDMETHODCALLTYPE EnumPins(IEnumPins** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        *ppEnum = new UsbCamEnumPins(m_pin, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE FindPin(LPCWSTR Id, IPin** ppPin) override {
        if (!ppPin) return E_POINTER;
        if (Id && (wcscmp(Id, L"Capture") == 0 || wcscmp(Id, L"0") == 0)) {
            m_pin->AddRef();
            *ppPin = m_pin;
            return S_OK;
        }
        *ppPin = nullptr;
        return VFW_E_NOT_FOUND;
    }
    HRESULT STDMETHODCALLTYPE QueryFilterInfo(FILTER_INFO* pInfo) override {
        if (!pInfo) return E_POINTER;
        wcsncpy(pInfo->achName, m_name, MAX_FILTER_NAME - 1);
        pInfo->achName[MAX_FILTER_NAME - 1] = 0;
        pInfo->pGraph = m_graph;
        if (pInfo->pGraph) pInfo->pGraph->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) override {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_graph = pGraph; // weak reference per DirectShow contract
        if (pName) {
            wcsncpy(m_name, pName, MAX_FILTER_NAME - 1);
            m_name[MAX_FILTER_NAME - 1] = 0;
        } else {
            m_name[0] = 0;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryVendorInfo(LPWSTR* pVendorInfo) override {
        if (!pVendorInfo) return E_POINTER;
        *pVendorInfo = AllocCoString(L"USB Cam Studio");
        return *pVendorInfo ? S_OK : E_OUTOFMEMORY;
    }

    // IAMFilterMiscFlags
    ULONG STDMETHODCALLTYPE GetMiscFlags() override {
        return AM_FILTER_MISC_FLAGS_IS_SOURCE;
    }

private:
    std::atomic<LONG>          m_ref;
    std::atomic<FILTER_STATE>  m_state;
    std::mutex                 m_mutex;
    IReferenceClock*           m_clock;
    IFilterGraph*              m_graph;
    WCHAR                      m_name[MAX_FILTER_NAME];
    UsbCamPin*                 m_pin;
};

// ============================================================================
// UsbCamPin method definitions
// ============================================================================
UsbCamPin::UsbCamPin(UsbCamFilter* filter) : m_filter(filter) {}

UsbCamPin::~UsbCamPin() {
    StopStreaming();
    Disconnect();
}

HRESULT STDMETHODCALLTYPE UsbCamPin::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IPin) {
        *ppv = static_cast<IPin*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == IID_IAMStreamConfig) {
        *ppv = static_cast<IAMStreamConfig*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == IID_IKsPropertySet) {
        *ppv = static_cast<IKsPropertySet*>(this);
        AddRef();
        return S_OK;
    }
    if (riid == IID_IQualityControl) {
        *ppv = static_cast<IQualityControl*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE UsbCamPin::AddRef()  { return m_filter->AddRef(); }
ULONG STDMETHODCALLTYPE UsbCamPin::Release() { return m_filter->Release(); }

HRESULT STDMETHODCALLTYPE UsbCamPin::Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
    if (!pReceivePin) return E_POINTER;
    if (m_filter->CurrentState() != State_Stopped) return VFW_E_NOT_STOPPED;

    std::lock_guard<std::mutex> lk(m_mutex);
    if (m_connectedPin) return VFW_E_ALREADY_CONNECTED;

    IMemInputPin* inputPin = nullptr;
    HRESULT hr = pReceivePin->QueryInterface(IID_IMemInputPin, reinterpret_cast<void**>(&inputPin));
    if (FAILED(hr) || !inputPin) return VFW_E_NO_TRANSPORT;

    VideoFormatSpec chosen = m_currentFmt;
    bool accepted = false;
    AM_MEDIA_TYPE tryMt = {};

    if (pmt) {
        if (MatchMediaTypeToSpec(pmt, chosen, m_currentFmt)) {
            FillMediaType(&tryMt, chosen);
            if (SUCCEEDED(pReceivePin->ReceiveConnection(this, &tryMt))) {
                accepted = true;
            }
            FreeMediaTypeFields(tryMt);
        } else {
            inputPin->Release();
            return VFW_E_TYPE_NOT_ACCEPTED;
        }
    } else {
        // First try current preferred format
        FillMediaType(&tryMt, m_currentFmt);
        if (SUCCEEDED(pReceivePin->ReceiveConnection(this, &tryMt))) {
            chosen = m_currentFmt;
            accepted = true;
        }
        FreeMediaTypeFields(tryMt);

        // Otherwise probe all supported formats in priority order (NV12 -> YUY2 -> RGB32)
        if (!accepted) {
            for (int i = 0; i < kFormatCount; ++i) {
                FillMediaType(&tryMt, kSupportedFormats[i]);
                if (SUCCEEDED(pReceivePin->ReceiveConnection(this, &tryMt))) {
                    chosen = kSupportedFormats[i];
                    accepted = true;
                    FreeMediaTypeFields(tryMt);
                    break;
                }
                FreeMediaTypeFields(tryMt);
            }
        }
    }

    if (!accepted) {
        inputPin->Release();
        return VFW_E_NO_ACCEPTABLE_TYPES;
    }

    hr = NegotiateAllocator(inputPin, chosen);
    if (FAILED(hr)) {
        pReceivePin->Disconnect();
        inputPin->Release();
        return hr;
    }

    m_currentFmt = chosen;
    m_connectedPin = pReceivePin;
    m_connectedPin->AddRef();
    m_inputPin = inputPin;
    return S_OK;
}

HRESULT UsbCamPin::NegotiateAllocator(IMemInputPin* inputPin, const VideoFormatSpec& spec) {
    if (m_allocator) { m_allocator->Release(); m_allocator = nullptr; }

    IMemAllocator* alloc = nullptr;
    if (FAILED(inputPin->GetAllocator(&alloc)) || !alloc) {
        HRESULT hr = CoCreateInstance(VCAM_CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_IMemAllocator, reinterpret_cast<void**>(&alloc));
        if (FAILED(hr) || !alloc) return hr;
    }

    ALLOCATOR_PROPERTIES req = {};
    ALLOCATOR_PROPERTIES actual = {};
    req.cBuffers = 2; // minimal buffering for ultra-low latency
    req.cbBuffer = static_cast<LONG>(FrameByteSize(spec));
    req.cbAlign = 1;
    req.cbPrefix = 0;

    HRESULT hr = alloc->SetProperties(&req, &actual);
    if (FAILED(hr)) { alloc->Release(); return hr; }

    hr = inputPin->NotifyAllocator(alloc, FALSE);
    if (FAILED(hr)) { alloc->Release(); return hr; }

    m_allocator = alloc;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::Disconnect() {
    StopStreaming();
    std::lock_guard<std::mutex> lk(m_mutex);
    if (m_allocator) { m_allocator->Decommit(); m_allocator->Release(); m_allocator = nullptr; }
    if (m_inputPin) { m_inputPin->Release(); m_inputPin = nullptr; }
    if (m_connectedPin) { m_connectedPin->Release(); m_connectedPin = nullptr; }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::ConnectedTo(IPin** pPin) {
    if (!pPin) return E_POINTER;
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_connectedPin) { *pPin = nullptr; return VFW_E_NOT_CONNECTED; }
    m_connectedPin->AddRef();
    *pPin = m_connectedPin;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::ConnectionMediaType(AM_MEDIA_TYPE* pmt) {
    if (!pmt) return E_POINTER;
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_connectedPin) return VFW_E_NOT_CONNECTED;
    return FillMediaType(pmt, m_currentFmt);
}

HRESULT STDMETHODCALLTYPE UsbCamPin::QueryPinInfo(PIN_INFO* pInfo) {
    if (!pInfo) return E_POINTER;
    pInfo->pFilter = m_filter;
    m_filter->AddRef();
    pInfo->dir = PINDIR_OUTPUT;
    wcsncpy(pInfo->achName, L"Capture", MAX_PIN_NAME - 1);
    pInfo->achName[MAX_PIN_NAME - 1] = 0;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::SetFormat(AM_MEDIA_TYPE* pmt) {
    if (!pmt) return E_POINTER;
    VideoFormatSpec s;
    if (!MatchMediaTypeToSpec(pmt, s, m_currentFmt)) return VFW_E_TYPE_NOT_ACCEPTED;
    std::lock_guard<std::mutex> lk(m_mutex);
    m_currentFmt = s;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::GetFormat(AM_MEDIA_TYPE** ppmt) {
    if (!ppmt) return E_POINTER;
    auto* pmt = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (!pmt) return E_OUTOFMEMORY;
    std::lock_guard<std::mutex> lk(m_mutex);
    HRESULT hr = FillMediaType(pmt, m_currentFmt);
    if (FAILED(hr)) { CoTaskMemFree(pmt); return hr; }
    *ppmt = pmt;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::GetNumberOfCapabilities(int* piCount, int* piSize) {
    if (!piCount || !piSize) return E_POINTER;
    *piCount = kFormatCount;
    *piSize = sizeof(VIDEO_STREAM_CONFIG_CAPS);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE UsbCamPin::GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt, BYTE* pSCC) {
    if (iIndex < 0 || iIndex >= kFormatCount) return S_FALSE;
    if (!ppmt || !pSCC) return E_POINTER;

    const VideoFormatSpec& f = kSupportedFormats[iIndex];
    auto* pmt = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (!pmt) return E_OUTOFMEMORY;
    HRESULT hr = FillMediaType(pmt, f);
    if (FAILED(hr)) { CoTaskMemFree(pmt); return hr; }
    *ppmt = pmt;

    auto* caps = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS*>(pSCC);
    ZeroMemory(caps, sizeof(VIDEO_STREAM_CONFIG_CAPS));
    caps->guid = VCAM_FORMAT_VideoInfo;
    caps->VideoStandard = AnalogVideo_None;
    caps->InputSize = { static_cast<LONG>(f.width), static_cast<LONG>(f.height) };
    caps->MinCroppingSize = caps->InputSize;
    caps->MaxCroppingSize = caps->InputSize;
    caps->CropGranularityX = 1;
    caps->CropGranularityY = 1;
    caps->MinOutputSize = caps->InputSize;
    caps->MaxOutputSize = caps->InputSize;
    caps->OutputGranularityX = 1;
    caps->OutputGranularityY = 1;
    caps->StretchTapsX = 1;
    caps->StretchTapsY = 1;
    caps->ShrinkTapsX = 1;
    caps->ShrinkTapsY = 1;
    caps->MinFrameInterval = 10000000LL / 60;
    caps->MaxFrameInterval = 10000000LL / 24;
    uint64_t minBps = static_cast<uint64_t>(FrameByteSize(f)) * 8ULL * 24ULL;
    uint64_t maxBps = static_cast<uint64_t>(FrameByteSize(f)) * 8ULL * 60ULL;
    caps->MinBitsPerSecond = static_cast<LONG>(minBps > static_cast<uint64_t>(LONG_MAX) ? LONG_MAX : minBps);
    caps->MaxBitsPerSecond = static_cast<LONG>(maxBps > static_cast<uint64_t>(LONG_MAX) ? LONG_MAX : maxBps);
    return S_OK;
}

void UsbCamPin::StartStreaming() {
    if (m_streaming.exchange(true)) return;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_allocator) m_allocator->Commit();
    }
    m_thread = std::thread(&UsbCamPin::CaptureThreadProc, this);
}

void UsbCamPin::StopStreaming() {
    if (!m_streaming.exchange(false)) return;
    // Decommit allocator BEFORE joining so any blocked GetBuffer() unblocks immediately
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_allocator) m_allocator->Decommit();
    }
    if (m_thread.joinable()) m_thread.join();
}

void UsbCamPin::CaptureThreadProc() {
    timeBeginPeriod(1);
    usbcam::SharedFrameReader reader;
    std::vector<uint8_t> rawNV12(usbcam::MAX_NV12_BYTES);
    std::vector<uint8_t> scaledNV12;
    std::vector<uint8_t> standbyNV12;

    LARGE_INTEGER freq = {}, tStart = {}, tLastPush = {};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&tStart);
    tLastPush = tStart;

    uint32_t standbyW = 0, standbyH = 0;
    bool firstSample = true;
    bool prevHasLive = false;

    while (m_streaming.load()) {
        IMemAllocator* alloc = nullptr;
        IMemInputPin* inputPin = nullptr;
        VideoFormatSpec fmt;
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            alloc = m_allocator;
            inputPin = m_inputPin;
            fmt = m_currentFmt;
            if (alloc) alloc->AddRef();
            if (inputPin) inputPin->AddRef();
        }

        if (!alloc || !inputPin) {
            if (alloc) alloc->Release();
            if (inputPin) inputPin->Release();
            Sleep(10);
            continue;
        }

        REFERENCE_TIME frameDur = 10000000LL / static_cast<REFERENCE_TIME>(fmt.fps ? fmt.fps : 30);

        uint32_t srcW = 0, srcH = 0, seq = 0;
        int64_t tsUs = 0;
        bool isNew = false;
        bool hasLive = reader.ReadLatestNV12(rawNV12.data(), static_cast<uint32_t>(rawNV12.size()),
                                             srcW, srcH, seq, tsUs, isNew);

        if (hasLive && !isNew) {
            // Wake immediately on new frame event; shorter 10ms cap prevents starvation when
            // multiple DirectShow clients (e.g. Streamlabs Desktop + Chrome) consume concurrently.
            reader.WaitForNewFrame(10);
            hasLive = reader.ReadLatestNV12(rawNV12.data(), static_cast<uint32_t>(rawNV12.size()),
                                            srcW, srcH, seq, tsUs, isNew);
            if (hasLive && !isNew) {
                LARGE_INTEGER nowCheck;
                QueryPerformanceCounter(&nowCheck);
                int64_t sinceMs = ((nowCheck.QuadPart - tLastPush.QuadPart) * 1000LL) / freq.QuadPart;
                if (sinceMs < 200) {
                    alloc->Release();
                    inputPin->Release();
                    continue;
                }
            }
        }

        const uint8_t* srcNV12 = nullptr;
        uint32_t dstW = fmt.width, dstH = fmt.height;

        if (hasLive && srcW > 0 && srcH > 0) {
            if (srcW == dstW && srcH == dstH) {
                srcNV12 = rawNV12.data();
            } else {
                scaledNV12.resize(static_cast<size_t>(dstW) * dstH * 3u / 2u);
                usbcam::ScaleNV12(rawNV12.data(), srcW, srcH, scaledNV12.data(), dstW, dstH);
                srcNV12 = scaledNV12.data();
            }
        } else {
            // Render dark standby status frame at low cadence (~15 FPS) when no phone is connected
            if (standbyW != dstW || standbyH != dstH || standbyNV12.empty()) {
                standbyNV12.resize(static_cast<size_t>(dstW) * dstH * 3u / 2u);
                standbyW = dstW; standbyH = dstH;
            }
            usbcam::GenerateStandbyNV12(standbyNV12.data(), dstW, dstH, GetTickCount64());
            srcNV12 = standbyNV12.data();
        }

        IMediaSample* sample = nullptr;
        HRESULT hr = alloc->GetBuffer(&sample, nullptr, nullptr, 0);
        if (SUCCEEDED(hr) && sample) {
            BYTE* dstBuf = nullptr;
            LONG dstCap = sample->GetSize();
            uint32_t needed = FrameByteSize(fmt);
            if (SUCCEEDED(sample->GetPointer(&dstBuf)) && dstBuf && static_cast<uint32_t>(dstCap) >= needed) {
                switch (fmt.kind) {
                    case VideoFormatSpec::FMT_NV12:
                        memcpy(dstBuf, srcNV12, needed);
                        break;
                    case VideoFormatSpec::FMT_YUY2:
                        usbcam::NV12ToYUY2(srcNV12, dstW, dstH, dstBuf, dstW * 2u);
                        break;
                    case VideoFormatSpec::FMT_RGB32:
                        usbcam::NV12ToBGRA32(srcNV12, dstW, dstH, dstBuf, dstW * 4u, true);
                        break;
                }
                sample->SetActualDataLength(static_cast<LONG>(needed));
                // Use REAL monotonic QPC wall-clock timestamps so Streamlabs OBS / OBS Studio
                // never accumulate timestamp drift or internal buffering delay.
                LARGE_INTEGER nowQpc;
                QueryPerformanceCounter(&nowQpc);
                tLastPush = nowQpc;
                REFERENCE_TIME rtStart = ((nowQpc.QuadPart - tStart.QuadPart) * 10000000LL) / freq.QuadPart;
                REFERENCE_TIME rtStop  = rtStart + frameDur;
                sample->SetTime(&rtStart, &rtStop);
                sample->SetSyncPoint(TRUE);
                sample->SetDiscontinuity((firstSample || prevHasLive != hasLive) ? TRUE : FALSE);
                firstSample = false;
                prevHasLive = hasLive;
                inputPin->Receive(sample);
            }
            sample->Release();
        }

        alloc->Release();
        inputPin->Release();

        if (!hasLive) {
            // Pace standby frame cleanly at ~30 FPS without spinning CPU
            Sleep(33);
        }
    }

    reader.Close();
    timeEndPeriod(1);
}

// ============================================================================
// Class Factory
// ============================================================================
class UsbCamClassFactory : public IClassFactory {
public:
    UsbCamClassFactory() : m_ref(1) { g_objCount++; }
    virtual ~UsbCamClassFactory() { g_objCount--; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = --m_ref;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        auto* filter = new UsbCamFilter();
        HRESULT hr = filter->QueryInterface(riid, ppv);
        filter->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
        if (fLock) g_lockCount++;
        else g_lockCount--;
        return S_OK;
    }

private:
    std::atomic<LONG> m_ref;
};

// ============================================================================
// Registry helpers (supports both HKLM machine-wide and HKCU per-user)
// ============================================================================
LONG SetRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName, const wchar_t* data) {
    HKEY hKey = nullptr;
    LONG rc = RegCreateKeyExW(root, subKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr);
    if (rc != ERROR_SUCCESS) return rc;
    rc = RegSetValueExW(hKey, valueName, 0, REG_SZ,
                        reinterpret_cast<const BYTE*>(data),
                        static_cast<DWORD>((wcslen(data) + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);
    return rc;
}

LONG RegisterAtRoot(HKEY root, const wchar_t* dllPath) {
    wchar_t clsidKey[256];
    wchar_t inprocKey[256];
    wchar_t catKey[256];

    swprintf(clsidKey, 256, L"Software\\Classes\\CLSID\\%ls", USBCAM_VCAM_CLSID_STR);
    swprintf(inprocKey, 256, L"Software\\Classes\\CLSID\\%ls\\InprocServer32", USBCAM_VCAM_CLSID_STR);
    swprintf(catKey, 256, L"Software\\Classes\\CLSID\\{860BB310-5D01-11d0-BD3B-00A0C911CE86}\\Instance\\%ls",
             USBCAM_VCAM_CLSID_STR);

    LONG rc = SetRegString(root, clsidKey, nullptr, USBCAM_VCAM_NAME);
    if (rc != ERROR_SUCCESS) return rc;
    rc = SetRegString(root, inprocKey, nullptr, dllPath);
    if (rc != ERROR_SUCCESS) return rc;
    rc = SetRegString(root, inprocKey, L"ThreadingModel", L"Both");
    if (rc != ERROR_SUCCESS) return rc;

    rc = SetRegString(root, catKey, L"FriendlyName", USBCAM_VCAM_NAME);
    if (rc != ERROR_SUCCESS) return rc;
    rc = SetRegString(root, catKey, L"CLSID", USBCAM_VCAM_CLSID_STR);
    if (rc != ERROR_SUCCESS) return rc;

    return ERROR_SUCCESS;
}

void UnregisterAtRoot(HKEY root) {
    wchar_t clsidKey[256];
    wchar_t inprocKey[256];
    wchar_t catKey[256];

    swprintf(clsidKey, 256, L"Software\\Classes\\CLSID\\%ls", USBCAM_VCAM_CLSID_STR);
    swprintf(inprocKey, 256, L"Software\\Classes\\CLSID\\%ls\\InprocServer32", USBCAM_VCAM_CLSID_STR);
    swprintf(catKey, 256, L"Software\\Classes\\CLSID\\{860BB310-5D01-11d0-BD3B-00A0C911CE86}\\Instance\\%ls",
             USBCAM_VCAM_CLSID_STR);

    RegDeleteKeyW(root, catKey);
    RegDeleteKeyW(root, inprocKey);
    RegDeleteKeyW(root, clsidKey);
}

} // namespace

// ============================================================================
// COM DLL Exports
// ============================================================================
extern "C" {

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (rclsid != CLSID_UsbCamStudioVCam) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new UsbCamClassFactory();
    HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow(void) {
    return (g_objCount.load() == 0 && g_lockCount.load() == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer(void) {
    wchar_t dllPath[MAX_PATH] = {0};
    GetModuleFileNameW(g_hModule, dllPath, MAX_PATH);

    // Try machine-wide (HKLM) first; fall back seamlessly to per-user (HKCU) if not elevated
    LONG rc = RegisterAtRoot(HKEY_LOCAL_MACHINE, dllPath);
    if (rc == ERROR_ACCESS_DENIED) {
        rc = RegisterAtRoot(HKEY_CURRENT_USER, dllPath);
        if (rc == ERROR_SUCCESS) {
            usbcam::LogMessage("VCam", "Registered per-user (HKCU) DirectShow virtual camera.");
            return S_OK;
        }
    } else if (rc == ERROR_SUCCESS) {
        usbcam::LogMessage("VCam", "Registered system-wide (HKLM) DirectShow virtual camera.");
        return S_OK;
    }
    return HRESULT_FROM_WIN32(rc);
}

STDAPI DllUnregisterServer(void) {
    UnregisterAtRoot(HKEY_LOCAL_MACHINE);
    UnregisterAtRoot(HKEY_CURRENT_USER);
    usbcam::LogMessage("VCam", "Unregistered DirectShow virtual camera.");
    return S_OK;
}

// Supports: regsvr32 /n /i:user UsbCamStudioVCam.dll
STDAPI DllInstall(BOOL bInstall, LPCWSTR pszCmdLine) {
    wchar_t dllPath[MAX_PATH] = {0};
    GetModuleFileNameW(g_hModule, dllPath, MAX_PATH);
    bool userOnly = (pszCmdLine && _wcsicmp(pszCmdLine, L"user") == 0);
    if (bInstall) {
        LONG rc = RegisterAtRoot(userOnly ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE, dllPath);
        if (rc == ERROR_ACCESS_DENIED && !userOnly) {
            rc = RegisterAtRoot(HKEY_CURRENT_USER, dllPath);
        }
        return (rc == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(rc);
    } else {
        if (userOnly) UnregisterAtRoot(HKEY_CURRENT_USER);
        else { UnregisterAtRoot(HKEY_LOCAL_MACHINE); UnregisterAtRoot(HKEY_CURRENT_USER); }
        return S_OK;
    }
}

} // extern "C"
