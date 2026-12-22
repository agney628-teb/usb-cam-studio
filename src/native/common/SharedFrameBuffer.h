#pragma once
// USB Cam Studio - Lock-free Triple-Buffered Shared Memory IPC
// Shares decoded NV12 frames between UsbCamStudioEngine.dll (writer) and
// UsbCamStudioVCam.dll (DirectShow capture filter reader across processes).

#include <windows.h>
#include <stdint.h>

namespace usbcam {

static const wchar_t* SHARED_MEM_NAME    = L"Local\\UsbCamStudio_FrameBuffer_v1";
static const wchar_t* SHARED_EVENT_NAME  = L"Local\\UsbCamStudio_NewFrame_v1";
static const uint32_t SHARED_MAGIC       = 0x5643414Du; // 'MCAV'
static const uint32_t SHARED_VERSION     = 1u;

static const uint32_t MAX_FRAME_WIDTH    = 1920u;
static const uint32_t MAX_FRAME_HEIGHT   = 1088u; // accommodates H.264 16x16 macroblock-aligned 1080p (1920x1088)
// NV12 size = W * H * 3 / 2 (1920*1080*3/2 = 3,110,400 bytes)
static const uint32_t MAX_NV12_BYTES     = (MAX_FRAME_WIDTH * MAX_FRAME_HEIGHT * 3u) / 2u;
static const uint32_t SLOT_COUNT         = 3u; // Triple buffering: writer never blocks reader

struct SharedFrameSlot {
    volatile uint32_t seq;            // Monotonic sequence written AFTER data is copied
    uint32_t          width;          // Active frame width (<= MAX_FRAME_WIDTH)
    uint32_t          height;         // Active frame height (<= MAX_FRAME_HEIGHT)
    uint32_t          stride;         // Row stride in bytes (== width for tight NV12)
    uint32_t          dataSize;       // Bytes valid in data[] (width * height * 3 / 2)
    uint32_t          reserved;
    int64_t           timestampUs;    // Capture/presentation timestamp (us)
    uint8_t           data[MAX_NV12_BYTES];
};

struct SharedFrameHeader {
    uint32_t          magic;          // SHARED_MAGIC
    uint32_t          version;        // SHARED_VERSION
    volatile LONG     latestSlot;     // Index 0..SLOT_COUNT-1 of most recent completed frame
    volatile LONG     globalSeq;      // Incremented on every published frame
    volatile LONG     writerActive;   // 1 while desktop engine is actively streaming
    volatile DWORD    writerPid;      // Process ID of writer
    volatile int64_t  heartbeatTickMs;// GetTickCount64() of last writer heartbeat/frame
    volatile uint32_t streamWidth;    // Configured stream width
    volatile uint32_t streamHeight;   // Configured stream height
    volatile uint32_t streamFps;      // Configured stream FPS
    volatile uint32_t droppedFrames;  // Frames overwritten before being read
    volatile uint32_t reserved[8];
    SharedFrameSlot   slots[SLOT_COUNT];
};

inline SIZE_T SharedFrameBufferSize() {
    return sizeof(SharedFrameHeader);
}

class SharedFrameWriter {
public:
    SharedFrameWriter() : m_map(NULL), m_event(NULL), m_view(NULL), m_writeIdx(0) {}
    ~SharedFrameWriter() { Close(); }

    bool OpenOrCreate() {
        Close();
        SIZE_T sz = SharedFrameBufferSize();
        DWORD szHigh = static_cast<DWORD>((static_cast<uint64_t>(sz) >> 32) & 0xFFFFFFFFu);
        DWORD szLow  = static_cast<DWORD>(sz & 0xFFFFFFFFu);

        m_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, szHigh, szLow, SHARED_MEM_NAME);
        if (!m_map) return false;

        bool alreadyExists = (GetLastError() == ERROR_ALREADY_EXISTS);
        m_view = static_cast<SharedFrameHeader*>(MapViewOfFile(m_map, FILE_MAP_ALL_ACCESS, 0, 0, sz));
        if (!m_view) {
            CloseHandle(m_map);
            m_map = NULL;
            return false;
        }

        if (!alreadyExists || m_view->magic != SHARED_MAGIC || m_view->version != SHARED_VERSION) {
            ZeroMemory(m_view, sizeof(SharedFrameHeader) - sizeof(m_view->slots));
            m_view->magic = SHARED_MAGIC;
            m_view->version = SHARED_VERSION;
            m_view->latestSlot = -1;
            m_view->globalSeq = 0;
            for (uint32_t i = 0; i < SLOT_COUNT; ++i) {
                m_view->slots[i].seq = 0;
            }
        }

