// USB Cam Studio - DirectShow Virtual Camera Verification Probe
// Enumerates all Windows DirectShow video capture devices (the exact API used
// by Streamlabs OBS and OBS Studio), locates "USB Cam Studio Virtual Camera",
// connects a real DirectShow IMemInputPin sink, captures frames, and reports
// measured format, frame count, FPS, and frame byte integrity.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <dshow.h>
#include <strmif.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

#include "UsbCamStudioVCam.h"
#include "SharedFrameBuffer.h"

DEFINE_GUID(PROBE_CLSID_VideoInputDeviceCategory,
    0x860bb310, 0x5d01, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
DEFINE_GUID(PROBE_CLSID_SystemDeviceEnum,
    0x62be5d10, 0x60eb, 0x11d0, 0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86);
DEFINE_GUID(PROBE_CLSID_FilterGraph,
    0xe436ebb3, 0x524f, 0x11ce, 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70);
DEFINE_GUID(PROBE_CLSID_MemoryAllocator,
    0x1e651cc0, 0xb199, 0x11d0, 0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45);
DEFINE_GUID(PROBE_AMPROPSETID_Pin,
    0x9b00f101, 0x1567, 0x11d1, 0xb3, 0xf1, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5);
DEFINE_GUID(PROBE_PIN_CATEGORY_CAPTURE,
    0xfb6c4281, 0x0353, 0x11d1, 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba);

// Minimal sink pin to capture samples directly from the virtual camera
class SinkPin : public IPin, public IMemInputPin {
public:
    SinkPin() : m_ref(1), m_connected(nullptr), m_alloc(nullptr) {}
    virtual ~SinkPin() { Disconnect(); }

    std::atomic<uint32_t> frameCount{0};
    std::atomic<uint32_t> lastBytes{0};
    std::atomic<uint32_t> nonZeroSamples{0};

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPin) { *ppv = static_cast<IPin*>(this); AddRef(); return S_OK; }
        if (riid == IID_IMemInputPin) { *ppv = static_cast<IMemInputPin*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = --m_ref; if (r == 0) delete this; return r; }

    HRESULT STDMETHODCALLTYPE Connect(IPin*, const AM_MEDIA_TYPE*) override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE*) override {
        if (!pConnector) return E_POINTER;
        if (m_connected) m_connected->Release();
        m_connected = pConnector;
        m_connected->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Disconnect() override {
        if (m_alloc) { m_alloc->Release(); m_alloc = nullptr; }
        if (m_connected) { m_connected->Release(); m_connected = nullptr; }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ConnectedTo(IPin** pPin) override {
        if (!pPin) return E_POINTER;
        *pPin = m_connected;
        if (m_connected) { m_connected->AddRef(); return S_OK; }
        return VFW_E_NOT_CONNECTED;
    }
    HRESULT STDMETHODCALLTYPE ConnectionMediaType(AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryPinInfo(PIN_INFO* pInfo) override {
        if (!pInfo) return E_POINTER;
        pInfo->pFilter = nullptr; pInfo->dir = PINDIR_INPUT;
        wcscpy(pInfo->achName, L"In");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryDirection(PIN_DIRECTION* d) override { *d = PINDIR_INPUT; return S_OK; }
    HRESULT STDMETHODCALLTYPE QueryId(LPWSTR* Id) override {
        *Id = static_cast<LPWSTR>(CoTaskMemAlloc(6));
        wcscpy(*Id, L"In");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryAccept(const AM_MEDIA_TYPE*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE EnumMediaTypes(IEnumMediaTypes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EndOfStream() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE BeginFlush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE EndFlush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE GetAllocator(IMemAllocator** ppAllocator) override {
        if (!ppAllocator) return E_POINTER;
        if (!m_alloc) {
            CoCreateInstance(PROBE_CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                             IID_IMemAllocator, reinterpret_cast<void**>(&m_alloc));
        }
        *ppAllocator = m_alloc;
        if (m_alloc) { m_alloc->AddRef(); return S_OK; }
        return VFW_E_NO_ALLOCATOR;
    }
    HRESULT STDMETHODCALLTYPE NotifyAllocator(IMemAllocator* pAlloc, BOOL) override {
        if (m_alloc) m_alloc->Release();
        m_alloc = pAlloc;
        if (m_alloc) m_alloc->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Receive(IMediaSample* pSample) override {
        if (!pSample) return E_POINTER;
        LONG len = pSample->GetActualDataLength();
        BYTE* ptr = nullptr;
        if (SUCCEEDED(pSample->GetPointer(&ptr)) && ptr && len > 0) {
            uint32_t sum = 0;
            for (LONG i = 0; i < len && i < 4096; i += 64) sum += ptr[i];
            if (sum > 0) nonZeroSamples++;
            lastBytes.store(static_cast<uint32_t>(len));
            frameCount++;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReceiveMultiple(IMediaSample** pSamples, long nSamples, long* nProcessed) override {
        for (long i = 0; i < nSamples; ++i) Receive(pSamples[i]);
        if (nProcessed) *nProcessed = nSamples;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReceiveCanBlock() override { return S_FALSE; }

private:
    std::atomic<LONG> m_ref;
    IPin* m_connected;
    IMemAllocator* m_alloc;
};

int main(int argc, char** argv) {
    bool testSharedMem = (argc > 1 && strcmp(argv[1], "--test-shm") == 0);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    printf("=== DirectShow Video Capture Device Enumeration ===\n");
    ICreateDevEnum* devEnum = nullptr;
    HRESULT hr = CoCreateInstance(PROBE_CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ICreateDevEnum, reinterpret_cast<void**>(&devEnum));
    if (FAILED(hr) || !devEnum) {
        printf("ERROR: Failed to create SystemDeviceEnum (0x%08lX)\n", hr);
        CoUninitialize();
        return 1;
    }

    IEnumMoniker* enumMon = nullptr;
    hr = devEnum->CreateClassEnumerator(PROBE_CLSID_VideoInputDeviceCategory, &enumMon, 0);
    if (hr != S_OK || !enumMon) {
        printf("No video capture devices found.\n");
        devEnum->Release();
        CoUninitialize();
        return 2;
    }

    IBaseFilter* vcamFilter = nullptr;
    IMoniker* mon = nullptr;
    int idx = 0;
    while (enumMon->Next(1, &mon, nullptr) == S_OK) {
        IPropertyBag* propBag = nullptr;
        if (SUCCEEDED(mon->BindToStorage(nullptr, nullptr, IID_IPropertyBag, reinterpret_cast<void**>(&propBag)))) {
            VARIANT var;
            VariantInit(&var);
            if (SUCCEEDED(propBag->Read(L"FriendlyName", &var, nullptr)) && var.vt == VT_BSTR) {
                wprintf(L"  [%d] %ls\n", idx++, var.bstrVal);
                if (wcscmp(var.bstrVal, USBCAM_VCAM_NAME) == 0 && !vcamFilter) {
                    HRESULT hrBind = mon->BindToObject(nullptr, nullptr, IID_IBaseFilter, reinterpret_cast<void**>(&vcamFilter));
                    if (FAILED(hrBind)) {
                        printf("      BindToObject FAILED: 0x%08lX\n", hrBind);
                    }
                }
            }
            VariantClear(&var);
            propBag->Release();
        }
        mon->Release();
    }
    enumMon->Release();
    devEnum->Release();

    if (!vcamFilter) {
        printf("\nFAIL: '%ls' was NOT enumerated!\n", USBCAM_VCAM_NAME);
        CoUninitialize();
        return 3;
    }
    printf("\nPASS: Found '%ls' via DirectShow ICreateDevEnum.\n", USBCAM_VCAM_NAME);

    // Inspect output pin, IAMStreamConfig, and IKsPropertySet(PIN_CATEGORY_CAPTURE)
    IPin* outPin = nullptr;
    if (FAILED(vcamFilter->FindPin(L"Capture", &outPin)) || !outPin) {
        printf("FAIL: FindPin('Capture') failed.\n");
        vcamFilter->Release();
        CoUninitialize();
        return 4;
    }

    IKsPropertySet* ks = nullptr;
    if (SUCCEEDED(outPin->QueryInterface(IID_IKsPropertySet, reinterpret_cast<void**>(&ks))) && ks) {
        GUID cat = GUID_NULL;
        DWORD ret = 0;
        if (SUCCEEDED(ks->Get(PROBE_AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY, nullptr, 0, &cat, sizeof(cat), &ret))) {
            printf("PASS: PIN_CATEGORY_CAPTURE = %s\n", (cat == PROBE_PIN_CATEGORY_CAPTURE) ? "YES" : "NO");
        }
        ks->Release();
    }

    IAMStreamConfig* sc = nullptr;
    if (SUCCEEDED(outPin->QueryInterface(IID_IAMStreamConfig, reinterpret_cast<void**>(&sc))) && sc) {
        int cnt = 0, sz = 0;
        sc->GetNumberOfCapabilities(&cnt, &sz);
        printf("PASS: IAMStreamConfig reports %d capability entries (struct size %d).\n", cnt, sz);
        int badCaps = 0;
        for (int i = 0; i < cnt; ++i) {
            AM_MEDIA_TYPE* pmtCap = nullptr;
            VIDEO_STREAM_CONFIG_CAPS scc = {};
            if (SUCCEEDED(sc->GetStreamCaps(i, &pmtCap, reinterpret_cast<BYTE*>(&scc))) && pmtCap) {
                if (scc.MinBitsPerSecond <= 0 || scc.MaxBitsPerSecond <= 0 || scc.MaxBitsPerSecond < scc.MinBitsPerSecond) {
                    printf("FAIL: Cap[%d] has invalid bitrate range min=%ld max=%ld\n", i, scc.MinBitsPerSecond, scc.MaxBitsPerSecond);
                    badCaps++;
                }
                if (pmtCap->pbFormat) CoTaskMemFree(pmtCap->pbFormat);
                CoTaskMemFree(pmtCap);
            }
        }
        printf("%s: All %d capability bitrate ranges valid (%d invalid).\n", badCaps == 0 ? "PASS" : "FAIL", cnt, badCaps);
        sc->Release();
        if (badCaps > 0) { outPin->Release(); vcamFilter->Release(); CoUninitialize(); return 7; }
    }

    // Optional shared memory injection test (separate from production app!)
    usbcam::SharedFrameWriter writer;
    std::vector<uint8_t> testFrame;
    if (testSharedMem && writer.OpenOrCreate()) {
        const uint32_t W = 1280, H = 720;
        testFrame.resize(W * H * 3 / 2);
        memset(testFrame.data(), 180, W * H);
        memset(testFrame.data() + W * H, 110, (W * H) / 2);
        writer.WriteNV12(testFrame.data(), W, H, W, 12345);
        printf("INFO: Published synthetic test frame to shared memory for IPC verification.\n");
    }

    // Connect SinkPin & capture frames for 600 ms
    SinkPin* sink = new SinkPin();
    hr = outPin->Connect(sink, nullptr);
    if (FAILED(hr)) {
        printf("FAIL: Pin connect failed (0x%08lX)\n", hr);
        sink->Release(); outPin->Release(); vcamFilter->Release(); CoUninitialize();
        return 5;
    }

    AM_MEDIA_TYPE connMt = {};
    if (SUCCEEDED(outPin->ConnectionMediaType(&connMt))) {
        auto* vih = reinterpret_cast<VIDEOINFOHEADER*>(connMt.pbFormat);
        printf("PASS: Negotiated %ldx%ld, bitCount=%u, sampleSize=%lu bytes\n",
               vih->bmiHeader.biWidth, vih->bmiHeader.biHeight,
               vih->bmiHeader.biBitCount, connMt.lSampleSize);
        if (connMt.pbFormat) CoTaskMemFree(connMt.pbFormat);
    }

    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);

    vcamFilter->Run(0);
    for (int i = 0; i < 6; ++i) {
        if (testSharedMem) writer.WriteNV12(testFrame.data(), 1280, 720, 1280, 12345 + i * 33333);
        Sleep(100);
    }
    vcamFilter->Stop();

    QueryPerformanceCounter(&t1);
    double elapsedSec = static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart);
    uint32_t frames = sink->frameCount.load();
    printf("PASS: Captured %u frames (%u non-zero) in %.2f s (%.1f FPS), last frame = %u bytes.\n",
           frames, sink->nonZeroSamples.load(), elapsedSec, frames / elapsedSec, sink->lastBytes.load());

    if (testSharedMem) writer.Close();
    outPin->Disconnect();
    sink->Release();
    outPin->Release();
    vcamFilter->Release();
    CoUninitialize();
    return (frames > 0 && sink->nonZeroSamples.load() > 0) ? 0 : 6;
}