        m_event = CreateEventW(NULL, FALSE, FALSE, SHARED_EVENT_NAME);
        m_view->writerPid = GetCurrentProcessId();
        m_view->heartbeatTickMs = static_cast<int64_t>(GetTickCount64());
        return true;
    }

    void SetActive(bool active, uint32_t width, uint32_t height, uint32_t fps) {
        if (!m_view) return;
        m_view->streamWidth = width;
        m_view->streamHeight = height;
        m_view->streamFps = fps;
        InterlockedExchange(&m_view->writerActive, active ? 1 : 0);
        m_view->heartbeatTickMs = static_cast<int64_t>(GetTickCount64());
        if (m_event) SetEvent(m_event);
    }

    void Heartbeat() {
        if (!m_view) return;
        m_view->heartbeatTickMs = static_cast<int64_t>(GetTickCount64());
    }

    // Write a tightly packed NV12 frame into the next free slot.
    // Returns false if dimensions exceed capacity.
    bool WriteNV12(const uint8_t* nv12, uint32_t width, uint32_t height, uint32_t srcStride, int64_t timestampUs) {
        if (!m_view || !nv12) return false;
        if (width == 0 || height == 0 || width > MAX_FRAME_WIDTH || height > MAX_FRAME_HEIGHT) return false;
        if ((width & 1u) != 0 || (height & 1u) != 0) return false;

        uint32_t idx = m_writeIdx % SLOT_COUNT;
        if (static_cast<LONG>(idx) == m_view->latestSlot) {
            idx = (idx + 1) % SLOT_COUNT;
        }
        m_writeIdx = (idx + 1) % SLOT_COUNT;

        SharedFrameSlot& slot = m_view->slots[idx];
        // Copy Y plane
        const uint8_t* srcY = nv12;
        uint8_t* dstY = slot.data;
        if (srcStride == width) {
            memcpy(dstY, srcY, static_cast<size_t>(width) * height);
        } else {
            for (uint32_t y = 0; y < height; ++y) {
                memcpy(dstY + static_cast<size_t>(y) * width, srcY + static_cast<size_t>(y) * srcStride, width);
            }
        }

        // Copy UV plane
        const uint8_t* srcUV = nv12 + static_cast<size_t>(srcStride) * height;
        uint8_t* dstUV = slot.data + static_cast<size_t>(width) * height;
        uint32_t uvHeight = height / 2u;
        if (srcStride == width) {
            memcpy(dstUV, srcUV, static_cast<size_t>(width) * uvHeight);
        } else {
            for (uint32_t y = 0; y < uvHeight; ++y) {
                memcpy(dstUV + static_cast<size_t>(y) * width, srcUV + static_cast<size_t>(y) * srcStride, width);
            }
        }

        slot.width = width;
        slot.height = height;
        slot.stride = width;
        slot.dataSize = (width * height * 3u) / 2u;
        slot.timestampUs = timestampUs;

        LONG nextSeq = InterlockedIncrement(&m_view->globalSeq);
        slot.seq = static_cast<uint32_t>(nextSeq);

        MemoryBarrier();
        InterlockedExchange(&m_view->latestSlot, static_cast<LONG>(idx));
        InterlockedExchange(&m_view->writerActive, 1);
        m_view->streamWidth = width;
        m_view->streamHeight = height;
        m_view->heartbeatTickMs = static_cast<int64_t>(GetTickCount64());

        if (m_event) SetEvent(m_event);
        return true;
    }

    // Reserve direct destination pointer inside next NV12 slot to eliminate extra copy.
    uint8_t* BeginDirectWrite(uint32_t width, uint32_t height, uint32_t& outIdx) {
        if (!m_view || width == 0 || height == 0 || width > MAX_FRAME_WIDTH || height > MAX_FRAME_HEIGHT) return NULL;
        uint32_t idx = m_writeIdx % SLOT_COUNT;
        if (static_cast<LONG>(idx) == m_view->latestSlot) {
            idx = (idx + 1) % SLOT_COUNT;
        }
        m_writeIdx = (idx + 1) % SLOT_COUNT;
        outIdx = idx;
        return m_view->slots[idx].data;
    }

    void EndDirectWrite(uint32_t idx, uint32_t width, uint32_t height, int64_t timestampUs) {
        if (!m_view || idx >= SLOT_COUNT) return;
        SharedFrameSlot& slot = m_view->slots[idx];
        slot.width = width;
        slot.height = height;
        slot.stride = width;
        slot.dataSize = (width * height * 3u) / 2u;
        slot.timestampUs = timestampUs;
        LONG nextSeq = InterlockedIncrement(&m_view->globalSeq);
        slot.seq = static_cast<uint32_t>(nextSeq);
        MemoryBarrier();
        InterlockedExchange(&m_view->latestSlot, static_cast<LONG>(idx));
        InterlockedExchange(&m_view->writerActive, 1);
        m_view->streamWidth = width;
        m_view->streamHeight = height;
        m_view->heartbeatTickMs = static_cast<int64_t>(GetTickCount64());
        if (m_event) SetEvent(m_event);
    }

    void Close() {
        if (m_view) {
            InterlockedExchange(&m_view->writerActive, 0);
            UnmapViewOfFile(m_view);
            m_view = NULL;
        }
        if (m_event) { CloseHandle(m_event); m_event = NULL; }
        if (m_map) { CloseHandle(m_map); m_map = NULL; }
    }

private:
    HANDLE             m_map;
    HANDLE             m_event;
    SharedFrameHeader* m_view;
    uint32_t           m_writeIdx;
};

class SharedFrameReader {
public:
    SharedFrameReader() : m_map(NULL), m_event(NULL), m_view(NULL), m_lastSeq(0) {}
    ~SharedFrameReader() { Close(); }

    bool TryOpen() {
        if (m_view) return true;
        m_map = OpenFileMappingW(FILE_MAP_READ, FALSE, SHARED_MEM_NAME);
        if (!m_map) return false;
        m_view = static_cast<SharedFrameHeader*>(MapViewOfFile(m_map, FILE_MAP_READ, 0, 0, SharedFrameBufferSize()));
        if (!m_view || m_view->magic != SHARED_MAGIC || m_view->version != SHARED_VERSION) {
            Close();
            return false;
        }
        m_event = OpenEventW(SYNCHRONIZE, FALSE, SHARED_EVENT_NAME);
        return true;
    }

    bool IsWriterAlive() const {
        if (!m_view) return false;
        if (!m_view->writerActive) return false;
        int64_t nowMs = static_cast<int64_t>(GetTickCount64());
        return (nowMs - m_view->heartbeatTickMs) < 2500;
    }

    // Waits briefly for a new frame event if available.
    bool WaitForNewFrame(DWORD timeoutMs) {
        if (!m_event) {
            Sleep(timeoutMs > 4 ? 4 : timeoutMs);
            return false;
        }
        return WaitForSingleObject(m_event, timeoutMs) == WAIT_OBJECT_0;
    }

    // Copies the latest NV12 frame into caller-provided buffer if a valid frame exists.
    // Always returns the LATEST frame (never queues outdated frames).
    bool ReadLatestNV12(uint8_t* dst, uint32_t dstCapacity, uint32_t& outW, uint32_t& outH,
                        uint32_t& outSeq, int64_t& outTsUs, bool& outIsNew) {
        outIsNew = false;
        if (!TryOpen()) return false;
        if (!IsWriterAlive()) return false;

        LONG idx = m_view->latestSlot;
        if (idx < 0 || idx >= static_cast<LONG>(SLOT_COUNT)) return false;

        const SharedFrameSlot& slot = m_view->slots[idx];
        uint32_t seqBefore = slot.seq;
        MemoryBarrier(); // Ensure seqBefore is read before frame metadata/data
        uint32_t w = slot.width;
        uint32_t h = slot.height;
        uint32_t sz = slot.dataSize;
        int64_t ts = slot.timestampUs;

        if (w == 0 || h == 0 || sz == 0 || sz > dstCapacity || sz > MAX_NV12_BYTES) return false;

        memcpy(dst, slot.data, sz);
        MemoryBarrier();
        uint32_t seqAfter = slot.seq;
        if (seqBefore != seqAfter) {
            // Slot was overwritten mid-read; retry once from current latestSlot
            idx = m_view->latestSlot;
            if (idx < 0 || idx >= static_cast<LONG>(SLOT_COUNT)) return false;
            const SharedFrameSlot& s2 = m_view->slots[idx];
            w = s2.width; h = s2.height; sz = s2.dataSize; ts = s2.timestampUs; seqAfter = s2.seq;
            if (w == 0 || h == 0 || sz == 0 || sz > dstCapacity || sz > MAX_NV12_BYTES) return false;
            memcpy(dst, s2.data, sz);
        }

        outW = w;
        outH = h;
        outSeq = seqAfter;
        outTsUs = ts;
        outIsNew = (seqAfter != m_lastSeq);
        m_lastSeq = seqAfter;
        return true;
    }

    void Close() {
        if (m_view) { UnmapViewOfFile(m_view); m_view = NULL; }
        if (m_event) { CloseHandle(m_event); m_event = NULL; }
        if (m_map) { CloseHandle(m_map); m_map = NULL; }
        m_lastSeq = 0;
    }

private:
    HANDLE             m_map;
    HANDLE             m_event;
    SharedFrameHeader* m_view;
    uint32_t           m_lastSeq;
};

} // namespace usbcam
