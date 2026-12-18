// xdrcamsrc.cpp
// Frame Server custom media source for the Apple Studio Display camera (USB 05AC:1116, interface 0).
// Stage A: synthetic NV12 frames + logging of everything Frame Server asks for + USB access probe.
// Test switches are read from C:\ProgramData\XdrCam\xdrcam.cfg (key=value per line) at source creation.

#include <windows.h>
#include <winusb.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <ks.h>
#include <ksproxy.h>
#include <ksmedia.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <new>
#include <deque>

static const GUID CLSID_XdrCamSource = { 0x7b1f3e52, 0x9c4a, 0x4d8e, { 0xa6, 0xb3, 0x2f, 0x50, 0xc8, 0xd9, 0xe1, 0x47 } };

// ---------------------------------------------------------------- helpers
static void Log(const char* fmt, ...)
{
    char msg[900];
    va_list ap; va_start(ap, fmt); _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap); va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    char line[1024];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "%02u:%02u:%02u.%03u [%lu:%lu] %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                GetCurrentProcessId(), GetCurrentThreadId(), msg);
    OutputDebugStringA(line);
    HANDLE h = CreateFileW(L"C:\\ProgramData\\XdrCam\\xdrcamsrc.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, line, (DWORD)strlen(line), &w, NULL); CloseHandle(h); }
}

struct GuidText {
    char s[40];
    explicit GuidText(REFGUID g) {
        _snprintf_s(s, sizeof(s), _TRUNCATE, "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", g.Data1, g.Data2, g.Data3,
                    g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    }
};

struct AutoLock {
    CRITICAL_SECTION& cs;
    explicit AutoLock(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
    ~AutoLock() { LeaveCriticalSection(&cs); }
};

template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// Test switches. Defaults mirror Microsoft's reference source as closely as possible.
struct Cfg {
    int copyact = 0;     // copy the activation attributes into the source attributes
    int srctype = 0;     // set MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE on the source
    int profiles = 2;    // 0 none, 1 Legacy, 2 Legacy + HighFrameRate
    int alloc = 1;       // expose IMFSampleAllocatorControl and use the pipeline allocator
    int mintypes = 1;    // minimal media type attributes
    int res = 2;         // 0: 1920x1080 + 1280x720, 1: 640x480, 2: 1920x1080 only
    int real = 1;        // stream the real camera (HEVC) instead of the test pattern
    int cs = 1;          // switch Center Stage (ROI auto) on while streaming
    int frm = 2;         // UVC frame index of the HEVC format (2 = 1920x1080)
    int d3d = 1;         // SetD3DManager returns E_NOTIMPL
    int select = 0;      // SelectStream(0) at creation
    int srccopy = 1;     // GetSourceAttributes returns a copy
    int logattrs = 1;    // log attribute reads
    int probe = 1;       // USB access probe
    int wrap = 1;        // hand out logging wrappers for the presentation/stream descriptors and media types
    int shared = 1;      // MF_DEVICESTREAM_FRAMESERVER_SHARED: -1 not set, 0, 1
    int fstypes = 1;     // set MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES
    int rgb = 0;         // also offer RGB32 (the reference source does)
    int ksevent = 0;     // KsEvent result: 0 ERROR_SET_NOT_FOUND, 1 S_OK, 2 ERROR_NOT_FOUND, 3 E_NOTIMPL, 4 ERROR_NOT_SUPPORTED
    int ksprop = 0;      // same choice for KsProperty
};
static Cfg g_cfg;
static volatile LONG g_auto = 1;     // Center Stage (ROI auto) wanted: shared by controls, registry and the stream thread
static volatile LONG g_zoom = 100;   // wanted zoom (device units 100..600); 100 = widest view (the device default of 160 is a tighter crop)

static void LoadCfg()
{
    Cfg c;
    FILE* f = nullptr;
    if (_wfopen_s(&f, L"C:\\ProgramData\\XdrCam\\xdrcam.cfg", L"rt") == 0 && f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            char* eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0; int v = atoi(eq + 1);
            struct { const char* n; int* p; } keys[] = { {"copyact",&c.copyact}, {"srctype",&c.srctype}, {"profiles",&c.profiles}, {"alloc",&c.alloc}, {"mintypes",&c.mintypes},
                {"res",&c.res}, {"d3d",&c.d3d}, {"select",&c.select}, {"srccopy",&c.srccopy}, {"logattrs",&c.logattrs}, {"probe",&c.probe},
                {"wrap",&c.wrap}, {"shared",&c.shared}, {"fstypes",&c.fstypes}, {"rgb",&c.rgb}, {"ksevent",&c.ksevent}, {"ksprop",&c.ksprop}, {"real",&c.real}, {"cs",&c.cs}, {"frm",&c.frm} };
            for (auto& k : keys) if (!strcmp(line, k.n)) *k.p = v;
        }
        fclose(f);
    }
    g_cfg = c;
    InterlockedExchange(&g_auto, c.cs ? 1 : 0);
    Log("cfg copyact=%d srctype=%d profiles=%d alloc=%d mintypes=%d res=%d d3d=%d select=%d srccopy=%d logattrs=%d probe=%d wrap=%d shared=%d fstypes=%d rgb=%d",
        c.copyact, c.srctype, c.profiles, c.alloc, c.mintypes, c.res, c.d3d, c.select, c.srccopy, c.logattrs, c.probe, c.wrap, c.shared, c.fstypes, c.rgb);
}

static HRESULT KsResult(int sel)
{
    switch (sel) {
    case 1: return S_OK;
    case 2: return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    case 3: return E_NOTIMPL;
    case 4: return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    default: return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }
}

static void DumpAttrs(IMFAttributes* a)
{
    UINT32 n = 0; a->GetCount(&n);
    for (UINT32 i = 0; i < n; i++) {
        GUID k; PROPVARIANT v; PropVariantInit(&v);
        if (FAILED(a->GetItemByIndex(i, &k, &v))) continue;
        if (v.vt == VT_LPWSTR) Log("  attr %s = \"%ls\"", GuidText(k).s, v.pwszVal);
        else if (v.vt == VT_UI4) Log("  attr %s = %lu", GuidText(k).s, v.ulVal);
        else if (v.vt == VT_UI8) Log("  attr %s = %llu", GuidText(k).s, v.uhVal.QuadPart);
        else if (v.vt == VT_CLSID && v.puuid) Log("  attr %s = {%s}", GuidText(k).s, GuidText(*v.puuid).s);
        else Log("  attr %s vt=%u", GuidText(k).s, (unsigned)v.vt);
        PropVariantClear(&v);
    }
}

// Logging wrappers: forward everything to the real object and record what the caller reads
template <class I> class AttrFwd : public I {
protected:
    long m_ref = 1; I* m_in; const char* m_n;
    HRESULT L(const char* op, REFGUID k, HRESULT hr) { Log("  %s.%s %s -> %08lX", m_n, op, GuidText(k).s, hr); return hr; }
    AttrFwd(const char* n, I* in) : m_in(in), m_n(n) { m_in->AddRef(); }
    virtual ~AttrFwd() { m_in->Release(); }
    HRESULT FwdQI(REFIID r, void** p) { HRESULT hr = m_in->QueryInterface(r, p); Log("  %s.QI forwarded %s -> %08lX", m_n, GuidText(r).s, hr); return hr; }
public:
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { long c = InterlockedDecrement(&m_ref); if (!c) delete this; return c; }
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return L("GetItem", k, m_in->GetItem(k, v)); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return L("GetItemType", k, m_in->GetItemType(k, t)); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return L("CompareItem", k, m_in->CompareItem(k, v, r)); }
    STDMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r) override { Log("  %s.Compare", m_n); return m_in->Compare(o, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { HRESULT hr = m_in->GetUINT32(k, v); Log("  %s.GetUINT32 %s -> %08lX (%u)", m_n, GuidText(k).s, hr, (SUCCEEDED(hr) && v) ? *v : 0); return hr; }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { HRESULT hr = m_in->GetUINT64(k, v); Log("  %s.GetUINT64 %s -> %08lX (%llx)", m_n, GuidText(k).s, hr, (SUCCEEDED(hr) && v) ? *v : 0); return hr; }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { return L("GetDouble", k, m_in->GetDouble(k, v)); }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { HRESULT hr = m_in->GetGUID(k, v); Log("  %s.GetGUID %s -> %08lX (%s)", m_n, GuidText(k).s, hr, (SUCCEEDED(hr) && v) ? GuidText(*v).s : "-"); return hr; }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* n) override { return L("GetStringLength", k, m_in->GetStringLength(k, n)); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 c, UINT32* n) override { return L("GetString", k, m_in->GetString(k, v, c, n)); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* n) override { return L("GetAllocatedString", k, m_in->GetAllocatedString(k, v, n)); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* n) override { return L("GetBlobSize", k, m_in->GetBlobSize(k, n)); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* n) override { return L("GetBlob", k, m_in->GetBlob(k, b, c, n)); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* n) override { return L("GetAllocatedBlob", k, m_in->GetAllocatedBlob(k, b, n)); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID r, LPVOID* p) override { return L("GetUnknown", k, m_in->GetUnknown(k, r, p)); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return L("SetItem", k, m_in->SetItem(k, v)); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return L("DeleteItem", k, m_in->DeleteItem(k)); }
    STDMETHODIMP DeleteAllItems() override { Log("  %s.DeleteAllItems", m_n); return m_in->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { Log("  %s.SetUINT32 %s = %u", m_n, GuidText(k).s, v); return m_in->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return L("SetUINT64", k, m_in->SetUINT64(k, v)); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return L("SetDouble", k, m_in->SetDouble(k, v)); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { Log("  %s.SetGUID %s = %s", m_n, GuidText(k).s, GuidText(v).s); return m_in->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { Log("  %s.SetString %s = %ls", m_n, GuidText(k).s, v ? v : L"(null)"); return m_in->SetString(k, v); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 c) override { return L("SetBlob", k, m_in->SetBlob(k, b, c)); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* u) override { return L("SetUnknown", k, m_in->SetUnknown(k, u)); }
    STDMETHODIMP LockStore() override { return m_in->LockStore(); }
    STDMETHODIMP UnlockStore() override { return m_in->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* n) override { HRESULT hr = m_in->GetCount(n); Log("  %s.GetCount -> %u", m_n, n ? *n : 0); return hr; }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { HRESULT hr = m_in->GetItemByIndex(i, k, v); if (k && SUCCEEDED(hr)) Log("  %s.GetItemByIndex %u = %s", m_n, i, GuidText(*k).s); return hr; }
    STDMETHODIMP CopyAllItems(IMFAttributes* d) override { Log("  %s.CopyAllItems", m_n); return m_in->CopyAllItems(d); }
};

class AttrLog final : public AttrFwd<IMFAttributes> {
public:
    AttrLog(const char* n, IMFAttributes* a) : AttrFwd(n, a) {}
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFAttributes)) { *p = static_cast<IMFAttributes*>(this); AddRef(); return S_OK; }
        return FwdQI(r, p);
    }
};

class MtLog final : public AttrFwd<IMFMediaType> {
public:
    MtLog(const char* n, IMFMediaType* a) : AttrFwd(n, a) {}
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFAttributes) || r == __uuidof(IMFMediaType)) { *p = static_cast<IMFMediaType*>(this); AddRef(); return S_OK; }
        return FwdQI(r, p);
    }
    STDMETHODIMP GetMajorType(GUID* g) override { HRESULT hr = m_in->GetMajorType(g); Log("  %s.GetMajorType -> %08lX", m_n, hr); return hr; }
    STDMETHODIMP IsCompressedFormat(BOOL* b) override { HRESULT hr = m_in->IsCompressedFormat(b); Log("  %s.IsCompressedFormat -> %08lX", m_n, hr); return hr; }
    STDMETHODIMP IsEqual(IMFMediaType* o, DWORD* f) override { HRESULT hr = m_in->IsEqual(o, f); Log("  %s.IsEqual -> %08lX flags=%lX", m_n, hr, f ? *f : 0); return hr; }
    STDMETHODIMP GetRepresentation(GUID g, LPVOID* r) override { HRESULT hr = m_in->GetRepresentation(g, r); Log("  %s.GetRepresentation %s -> %08lX", m_n, GuidText(g).s, hr); return hr; }
    STDMETHODIMP FreeRepresentation(GUID g, LPVOID r) override { return m_in->FreeRepresentation(g, r); }
};

class MthLog final : public IMFMediaTypeHandler {
    long m_ref = 1; IMFMediaTypeHandler* m_in;
public:
    explicit MthLog(IMFMediaTypeHandler* h) : m_in(h) { m_in->AddRef(); }
    ~MthLog() { m_in->Release(); }
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFMediaTypeHandler)) { *p = static_cast<IMFMediaTypeHandler*>(this); AddRef(); return S_OK; }
        HRESULT hr = m_in->QueryInterface(r, p); Log("  mth.QI forwarded %s -> %08lX", GuidText(r).s, hr); return hr;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { long c = InterlockedDecrement(&m_ref); if (!c) delete this; return c; }
    STDMETHODIMP IsMediaTypeSupported(IMFMediaType* t, IMFMediaType** o) override { HRESULT hr = m_in->IsMediaTypeSupported(t, o); Log("  mth.IsMediaTypeSupported -> %08lX", hr); return hr; }
    STDMETHODIMP GetMediaTypeCount(DWORD* n) override { HRESULT hr = m_in->GetMediaTypeCount(n); Log("  mth.GetMediaTypeCount -> %08lX (%lu)", hr, n ? *n : 0); return hr; }
    STDMETHODIMP GetMediaTypeByIndex(DWORD i, IMFMediaType** t) override {
        HRESULT hr = m_in->GetMediaTypeByIndex(i, t); Log("  mth.GetMediaTypeByIndex %lu -> %08lX", i, hr);
        if (SUCCEEDED(hr) && t && *t) { IMFMediaType* w = new (std::nothrow) MtLog(i == 0 ? "mt0" : "mtN", *t); if (w) { (*t)->Release(); *t = w; } }
        return hr;
    }
    STDMETHODIMP SetCurrentMediaType(IMFMediaType* t) override { HRESULT hr = m_in->SetCurrentMediaType(t); Log("  mth.SetCurrentMediaType -> %08lX", hr); return hr; }
    STDMETHODIMP GetCurrentMediaType(IMFMediaType** t) override {
        HRESULT hr = m_in->GetCurrentMediaType(t); Log("  mth.GetCurrentMediaType -> %08lX", hr);
        if (SUCCEEDED(hr) && t && *t) { IMFMediaType* w = new (std::nothrow) MtLog("mtCur", *t); if (w) { (*t)->Release(); *t = w; } }
        return hr;
    }
    STDMETHODIMP GetMajorType(GUID* g) override { HRESULT hr = m_in->GetMajorType(g); Log("  mth.GetMajorType -> %08lX", hr); return hr; }
};

class SdLog final : public AttrFwd<IMFStreamDescriptor> {
public:
    SdLog(const char* n, IMFStreamDescriptor* a) : AttrFwd(n, a) {}
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFAttributes) || r == __uuidof(IMFStreamDescriptor)) { *p = static_cast<IMFStreamDescriptor*>(this); AddRef(); return S_OK; }
        return FwdQI(r, p);
    }
    STDMETHODIMP GetStreamIdentifier(DWORD* id) override { HRESULT hr = m_in->GetStreamIdentifier(id); Log("  %s.GetStreamIdentifier -> %08lX (%lu)", m_n, hr, id ? *id : 0); return hr; }
    STDMETHODIMP GetMediaTypeHandler(IMFMediaTypeHandler** h) override {
        HRESULT hr = m_in->GetMediaTypeHandler(h); Log("  %s.GetMediaTypeHandler -> %08lX", m_n, hr);
        if (SUCCEEDED(hr) && h && *h) { IMFMediaTypeHandler* w = new (std::nothrow) MthLog(*h); if (w) { (*h)->Release(); *h = w; } }
        return hr;
    }
};

class PdLog final : public AttrFwd<IMFPresentationDescriptor> {
public:
    PdLog(const char* n, IMFPresentationDescriptor* a) : AttrFwd(n, a) {}
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFAttributes) || r == __uuidof(IMFPresentationDescriptor)) { *p = static_cast<IMFPresentationDescriptor*>(this); AddRef(); return S_OK; }
        return FwdQI(r, p);
    }
    STDMETHODIMP GetStreamDescriptorCount(DWORD* n) override { HRESULT hr = m_in->GetStreamDescriptorCount(n); Log("  %s.GetStreamDescriptorCount -> %08lX (%lu)", m_n, hr, n ? *n : 0); return hr; }
    STDMETHODIMP GetStreamDescriptorByIndex(DWORD i, BOOL* sel, IMFStreamDescriptor** sd) override {
        HRESULT hr = m_in->GetStreamDescriptorByIndex(i, sel, sd); Log("  %s.GetStreamDescriptorByIndex %lu -> %08lX selected=%d", m_n, i, hr, sel ? *sel : -1);
        if (SUCCEEDED(hr) && sd && *sd) { IMFStreamDescriptor* w = new (std::nothrow) SdLog("sd", *sd); if (w) { (*sd)->Release(); *sd = w; } }
        return hr;
    }
    STDMETHODIMP SelectStream(DWORD i) override { HRESULT hr = m_in->SelectStream(i); Log("  %s.SelectStream %lu -> %08lX", m_n, i, hr); return hr; }
    STDMETHODIMP DeselectStream(DWORD i) override { HRESULT hr = m_in->DeselectStream(i); Log("  %s.DeselectStream %lu -> %08lX", m_n, i, hr); return hr; }
    STDMETHODIMP Clone(IMFPresentationDescriptor** pp) override {
        HRESULT hr = m_in->Clone(pp); Log("  %s.Clone -> %08lX", m_n, hr);
        if (SUCCEEDED(hr) && pp && *pp) { IMFPresentationDescriptor* w = new (std::nothrow) PdLog("pdClone", *pp); if (w) { (*pp)->Release(); *pp = w; } }
        return hr;
    }
};
static HRESULT SetStreamAttrs(IMFAttributes* a)
{
    HRESULT hr = a->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE);
    if (SUCCEEDED(hr)) hr = a->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
    if (SUCCEEDED(hr) && g_cfg.shared >= 0) hr = a->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, (UINT32)g_cfg.shared);
    if (SUCCEEDED(hr) && g_cfg.fstypes) hr = a->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
    return hr;
}

static HRESULT MakeType(UINT32 w, UINT32 h, IMFMediaType** pp, bool rgb = false)
{
    IMFMediaType* mt = nullptr;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    mt->SetGUID(MF_MT_SUBTYPE, rgb ? MFVideoFormat_RGB32 : MFVideoFormat_NV12);
    mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, w, h);
    MFSetAttributeRatio(mt, MF_MT_FRAME_RATE, 30, 1);
    mt->SetUINT32(MF_MT_AVG_BITRATE, w * h * (rgb ? 32 : 12) * 30);
    MFSetAttributeRatio(mt, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (!g_cfg.mintypes && !rgb) {
        mt->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
        mt->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
        mt->SetUINT32(MF_MT_SAMPLE_SIZE, w * h * 3 / 2);
    }
    *pp = mt;
    return S_OK;
}

// NV12 test picture: eight colour bars and a white stripe that moves with the frame number.
static HRESULT FillBuffer(IMFMediaBuffer* buf, UINT32 w, UINT32 h, UINT32 n)
{
    static const BYTE bars[8][3] = { {235,128,128}, {210,16,146}, {170,166,16}, {145,54,34}, {106,202,222}, {81,90,240}, {41,240,110}, {16,128,128} };
    IMF2DBuffer* b2 = nullptr;
    HRESULT hr = buf->QueryInterface(__uuidof(IMF2DBuffer), (void**)&b2);
    if (FAILED(hr)) return hr;
    BYTE* scan0 = nullptr; LONG pitch = 0;
    hr = b2->Lock2D(&scan0, &pitch);
    if (SUCCEEDED(hr)) {
        UINT32 barW = w / 8, mv = (n * 8) % w;
        for (UINT32 y = 0; y < h; y++) {
            BYTE* row = scan0 + (LONG_PTR)pitch * y;
            for (UINT32 b = 0; b < 8; b++) memset(row + b * barW, bars[b][0], b == 7 ? w - 7 * barW : barW);
            for (UINT32 x = mv; x < mv + 24 && x < w; x++) row[x] = 255;
        }
        for (UINT32 y = 0; y < h / 2; y++) {
            BYTE* row = scan0 + (LONG_PTR)pitch * (h + y);
            for (UINT32 x = 0; x + 1 < w; x += 2) { UINT32 b = x / barW; if (b > 7) b = 7; row[x] = bars[b][1]; row[x + 1] = bars[b][2]; }
        }
        b2->Unlock2D();
        DWORD len = 0;
        if (SUCCEEDED(b2->GetContiguousLength(&len))) buf->SetCurrentLength(len);
    }
    b2->Release();
    return hr;
}

// ---------------------------------------------------------------- stream
class Stream final : public IMFMediaStream2 {
    long m_ref = 1;
    CRITICAL_SECTION m_cs;
    IMFMediaSource* m_parent = nullptr;          // weak: cleared by the source on shutdown
    IMFMediaEventQueue* m_q = nullptr;
    IMFStreamDescriptor* m_sd = nullptr;
    IMFAttributes* m_attrs = nullptr;
    IMFVideoSampleAllocator* m_alloc = nullptr;
    bool m_allocInit = false;
    MF_STREAM_STATE m_state = MF_STREAM_STATE_STOPPED;
    bool m_shutdown = false;
    UINT32 m_w = 640, m_h = 480;
    long m_reqCount = 0;
    std::deque<IUnknown*> m_reqs;

    void DropRequests() { for (IUnknown* t : m_reqs) if (t) t->Release(); m_reqs.clear(); }
    IMFMediaEventQueue* QueueRef() { AutoLock l(m_cs); if (m_shutdown || !m_q) return nullptr; m_q->AddRef(); return m_q; }
    HRESULT CurrentType(IMFMediaType** pp) {
        IMFMediaTypeHandler* h = nullptr;
        HRESULT hr = m_sd ? m_sd->GetMediaTypeHandler(&h) : E_UNEXPECTED;
        if (SUCCEEDED(hr)) { hr = h->GetCurrentMediaType(pp); h->Release(); }
        return hr;
    }
    void StartLocked() {
        IMFMediaType* mt = nullptr;
        if (SUCCEEDED(CurrentType(&mt))) {
            UINT32 w = 0, hh = 0;
            if (SUCCEEDED(MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &hh)) && w && hh) { m_w = w; m_h = hh; }
            if (g_cfg.alloc) {
                HRESULT hr = S_OK;
                if (!m_alloc) { hr = MFCreateVideoSampleAllocatorEx(__uuidof(IMFVideoSampleAllocator), (void**)&m_alloc); Log("own allocator -> %08lX", hr); }
                if (SUCCEEDED(hr) && !m_allocInit) { hr = m_alloc->InitializeSampleAllocator(10, mt); m_allocInit = SUCCEEDED(hr); Log("InitializeSampleAllocator -> %08lX", hr); }
            }
            mt->Release();
        }
    }
    void StopLocked() {
        DropRequests();
        if (m_alloc && m_allocInit) { m_alloc->UninitializeSampleAllocator(); m_allocInit = false; }
    }
public:
    Stream() { InitializeCriticalSection(&m_cs); }
    ~Stream() { DropRequests(); SafeRelease(m_alloc); SafeRelease(m_q); SafeRelease(m_sd); SafeRelease(m_attrs); DeleteCriticalSection(&m_cs); }

    HRESULT Init(IMFMediaSource* parent, IMFStreamDescriptor* sd) {
        HRESULT hr = MFCreateEventQueue(&m_q);
        if (SUCCEEDED(hr)) hr = MFCreateAttributes(&m_attrs, 10);
        if (SUCCEEDED(hr)) hr = SetStreamAttrs(m_attrs);
        if (SUCCEEDED(hr)) { m_parent = parent; m_sd = sd; m_sd->AddRef(); }
        return hr;
    }
    IMFAttributes* Attrs() { return m_attrs; }
    IMFStreamDescriptor* Descriptor() { return m_sd; }
    HRESULT SetAllocator(IUnknown* a) {
        AutoLock l(m_cs);
        if (m_state == MF_STREAM_STATE_RUNNING) return MF_E_INVALID_STATE_TRANSITION;
        SafeRelease(m_alloc); m_allocInit = false;
        return a ? a->QueryInterface(__uuidof(IMFVideoSampleAllocator), (void**)&m_alloc) : S_OK;
    }
    void Shutdown() { AutoLock l(m_cs); if (m_shutdown) return; m_shutdown = true; m_parent = nullptr; StopLocked(); if (m_q) m_q->Shutdown(); }

    // worker side: take one pending request and build the sample for it
    bool TakeRequest(IUnknown** tok, UINT32* w, UINT32* h, IMFSample** sample) {
        AutoLock l(m_cs);
        if (m_shutdown || m_state != MF_STREAM_STATE_RUNNING || m_reqs.empty()) return false;
        *sample = nullptr;
        HRESULT hr;
        if (m_alloc && m_allocInit) hr = m_alloc->AllocateSample(sample);
        else {
            IMFMediaBuffer* buf = nullptr;
            hr = MFCreate2DMediaBuffer(m_w, m_h, MFVideoFormat_NV12.Data1, FALSE, &buf);
            if (SUCCEEDED(hr)) hr = MFCreateSample(sample);
            if (SUCCEEDED(hr)) hr = (*sample)->AddBuffer(buf);
            SafeRelease(buf);
        }
        if (FAILED(hr)) { if (*sample) { (*sample)->Release(); *sample = nullptr; } return false; }   // allocator empty: keep the request for the next tick
        *tok = m_reqs.front(); m_reqs.pop_front(); *w = m_w; *h = m_h;
        return true;
    }
    void Deliver(IMFSample* s, IUnknown* tok) {
        if (tok) s->SetUnknown(MFSampleExtension_Token, tok);
        IMFMediaEventQueue* q = QueueRef();
        if (q) { q->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, s); q->Release(); }
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFMediaEventGenerator) || r == __uuidof(IMFMediaStream) || r == __uuidof(IMFMediaStream2)) {
            *p = static_cast<IMFMediaStream2*>(this); AddRef(); return S_OK;
        }
        *p = nullptr; Log("Stream::QI unsupported %s", GuidText(r).s); return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { long c = InterlockedDecrement(&m_ref); if (!c) delete this; return c; }

    // IMFMediaEventGenerator
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent** e) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->GetEvent(f, e); q->Release(); return hr; }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* st) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->BeginGetEvent(cb, st); q->Release(); return hr; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->EndGetEvent(r, e); q->Release(); return hr; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT s, const PROPVARIANT* v) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->QueueEventParamVar(t, g, s, v); q->Release(); return hr; }

    // IMFMediaStream
    STDMETHODIMP GetMediaSource(IMFMediaSource** pp) override {
        if (!pp) return E_POINTER; AutoLock l(m_cs);
        if (m_shutdown || !m_parent) return MF_E_SHUTDOWN;
        *pp = m_parent; m_parent->AddRef(); return S_OK;
    }
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** pp) override {
        if (!pp) return E_POINTER; AutoLock l(m_cs);
        if (m_shutdown) return MF_E_SHUTDOWN;
        Log("Stream::GetStreamDescriptor");
        *pp = m_sd; m_sd->AddRef();
        if (g_cfg.wrap) { IMFStreamDescriptor* w = new (std::nothrow) SdLog("sdStream", *pp); if (w) { (*pp)->Release(); *pp = w; } }
        return S_OK;
    }
    STDMETHODIMP RequestSample(IUnknown* token) override {
        AutoLock l(m_cs);
        if (m_shutdown) return MF_E_SHUTDOWN;
        if (m_state != MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;
        if (InterlockedIncrement(&m_reqCount) <= 3) Log("RequestSample token=%p", token);
        if (token) token->AddRef();
        m_reqs.push_back(token);
        return S_OK;
    }

    // IMFMediaStream2
    STDMETHODIMP SetStreamState(MF_STREAM_STATE s) override {
        AutoLock l(m_cs);
        if (m_shutdown) return MF_E_SHUTDOWN;
        if (s != MF_STREAM_STATE_STOPPED && s != MF_STREAM_STATE_PAUSED && s != MF_STREAM_STATE_RUNNING) return MF_E_INVALID_STATE_TRANSITION;
        if (s == MF_STREAM_STATE_PAUSED) return S_OK;
        if (s == MF_STREAM_STATE_RUNNING && m_state != MF_STREAM_STATE_RUNNING) StartLocked();
        if (s == MF_STREAM_STATE_STOPPED && m_state != MF_STREAM_STATE_STOPPED) StopLocked();
        Log("Stream::SetStreamState %d -> %d (%ux%u)", (int)m_state, (int)s, m_w, m_h);
        m_state = s;
        return S_OK;
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* s) override { if (!s) return E_POINTER; AutoLock l(m_cs); *s = m_state; return S_OK; }
};

// ---------------------------------------------------------------- USB camera: HEVC isochronous stream -> decoded NV12
typedef void* (*PFN_create)(void);
typedef int (*PFN_decode)(void*, const BYTE*, int, BYTE*, int, int*, int*);
typedef void (*PFN_destroy)(void*);
struct IsoPkt { ULONG Offset, Length, Status; };
typedef BOOL (WINAPI *PFN_RegIso)(WINUSB_INTERFACE_HANDLE, UCHAR, PVOID, ULONG, PVOID*);
typedef BOOL (WINAPI *PFN_ReadIso)(PVOID, ULONG, ULONG, BOOL, ULONG, IsoPkt*, LPOVERLAPPED);
typedef BOOL (WINAPI *PFN_UnregIso)(PVOID);

// ---- per-display controls (each display keeps its own auto-framing / zoom, persisted in HKLM\SOFTWARE\XdrCam as AutoFraming_<id>, Zoom_<id>)
struct CamState { WCHAR id[80]; volatile LONG autoV; volatile LONG zoom; LONG regAuto; LONG regZoom; };
static CamState g_states[16]; static SRWLOCK g_stLock = SRWLOCK_INIT;
static void IdFromLink(const WCHAR* link, WCHAR* out) {   // "...mi_00#<instance id>#{guid}" -> "<instance id>"
    out[0] = 0; WCHAR low[600]; wcsncpy_s(low, link, _TRUNCATE); _wcslwr_s(low, 600);
    const WCHAR* a = wcsstr(low, L"mi_00#"); if (!a) { wcscpy_s(out, 80, L"default"); return; }
    a += 6; const WCHAR* b = wcsstr(a, L"#"); size_t n = b ? (size_t)(b - a) : wcslen(a); if (n > 78) n = 78;
    wmemcpy(out, a, n); out[n] = 0;
}
static bool RegGetDw(HKEY k, const WCHAR* name, const WCHAR* id, DWORD* v) {
    WCHAR nm[160]; if (id) swprintf_s(nm, L"%s_%s", name, id); else wcscpy_s(nm, name);
    DWORD t = 0, n = sizeof(*v); return RegQueryValueExW(k, nm, NULL, &t, (BYTE*)v, &n) == ERROR_SUCCESS && t == REG_DWORD;
}
// registry -> state; per-display value wins over the global default value
static void StateFromRegistry(CamState* s, bool force) {
    HKEY k; if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\XdrCam", 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    DWORD v;
    if (RegGetDw(k, L"AutoFraming", s->id, &v) || RegGetDw(k, L"AutoFraming", NULL, &v)) { if (force || (LONG)v != s->regAuto) { s->regAuto = (LONG)v; s->autoV = v ? 1 : 0; } }
    if (RegGetDw(k, L"Zoom", s->id, &v) || RegGetDw(k, L"Zoom", NULL, &v)) { if (force || (LONG)v != s->regZoom) { s->regZoom = (LONG)v; s->zoom = v ? (LONG)v : 100; } }
    RegCloseKey(k);
}
static void StateSave(CamState* s, const WCHAR* name, DWORD v) {
    HKEY k; if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\XdrCam", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) { Log("state: cannot open registry key for writing"); return; }
    WCHAR nm[160]; swprintf_s(nm, L"%s_%s", name, s->id);
    if (RegSetValueExW(k, nm, 0, REG_DWORD, (const BYTE*)&v, sizeof(v)) == ERROR_SUCCESS) { if (!wcscmp(name, L"AutoFraming")) s->regAuto = (LONG)v; else s->regZoom = (LONG)v; }
    RegCloseKey(k);
}
static CamState* StateFor(const WCHAR* link) {
    WCHAR id[80]; IdFromLink(link, id);
    AcquireSRWLockExclusive(&g_stLock); CamState* r = nullptr;
    for (int i = 0; i < 16; i++) if (g_states[i].id[0] && !wcscmp(g_states[i].id, id)) { r = &g_states[i]; break; }
    if (!r) for (int i = 0; i < 16; i++) if (!g_states[i].id[0]) {
        r = &g_states[i]; r->autoV = g_auto; r->zoom = g_zoom; r->regAuto = r->regZoom = -1; wcscpy_s(r->id, id);
        StateFromRegistry(r, true); break;
    }
    ReleaseSRWLockExclusive(&g_stLock);
    return r ? r : &g_states[15];
}

class UsbCam {
    static const int SLOTS = 32, PK = 32;
    CamState* m_st = nullptr;
    WCHAR m_link[600];
    HANDLE m_file = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE m_w = NULL, m_w1 = NULL;
    HANDLE m_thread = NULL, m_stop = NULL; HANDLE m_subs[16] = {}; SRWLOCK m_life = SRWLOCK_INIT; int m_users = 0;
    CRITICAL_SECTION m_cs;
    BYTE* m_nv12 = nullptr; int m_fw = 0, m_fh = 0; unsigned long long m_seq = 0;
    bool m_running = false, m_failed = false;
    int m_roiOn = 1, m_frm = 2;
    HMODULE m_dec = NULL; PFN_create m_create = nullptr; PFN_decode m_decode = nullptr; PFN_destroy m_destroy = nullptr; void* m_dctx = nullptr;
    PFN_RegIso m_reg = nullptr; PFN_ReadIso m_read = nullptr; PFN_UnregIso m_unreg = nullptr;
    unsigned long long m_frames = 0, m_decoded = 0, m_bad = 0, m_lost = 0, m_pktErr = 0;

    int Ctl(WINUSB_INTERFACE_HANDLE h, BYTE bm, BYTE rq, WORD sel, WORD idx, BYTE* buf, WORD len) {
        WINUSB_SETUP_PACKET sp = { bm, rq, (USHORT)(sel << 8), idx, len }; ULONG x = 0;
        if (!WinUsb_ControlTransfer(h, sp, buf, len, &x, NULL)) return -(int)GetLastError();
        return (int)x;
    }
    bool LoadDecoder() {
        WCHAR path[MAX_PATH]; HMODULE self = NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&LoadCfg, &self);
        GetModuleFileNameW(self, path, MAX_PATH);
        WCHAR* sl = wcsrchr(path, L'\\'); if (sl) *(sl + 1) = 0;
        wcscat_s(path, L"hevcdec.dll");
        m_dec = LoadLibraryW(path);
        if (!m_dec) m_dec = LoadLibraryW(L"C:\\ProgramData\\XdrCam\\bin\\hevcdec.dll");
        if (!m_dec) { Log("usbcam: hevcdec.dll not loaded (%lu) %ls", GetLastError(), path); return false; }
        m_create = (PFN_create)GetProcAddress(m_dec, "hevc_create");
        m_decode = (PFN_decode)GetProcAddress(m_dec, "hevc_decode_nv12");
        m_destroy = (PFN_destroy)GetProcAddress(m_dec, "hevc_destroy");
        if (!m_create || !m_decode || !m_destroy) { Log("usbcam: decoder exports missing"); return false; }
        m_dctx = m_create();
        Log("usbcam: decoder %s", m_dctx ? "ready" : "create failed");
        return m_dctx != nullptr;
    }
    void RoiAuto(bool on) {
        BYTE c[10] = {};
        int g = Ctl(m_w, 0xA1, 0x81, 0x14, 0x0100, c, 10);
        if (g != 10) { Log("usbcam: ROI get failed %d", g); return; }
        if (on) c[8] |= 0x20; else c[8] &= 0xDF;
        int s = Ctl(m_w, 0x21, 0x01, 0x14, 0x0100, c, 10);
        Log("usbcam: ROI auto %s -> %d", on ? "on" : "off", s);
    }
    LONG m_autoApplied = -1, m_zoomApplied = 0; DWORD m_lastPoll = 0, m_lastRoiLog = 0; BYTE m_lastRoi[10] = {};
    void SetZoomDev(int z) {
        BYTE b[2] = { (BYTE)(z & 0xFF), (BYTE)((z >> 8) & 0xFF) };
        int r = Ctl(m_w, 0x21, 0x01, 0x0B, 0x0100, b, 2);
        Log("usbcam: zoom %d -> %d", z, r);
    }
    void PollRegistry() { if (m_st) StateFromRegistry(m_st, false); }
    void ApplyControls() {
        DWORD now = GetTickCount();
        if (now - m_lastPoll > 1000) { m_lastPoll = now; PollRegistry(); }
        if (m_st->autoV && now - m_lastRoiLog > 1000) {   // diagnostics: what crop does the display pick while it tracks?
            m_lastRoiLog = now; BYTE c[10] = {}; int g = Ctl(m_w, 0xA1, 0x81, 0x14, 0x0100, c, 10);
            if (g == 10 && memcmp(c, m_lastRoi, 10) != 0) { memcpy(m_lastRoi, c, 10); Log("usbcam: ROI now top=%u left=%u bottom=%u right=%u auto=%02X%02X zoom=%ld", c[0] | c[1] << 8, c[2] | c[3] << 8, c[4] | c[5] << 8, c[6] | c[7] << 8, c[9], c[8], (long)m_st->zoom); }
        }        LONG a = m_st->autoV; if (a != m_autoApplied) { RoiAuto(a != 0); m_autoApplied = a; }
        LONG z = m_st->zoom; if (z != m_zoomApplied && z >= 100 && z <= 600) { SetZoomDev(z); m_zoomApplied = z; }
    }
    bool m_needIdr = false;
    static bool HasIdr(const BYTE* d, int n) {   // Annex-B scan for an IDR / CRA slice NAL (types 19..21)
        for (int i = 0; i + 3 < n; i++) if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) { int t = (d[i + 3] >> 1) & 0x3F; if (t >= 19 && t <= 21) return true; }
        return false;
    }
    void OnFrame(const BYTE* d, int n, bool damaged) {
        m_frames++;
        if (damaged) { m_needIdr = true; m_lost++; return; }               // lost packets: keep the last good picture
        if (m_needIdr) { if (!HasIdr(d, n)) return; m_needIdr = false; }   // wait for the next key frame, no smeared P-frames
        int w = 0, h = 0;
        static thread_local BYTE* out = nullptr; if (!out) out = (BYTE*)malloc(4096 * 2304 * 3 / 2);
        int r = m_decode(m_dctx, d, n, out, 4096 * 2304 * 3 / 2, &w, &h);
        if (r == 1) {
            m_decoded++;
            AutoLock l(m_cs);
            if (!m_nv12 || m_fw != w || m_fh != h) { free(m_nv12); m_nv12 = (BYTE*)malloc((size_t)w * h * 3 / 2); m_fw = w; m_fh = h; }
            memcpy(m_nv12, out, (size_t)w * h * 3 / 2); m_seq++;
            for (int i = 0; i < 16; i++) if (m_subs[i]) SetEvent(m_subs[i]);
        } else if (r < 0) { m_needIdr = true; if (++m_bad <= 5) Log("usbcam: decode error %d (frame %llu, %d bytes)", r, m_frames, n); }
    }
    static DWORD WINAPI Thunk(void* p) { return static_cast<UsbCam*>(p)->Run(); }
    DWORD Run() {
        // negotiate: HEVC (format 5), frame m_frm (2 = 1920x1080), 30 fps
        BYTE probe[48] = {}; probe[0] = 1; probe[2] = 5; probe[3] = (BYTE)m_frm; *(UINT32*)(probe + 4) = 333333;
        int r = Ctl(m_w1, 0x21, 0x01, 0x01, 0x0001, probe, 48);
        BYTE got[48] = {}; int g = Ctl(m_w1, 0xA1, 0x81, 0x01, 0x0001, got, 48);
        if (g < 34) { Log("usbcam: probe failed set=%d get=%d", r, g); m_failed = true; return 1; }
        UINT32 maxPayload = *(UINT32*)(got + 22), maxFrame = *(UINT32*)(got + 18);
        r = Ctl(m_w1, 0x21, 0x01, 0x02, 0x0001, got, 48);
        Log("usbcam: probe fmt=%u frm=%u maxFrame=%u maxPayload=%u commit=%d", got[2], got[3], maxFrame, maxPayload, r);
        static const int altSz[4] = { 540, 1080, 2190, 2700 };
        int alt = 4; for (int i = 0; i < 4; i++) if ((UINT32)altSz[i] >= maxPayload) { alt = i + 1; break; }
        int pktSize = altSz[alt - 1];
        if (!WinUsb_SetCurrentAlternateSetting(m_w1, (UCHAR)alt)) { Log("usbcam: SetAlt %d failed %lu", alt, GetLastError()); m_failed = true; return 1; }
        const int slotBytes = PK * pktSize;
        BYTE* buf = (BYTE*)VirtualAlloc(NULL, (SIZE_T)SLOTS * slotBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        PVOID bh = NULL;
        if (!m_reg(m_w1, 0x83, buf, SLOTS * slotBytes, &bh)) { Log("usbcam: RegisterIsochBuffer failed %lu", GetLastError()); m_failed = true; return 1; }
        IsoPkt (*iso)[PK] = (IsoPkt(*)[PK])calloc(SLOTS, sizeof(IsoPkt) * PK); OVERLAPPED ov[SLOTS];   // per camera: two cameras used to share one static array
        for (int s = 0; s < SLOTS; s++) { memset(&ov[s], 0, sizeof(OVERLAPPED)); ov[s].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL); }
        auto submit = [&](int s, bool cont) {
            ov[s].Internal = ov[s].InternalHigh = 0; ov[s].Offset = ov[s].OffsetHigh = 0; ResetEvent(ov[s].hEvent);
            if (!m_read(bh, s * slotBytes, slotBytes, cont, PK, iso[s], &ov[s]) && GetLastError() != ERROR_IO_PENDING) Log("usbcam: ReadIsoch slot %d failed %lu", s, GetLastError());
        };
        for (int s = 0; s < SLOTS; s++) submit(s, s != 0);
        m_autoApplied = -1; m_zoomApplied = -1; m_lastPoll = 0;   // 0 = re-read the registry before the very first apply
        ApplyControls();
        Log("usbcam: streaming alt=%d pkt=%d", alt, pktSize);
        m_running = true;
        BYTE* frame = (BYTE*)malloc(4 << 20); int fl = 0, fid = -1; bool has = false;
        int cur = 0; unsigned long long errs = 0; bool dmg = false;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        for (;;) {
            HANDLE hs[2] = { ov[cur].hEvent, m_stop };
            DWORD wr = WaitForMultipleObjects(2, hs, FALSE, 3000);
            if (wr == WAIT_OBJECT_0 + 1) break;
            if (wr == WAIT_TIMEOUT) { Log("usbcam: no data for 3 s"); continue; }
            DWORD x = 0;
            if (!WinUsb_GetOverlappedResult(m_w1, &ov[cur], &x, FALSE)) { if (++errs <= 3) Log("usbcam: overlapped err %lu slot %d", GetLastError(), cur); if (errs > 200) break; }
            else for (int i = 0; i < PK; i++) {
                ULONG len = iso[cur][i].Length, off = iso[cur][i].Offset;
                if (iso[cur][i].Status != 0) { if (has) dmg = true; if (m_pktErr++ < 5) Log("usbcam: packet status 0x%08lX", iso[cur][i].Status); continue; }
                if (len < 2 || (int)len > pktSize) continue;
                const BYTE* p = buf + (size_t)cur * slotBytes + off;
                int hl = p[0], flags = p[1];
                if (hl < 2 || hl > (int)len) continue;
                int payload = (int)len - hl; if (payload == 0) continue;
                int f = flags & 1;
                if (fid != -1 && f != fid && has) { OnFrame(frame, fl, dmg); fl = 0; has = false; dmg = false; }
                fid = f; has = true;
                if (flags & 0x40) { dmg = true; continue; }   // error bit: the picture is damaged
                if (fl + payload <= (4 << 20)) { memcpy(frame + fl, p + hl, payload); fl += payload; } else { fl = 0; has = false; }
            }
            submit(cur, true); cur = (cur + 1) % SLOTS;
            ApplyControls();
        }
        RoiAuto(false);
        WinUsb_AbortPipe(m_w1, 0x83);
        WinUsb_SetCurrentAlternateSetting(m_w1, 0);
        for (int s = 0; s < SLOTS; s++) CloseHandle(ov[s].hEvent);
        m_unreg(bh); VirtualFree(buf, 0, MEM_RELEASE); free(frame); free(iso);
        m_running = false;
        Log("usbcam: stopped, %llu frames assembled, %llu decoded, %llu dropped as damaged, %llu bad packets", m_frames, m_decoded, m_lost, m_pktErr);
        return 0;
    }
public:
    UsbCam(const WCHAR* link, int roiOn, int frm) : m_roiOn(roiOn), m_frm(frm) {
        wcsncpy_s(m_link, link, _TRUNCATE); InitializeCriticalSection(&m_cs); m_st = StateFor(link);
        m_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    ~UsbCam() { Teardown(); free(m_nv12); CloseHandle(m_stop); for (int i = 0; i < 16; i++) if (m_subs[i]) CloseHandle(m_subs[i]); DeleteCriticalSection(&m_cs); }
    // every client (Frame Server session) gets its own auto-reset event, all signalled for each decoded picture
    HANDLE Subscribe() {
        HANDLE e = CreateEventW(NULL, FALSE, FALSE, NULL); AutoLock l(m_cs);
        for (int i = 0; i < 16; i++) if (!m_subs[i]) { m_subs[i] = e; return e; }
        CloseHandle(e); return NULL;
    }
    void Unsubscribe(HANDLE e) {
        { AutoLock l(m_cs); for (int i = 0; i < 16; i++) if (m_subs[i] == e) m_subs[i] = NULL; }
        CloseHandle(e);
    }
    bool Failed() const { return m_failed; }
    bool Running() const { return m_running; }
    // several clients share one running stream: the first Start opens the USB device, the last Stop closes it
    bool Start() {
        AcquireSRWLockExclusive(&m_life);
        bool ok = StartLocked(); if (ok) m_users++;
        ReleaseSRWLockExclusive(&m_life); return ok;
    }
    void Stop() {
        AcquireSRWLockExclusive(&m_life);
        if (m_users > 0) m_users--;
        if (m_users == 0) Teardown();
        ReleaseSRWLockExclusive(&m_life);
    }
    bool StartLocked() {
        if (m_thread) return true;
        HMODULE wu = GetModuleHandleW(L"winusb.dll"); if (!wu) wu = LoadLibraryW(L"winusb.dll");
        m_reg = (PFN_RegIso)GetProcAddress(wu, "WinUsb_RegisterIsochBuffer");
        m_read = (PFN_ReadIso)GetProcAddress(wu, "WinUsb_ReadIsochPipeAsap");
        m_unreg = (PFN_UnregIso)GetProcAddress(wu, "WinUsb_UnregisterIsochBuffer");
        if (!m_reg || !m_read || !m_unreg) { Log("usbcam: isoch API missing"); m_failed = true; return false; }
        if (!m_dctx && !LoadDecoder()) { m_failed = true; return false; }
        m_file = CreateFileW(m_link, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (m_file == INVALID_HANDLE_VALUE) { Log("usbcam: CreateFile failed %lu", GetLastError()); m_failed = true; return false; }
        if (!WinUsb_Initialize(m_file, &m_w)) { Log("usbcam: WinUsb_Initialize failed %lu", GetLastError()); m_failed = true; return false; }
        if (!WinUsb_GetAssociatedInterface(m_w, 0, &m_w1)) { Log("usbcam: no associated (streaming) interface, err %lu - device not in the HEVC configuration?", GetLastError()); m_failed = true; return false; }
        ResetEvent(m_stop); m_failed = false;
        m_thread = CreateThread(NULL, 0, Thunk, this, 0, NULL);
        return m_thread != NULL;
    }
    void Teardown() {
        if (m_thread) { SetEvent(m_stop); WaitForSingleObject(m_thread, 10000); CloseHandle(m_thread); m_thread = NULL; }
        if (m_w1) { WinUsb_Free(m_w1); m_w1 = NULL; }
        if (m_w) { WinUsb_Free(m_w); m_w = NULL; }
        if (m_file != INVALID_HANDLE_VALUE) { CloseHandle(m_file); m_file = INVALID_HANDLE_VALUE; }
        if (m_dctx) { m_destroy(m_dctx); m_dctx = nullptr; }
    }
    // copy the newest decoded picture into an NV12 2D buffer; false if none / size mismatch
    bool Fetch(IMFMediaBuffer* buf, UINT32 w, UINT32 h) {
        AutoLock l(m_cs);
        if (!m_nv12 || (UINT32)m_fw != w || (UINT32)m_fh != h) return false;
        IMF2DBuffer* b2 = nullptr;
        if (FAILED(buf->QueryInterface(__uuidof(IMF2DBuffer), (void**)&b2))) return false;
        BYTE* scan0 = nullptr; LONG pitch = 0;
        bool ok = SUCCEEDED(b2->Lock2D(&scan0, &pitch));
        if (ok) {
            for (UINT32 y = 0; y < h; y++) memcpy(scan0 + (LONG_PTR)pitch * y, m_nv12 + (size_t)w * y, w);
            for (UINT32 y = 0; y < h / 2; y++) memcpy(scan0 + (LONG_PTR)pitch * (h + y), m_nv12 + (size_t)w * h + (size_t)w * y, w);
            b2->Unlock2D();
            DWORD len = 0; if (SUCCEEDED(b2->GetContiguousLength(&len))) buf->SetCurrentLength(len);
        }
        b2->Release();
        return ok;
    }
};

// one UsbCam per physical camera, shared by every Source instance the Frame Server creates for it
struct CamEnt { WCHAR link[600]; UsbCam* cam; int refs; };
static CamEnt g_cams[16]; static SRWLOCK g_camsLock = SRWLOCK_INIT;
static UsbCam* CamAcquire(const WCHAR* link) {
    AcquireSRWLockExclusive(&g_camsLock); UsbCam* r = nullptr; int freeIdx = -1;
    for (int i = 0; i < 16 && !r; i++) {
        if (g_cams[i].cam && _wcsicmp(g_cams[i].link, link) == 0) { g_cams[i].refs++; r = g_cams[i].cam; }
        else if (!g_cams[i].cam && freeIdx < 0) freeIdx = i;
    }
    if (!r && freeIdx >= 0) {
        r = new (std::nothrow) UsbCam(link, g_cfg.cs, g_cfg.frm);
        if (r) { wcsncpy_s(g_cams[freeIdx].link, link, _TRUNCATE); g_cams[freeIdx].cam = r; g_cams[freeIdx].refs = 1; }
    }
    ReleaseSRWLockExclusive(&g_camsLock); return r;
}
static void CamRelease(UsbCam* c) {
    UsbCam* del = nullptr;
    AcquireSRWLockExclusive(&g_camsLock);
    for (int i = 0; i < 16; i++) if (g_cams[i].cam == c && --g_cams[i].refs == 0) { del = c; g_cams[i].cam = nullptr; }
    ReleaseSRWLockExclusive(&g_camsLock);
    delete del;
}

// ---------------------------------------------------------------- source
class Source final : public IMFMediaSourceEx, public IMFGetService, public IKsControl, public IMFSampleAllocatorControl {
    long m_ref = 1;
    CRITICAL_SECTION m_cs;
    IMFMediaEventQueue* m_q = nullptr;
    IMFAttributes* m_attrs = nullptr;
    IMFPresentationDescriptor* m_pd = nullptr;
    Stream* m_stream = nullptr;
    bool m_shutdown = false, m_selected = false;
    HANDLE m_thread = NULL, m_stopEvt = NULL;
    WCHAR m_link[600];
    UsbCam* m_cam = nullptr; bool m_camHeld = false; HANDLE m_frameEvt = NULL;

    IMFMediaEventQueue* QueueRef() { AutoLock l(m_cs); if (m_shutdown || !m_q) return nullptr; m_q->AddRef(); return m_q; }

    static DWORD WINAPI ThreadThunk(void* p) { return static_cast<Source*>(p)->Run(); }
    DWORD Run() {
        Log("worker started");
        LARGE_INTEGER f, t0; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        ULONGLONG n = 0, sent = 0;
        for (;;) {
            n++;
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            LONGLONG due = t0.QuadPart + (LONGLONG)(n * (ULONGLONG)f.QuadPart / 30);
            LONGLONG waitMs = (due - now.QuadPart) * 1000 / f.QuadPart;
            if (waitMs < -500) { t0 = now; n = 0; waitMs = 0; }
            if (waitMs < 0) waitMs = 0;
            bool real = m_cam && m_camHeld && m_frameEvt && m_cam->Running();
            if (real) {   // wait for a decoded picture instead of the 30 fps timer
                HANDLE hs[2] = { m_frameEvt, m_stopEvt };
                DWORD wr = WaitForMultipleObjects(2, hs, FALSE, 500);
                if (wr == WAIT_OBJECT_0 + 1) break;
                if (wr == WAIT_TIMEOUT) continue;
            } else if (WaitForSingleObject(m_stopEvt, (DWORD)waitMs) == WAIT_OBJECT_0) break;
            else if (m_cam && m_cam->Failed() == false && !real) continue;   // still starting: send nothing
            IUnknown* tok = nullptr; UINT32 w = 0, h = 0; IMFSample* s = nullptr;
            if (!m_stream->TakeRequest(&tok, &w, &h, &s)) continue;
            IMFMediaBuffer* buf = nullptr;
            HRESULT hr = s->GetBufferByIndex(0, &buf);
            if (SUCCEEDED(hr)) hr = real ? (m_cam->Fetch(buf, w, h) ? S_OK : E_FAIL) : FillBuffer(buf, w, h, (UINT32)sent);
            SafeRelease(buf);
            if (SUCCEEDED(hr)) {
                s->SetSampleTime(MFGetSystemTime()); s->SetSampleDuration(333333);
                m_stream->Deliver(s, tok); sent++;
                if (sent == 1 || sent % 150 == 0) Log("delivered frame %llu (%ux%u)", sent, w, h);
            } else Log("frame fill failed %08lX", hr);
            s->Release();
            if (tok) tok->Release();
        }
        Log("worker stopped after %llu frames", sent);
        return 0;
    }

    // Can the camera service reach the USB device at all? (LocalService, session 0)
    void ProbeUsb() {
        if (!m_link[0]) { Log("probe: no symbolic link"); return; }
        HANDLE h = CreateFileW(m_link, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (h == INVALID_HANDLE_VALUE) { Log("probe: CreateFile failed %lu", GetLastError()); return; }
        WINUSB_INTERFACE_HANDLE w = NULL;
        if (!WinUsb_Initialize(h, &w)) { Log("probe: WinUsb_Initialize failed %lu", GetLastError()); CloseHandle(h); return; }
        BYTE roi[10] = {}; ULONG got = 0;
        WINUSB_SETUP_PACKET sp = { 0xA1, 0x81, 0x1400, 0x0100, 10 };
        BOOL ok = WinUsb_ControlTransfer(w, sp, roi, 10, &got, NULL);
        Log("probe: ROI GET_CUR ok=%d err=%lu got=%lu data=%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x", ok, ok ? 0 : GetLastError(), got,
            roi[0], roi[1], roi[2], roi[3], roi[4], roi[5], roi[6], roi[7], roi[8], roi[9]);
        WinUsb_Free(w); CloseHandle(h);
    }

    void ShutdownInternal() {
        HANDLE th = NULL;
        {
            AutoLock l(m_cs);
            if (m_shutdown) return;
            m_shutdown = true; th = m_thread; m_thread = NULL;
            if (m_stopEvt) SetEvent(m_stopEvt);
        }
        if (th) { WaitForSingleObject(th, INFINITE); CloseHandle(th); }
        if (m_cam) {
            if (m_camHeld) { m_cam->Stop(); m_camHeld = false; }
            if (m_frameEvt) { m_cam->Unsubscribe(m_frameEvt); m_frameEvt = NULL; }
            CamRelease(m_cam); m_cam = nullptr;
        }
        AutoLock l(m_cs);
        if (m_stream) m_stream->Shutdown();
        if (m_q) m_q->Shutdown();
    }
public:
    Source() { InitializeCriticalSection(&m_cs); m_link[0] = 0; }
    ~Source() {
        ShutdownInternal();
        SafeRelease(m_stream); SafeRelease(m_q); SafeRelease(m_pd); SafeRelease(m_attrs);
        if (m_stopEvt) CloseHandle(m_stopEvt);
        DeleteCriticalSection(&m_cs);
        Log("Source destroyed");
    }

    HRESULT Init(IMFAttributes* act) {
        LoadCfg();
        HRESULT hr = MFCreateAttributes(&m_attrs, 10);
        if (FAILED(hr)) return hr;
        if (act) {
            UINT32 n = 0;
            if (FAILED(act->GetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, m_link, ARRAYSIZE(m_link), &n))) m_link[0] = 0;
            if (g_cfg.copyact) act->CopyAllItems(m_attrs);
        }
        if (g_cfg.srctype) m_attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (g_cfg.profiles) {   // Frame Server wants at least the Legacy camera profile
            IMFSensorProfileCollection* coll = nullptr; IMFSensorProfile* prof = nullptr;
            hr = MFCreateSensorProfileCollection(&coll);
            if (SUCCEEDED(hr)) hr = MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, NULL, &prof);
            if (SUCCEEDED(hr)) hr = prof->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
            if (SUCCEEDED(hr)) hr = coll->AddProfile(prof);
            SafeRelease(prof);
            if (SUCCEEDED(hr) && g_cfg.profiles >= 2) {
                hr = MFCreateSensorProfile(KSCAMERAPROFILE_HighFrameRate, 0, NULL, &prof);
                if (SUCCEEDED(hr)) hr = prof->AddProfileFilter(0, L"((RES==;FRT>=60,1;SUT==))");
                if (SUCCEEDED(hr)) hr = coll->AddProfile(prof);
                SafeRelease(prof);
            }
            if (SUCCEEDED(hr)) hr = m_attrs->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, coll);
            SafeRelease(coll);
            if (FAILED(hr)) { Log("sensor profile collection failed %08lX", hr); return hr; }
        }
        hr = MFCreateEventQueue(&m_q);
        if (FAILED(hr)) return hr;

        IMFMediaType* types[3] = {}; DWORD nTypes = 0;
        IMFStreamDescriptor* sd = nullptr; IMFMediaTypeHandler* h = nullptr;
        if (g_cfg.res == 2) { hr = MakeType(1920, 1080, &types[0]); nTypes = 1; }
        else if (g_cfg.res == 3) { hr = MakeType(2704, 1520, &types[0]); nTypes = 1; }   // test: device frame 1 (full sensor)
        else if (g_cfg.res == 4) { hr = MakeType(1760, 1328, &types[0]); nTypes = 1; }   // test: device frame 3 (4:3)
        else if (g_cfg.res == 5) { hr = MakeType(1552, 1552, &types[0]); nTypes = 1; }   // test: device frame 4 (square)        else if (g_cfg.res == 1) { hr = MakeType(640, 480, &types[0]); nTypes = 1; }
        else { hr = MakeType(1920, 1080, &types[0]); if (SUCCEEDED(hr)) hr = MakeType(1280, 720, &types[1]); nTypes = 2; }
        if (SUCCEEDED(hr) && g_cfg.rgb) { UINT32 rw = g_cfg.res == 1 ? 640 : 1920, rh = g_cfg.res == 1 ? 480 : 1080; hr = MakeType(rw, rh, &types[nTypes], true); if (SUCCEEDED(hr)) nTypes++; }
        if (SUCCEEDED(hr)) hr = MFCreateStreamDescriptor(0, nTypes, types, &sd);
        if (SUCCEEDED(hr)) hr = sd->GetMediaTypeHandler(&h);
        if (SUCCEEDED(hr)) hr = h->SetCurrentMediaType(types[0]);
        if (SUCCEEDED(hr)) hr = SetStreamAttrs(sd);
        if (SUCCEEDED(hr)) {
            m_stream = new (std::nothrow) Stream();
            hr = m_stream ? m_stream->Init(static_cast<IMFMediaSourceEx*>(this), sd) : E_OUTOFMEMORY;
        }
        if (SUCCEEDED(hr)) hr = MFCreatePresentationDescriptor(1, &sd, &m_pd);
        if (SUCCEEDED(hr) && g_cfg.select) m_pd->SelectStream(0);
        SafeRelease(h); SafeRelease(sd); SafeRelease(types[0]); SafeRelease(types[1]); SafeRelease(types[2]);
        Log("Source::Init hr=%08lX link=\"%ls\"", hr, m_link);
        if (SUCCEEDED(hr) && g_cfg.probe) ProbeUsb();
        return hr;
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFMediaEventGenerator) || r == __uuidof(IMFMediaSource) || r == __uuidof(IMFMediaSourceEx)) *p = static_cast<IMFMediaSourceEx*>(this);
        else if (r == __uuidof(IMFGetService)) *p = static_cast<IMFGetService*>(this);
        else if (r == __uuidof(IKsControl)) *p = static_cast<IKsControl*>(this);
        else if (r == __uuidof(IMFSampleAllocatorControl) && g_cfg.alloc) *p = static_cast<IMFSampleAllocatorControl*>(this);
        else { *p = nullptr; Log("Source::QI unsupported %s", GuidText(r).s); return E_NOINTERFACE; }
        AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { long c = InterlockedDecrement(&m_ref); if (!c) delete this; return c; }

    // IMFMediaEventGenerator
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent** e) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->GetEvent(f, e); q->Release(); return hr; }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* st) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->BeginGetEvent(cb, st); q->Release(); return hr; }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->EndGetEvent(r, e); q->Release(); return hr; }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT s, const PROPVARIANT* v) override { IMFMediaEventQueue* q = QueueRef(); if (!q) return MF_E_SHUTDOWN; HRESULT hr = q->QueueEventParamVar(t, g, s, v); q->Release(); return hr; }

    // IMFMediaSource
    STDMETHODIMP GetCharacteristics(DWORD* c) override { if (!c) return E_POINTER; AutoLock l(m_cs); if (m_shutdown) return MF_E_SHUTDOWN; Log("GetCharacteristics"); *c = MFMEDIASOURCE_IS_LIVE; return S_OK; }
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** pp) override {
        if (!pp) return E_POINTER; AutoLock l(m_cs); if (m_shutdown) return MF_E_SHUTDOWN;
        HRESULT hr = m_pd->Clone(pp); Log("CreatePresentationDescriptor -> %08lX", hr);
        if (SUCCEEDED(hr) && g_cfg.wrap) { IMFPresentationDescriptor* w = new (std::nothrow) PdLog("pd", *pp); if (w) { (*pp)->Release(); *pp = w; } }
        return hr;
    }
    STDMETHODIMP Start(IMFPresentationDescriptor* pd, const GUID* tf, const PROPVARIANT* pos) override {
        if (!pd || !pos) return E_INVALIDARG;
        if (tf && *tf != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        AutoLock l(m_cs);
        if (m_shutdown) return MF_E_SHUTDOWN;
        BOOL sel = FALSE; IMFStreamDescriptor* sd = nullptr;
        HRESULT hr = pd->GetStreamDescriptorByIndex(0, &sel, &sd);
        if (FAILED(hr)) { Log("Start: no stream descriptor %08lX", hr); return hr; }
        PROPVARIANT st; PropVariantInit(&st); st.vt = VT_I8; st.hVal.QuadPart = MFGetSystemTime();
        Log("Start: selected=%d", sel);
        if (sel) {
            IMFMediaTypeHandler* h = nullptr; IMFMediaType* mt = nullptr; IMFMediaTypeHandler* mine = nullptr;
            if (SUCCEEDED(sd->GetMediaTypeHandler(&h)) && SUCCEEDED(h->GetCurrentMediaType(&mt)) && SUCCEEDED(m_stream->Descriptor()->GetMediaTypeHandler(&mine))) mine->SetCurrentMediaType(mt);
            SafeRelease(mine); SafeRelease(mt); SafeRelease(h);
            m_pd->SelectStream(0);
            if (g_cfg.real && m_link[0]) {
                if (!m_cam) m_cam = CamAcquire(m_link);
                if (m_cam && !m_camHeld) {
                    if (!m_frameEvt) m_frameEvt = m_cam->Subscribe();
                    if (m_cam->Start()) { m_camHeld = true; Log("Start: joined the shared camera stream"); }
                    else Log("Start: real capture unavailable, falling back to the test pattern");
                }
            }
            m_stream->SetStreamState(MF_STREAM_STATE_RUNNING);
            m_stream->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, &st);
            m_q->QueueEventParamUnk(m_selected ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK, static_cast<IMFMediaStream2*>(m_stream));
            m_q->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &st);
            m_selected = true;
        } else {
            m_pd->DeselectStream(0);
            m_stream->SetStreamState(MF_STREAM_STATE_STOPPED);
            m_q->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &st);
            m_selected = false;
        }
        sd->Release();
        if (!m_thread) {
            if (!m_stopEvt) m_stopEvt = CreateEventW(NULL, TRUE, FALSE, NULL);
            m_thread = CreateThread(NULL, 0, ThreadThunk, this, 0, NULL);
        }
        return S_OK;
    }
    STDMETHODIMP Stop() override {
        AutoLock l(m_cs);
        if (m_shutdown) return MF_E_SHUTDOWN;
        Log("Stop");
        if (m_cam && m_camHeld) { m_cam->Stop(); m_camHeld = false; }
        PROPVARIANT st; PropVariantInit(&st); st.vt = VT_I8; st.hVal.QuadPart = MFGetSystemTime();
        m_stream->SetStreamState(MF_STREAM_STATE_STOPPED);
        m_stream->QueueEvent(MEStreamStopped, GUID_NULL, S_OK, &st);
        m_pd->DeselectStream(0); m_selected = false;
        m_q->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &st);
        return S_OK;
    }
    STDMETHODIMP Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
    STDMETHODIMP Shutdown() override { Log("Shutdown"); ShutdownInternal(); return S_OK; }

    // IMFMediaSourceEx
    STDMETHODIMP GetSourceAttributes(IMFAttributes** pp) override {
        if (!pp) return E_POINTER; AutoLock l(m_cs); if (m_shutdown) return MF_E_SHUTDOWN;
        Log("GetSourceAttributes");
        IMFAttributes* a = m_attrs; a->AddRef();
        if (g_cfg.srccopy) {
            IMFAttributes* c = nullptr;
            if (SUCCEEDED(MFCreateAttributes(&c, 10)) && SUCCEEDED(m_attrs->CopyAllItems(c))) { a->Release(); a = c; } else SafeRelease(c);
        }
        if (g_cfg.logattrs) { IMFAttributes* w = new (std::nothrow) AttrLog("src", a); if (w) { a->Release(); a = w; } }
        *pp = a; return S_OK;
    }
    STDMETHODIMP GetStreamAttributes(DWORD id, IMFAttributes** pp) override {
        if (!pp) return E_POINTER; AutoLock l(m_cs); if (m_shutdown) return MF_E_SHUTDOWN;
        Log("GetStreamAttributes id=%lu", id);
        if (id != 0) return MF_E_NOT_FOUND;
        IMFAttributes* a = m_stream->Attrs(); a->AddRef();
        if (g_cfg.logattrs) { IMFAttributes* w = new (std::nothrow) AttrLog("strm", a); if (w) { a->Release(); a = w; } }
        *pp = a; return S_OK;
    }
    STDMETHODIMP SetD3DManager(IUnknown* m) override { Log("SetD3DManager %p", m); return g_cfg.d3d ? E_NOTIMPL : S_OK; }

    // IMFGetService
    STDMETHODIMP GetService(REFGUID svc, REFIID riid, LPVOID* ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        Log("GetService svc=%s riid=%s", GuidText(svc).s, GuidText(riid).s);
        return MF_E_UNSUPPORTED_SERVICE;
    }

    // IKsControl
    STDMETHODIMP KsProperty(PKSPROPERTY p, ULONG plen, LPVOID data, ULONG dlen, ULONG* ret) override {
        if (ret) *ret = 0;
        if (!p || plen < sizeof(KSPROPERTY)) return E_INVALIDARG;
        Log("KsProperty set=%s id=%lu flags=%lX plen=%lu dlen=%lu", GuidText(p->Set).s, p->Id, p->Flags, plen, dlen);
        const ULONG op = p->Flags & (KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT);
        // ---- which property sets do we support? (the Settings page asks this first)
        if (p->Flags & KSPROPERTY_TYPE_SETSUPPORT) {
            const GUID sets[2] = { PROPSETID_VIDCAP_CAMERACONTROL, KSPROPERTYSETID_ExtendedCameraControl };
            if (dlen < sizeof(sets)) { if (ret) *ret = sizeof(sets); return HRESULT_FROM_WIN32(ERROR_MORE_DATA); }
            memcpy(data, sets, sizeof(sets)); if (ret) *ret = sizeof(sets); return S_OK;
        }
        // ---- zoom (classic camera control, UVC CT zoom 100..600, default 160)
        if (IsEqualGUID(p->Set, PROPSETID_VIDCAP_CAMERACONTROL) && p->Id == KSPROPERTY_CAMERACONTROL_ZOOM) {
            if (op == KSPROPERTY_TYPE_BASICSUPPORT) {
                struct Desc { KSPROPERTY_DESCRIPTION d; KSPROPERTY_MEMBERSHEADER h; KSPROPERTY_STEPPING_LONG s; } r = {};
                if (dlen >= sizeof(ULONG) && dlen < sizeof(Desc)) { *(ULONG*)data = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT; if (ret) *ret = sizeof(ULONG); return S_OK; }
                if (dlen < sizeof(Desc)) { if (ret) *ret = sizeof(Desc); return HRESULT_FROM_WIN32(ERROR_MORE_DATA); }
                r.d.AccessFlags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
                r.d.DescriptionSize = sizeof(Desc);
                r.d.PropTypeSet.Set = KSPROPTYPESETID_General; r.d.PropTypeSet.Id = VT_I4; r.d.PropTypeSet.Flags = 0;
                r.d.MembersListCount = 1;
                r.h.MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES; r.h.MembersSize = sizeof(KSPROPERTY_STEPPING_LONG); r.h.MembersCount = 1; r.h.Flags = KSPROPERTY_MEMBER_FLAG_DEFAULT;
                r.s.SteppingDelta = 1; r.s.Bounds.SignedMinimum = 100; r.s.Bounds.SignedMaximum = 600;
                memcpy(data, &r, sizeof(Desc)); if (ret) *ret = sizeof(Desc); return S_OK;
            }
            if (dlen < sizeof(KSPROPERTY_CAMERACONTROL_S)) { if (ret) *ret = sizeof(KSPROPERTY_CAMERACONTROL_S); return HRESULT_FROM_WIN32(ERROR_MORE_DATA); }
            KSPROPERTY_CAMERACONTROL_S* c = (KSPROPERTY_CAMERACONTROL_S*)data;
            if (op == KSPROPERTY_TYPE_GET) {
                LONG z = StateFor(m_link)->zoom; c->Value = z; c->Flags = KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL; c->Capabilities = KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL;
                if (ret) *ret = sizeof(KSPROPERTY_CAMERACONTROL_S); return S_OK;
            }
            if (op == KSPROPERTY_TYPE_SET) {
                LONG z = c->Value; if (z < 100) z = 100; if (z > 600) z = 600;
                { CamState* st = StateFor(m_link); InterlockedExchange(&st->zoom, z); StateSave(st, L"Zoom", (DWORD)z); } Log("zoom set %ld", z);
                if (ret) *ret = sizeof(KSPROPERTY_CAMERACONTROL_S); return S_OK;
            }
        }
        // ---- zoom, extended camera control form (this is what the Settings page reads first): header + VIDEOPROCSETTING
        if (IsEqualGUID(p->Set, KSPROPERTYSETID_ExtendedCameraControl) && p->Id == KSPROPERTY_CAMERACONTROL_EXTENDED_ZOOM) {
            struct ZoomExt { KSCAMERA_EXTENDEDPROP_HEADER h; KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING v; };
            const ULONG need = sizeof(ZoomExt);
            if (op == KSPROPERTY_TYPE_BASICSUPPORT || op == KSPROPERTY_TYPE_GET) {
                if (dlen < need) { if (ret) *ret = need; return HRESULT_FROM_WIN32(ERROR_MORE_DATA); }
                memset(data, 0, need);
                ZoomExt* z = (ZoomExt*)data;
                z->h.Version = 1; z->h.PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE; z->h.Size = need; z->h.Result = 0;
                z->h.Flags = KSCAMERA_EXTENDEDPROP_ZOOM_DIRECT; z->h.Capability = KSCAMERA_EXTENDEDPROP_ZOOM_DIRECT;
                z->v.Mode = (ULONG)KSCAMERA_EXTENDEDPROP_ZOOM_DIRECT; z->v.Min = 100; z->v.Max = 600; z->v.Step = 1; z->v.VideoProc.Value.l = StateFor(m_link)->zoom;
                if (ret) *ret = need; return S_OK;
            }
            if (op == KSPROPERTY_TYPE_SET) {
                if (dlen < need) return E_INVALIDARG;
                ZoomExt* z = (ZoomExt*)data;
                LONG v = z->v.VideoProc.Value.l; if (v < 100) v = 100; if (v > 600) v = 600;
                { CamState* st = StateFor(m_link); InterlockedExchange(&st->zoom, v); StateSave(st, L"Zoom", (DWORD)v); } Log("zoom(ext) set %ld", v);
                if (ret) *ret = need; return S_OK;
            }
        }
        // ---- digital window capabilities (Settings checks these before it shows the auto-framing toggle)
        if (IsEqualGUID(p->Set, KSPROPERTYSETID_ExtendedCameraControl) && p->Id == KSPROPERTY_CAMERACONTROL_EXTENDED_DIGITALWINDOW_CONFIGCAPS &&
            (op == KSPROPERTY_TYPE_GET || op == KSPROPERTY_TYPE_BASICSUPPORT)) {
            struct Caps { KSCAMERA_EXTENDEDPROP_HEADER h; KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_CONFIGCAPSHEADER ch; KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_CONFIGCAPS c; };
            const ULONG need = sizeof(Caps);
            if (dlen < need) { if (ret) *ret = need; return HRESULT_FROM_WIN32(ERROR_MORE_DATA); }
            memset(data, 0, need);
            Caps* k = (Caps*)data;
            k->h.Version = 1; k->h.PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE; k->h.Size = need; k->h.Result = 0;
            k->h.Flags = 0; k->h.Capability = 0;
            k->ch.Size = sizeof(k->ch) + sizeof(k->c); k->ch.Count = 1;
            k->c.ResolutionX = 1920; k->c.ResolutionY = 1080;
            k->c.NonUpscalingWindowSize = 1 << 24; k->c.MinWindowSize = (1 << 24) / 6; k->c.MaxWindowSize = 1 << 24;
            Log("digitalwindow configcaps answered");
            if (ret) *ret = need; return S_OK;
        }
        // ---- auto framing: extended camera control "digital window", flag AUTOFACEFRAMING = the display's Center Stage
        if (IsEqualGUID(p->Set, KSPROPERTYSETID_ExtendedCameraControl) && p->Id == KSPROPERTY_CAMERACONTROL_EXTENDED_DIGITALWINDOW) {
            const ULONG need = sizeof(KSCAMERA_EXTENDEDPROP_HEADER) + sizeof(KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_SETTING);
            if (op == KSPROPERTY_TYPE_BASICSUPPORT || op == KSPROPERTY_TYPE_GET) {
                if (dlen < need) { if (ret) *ret = need; return HRESULT_FROM_WIN32(ERROR_MORE_DATA); }
                memset(data, 0, need);
                KSCAMERA_EXTENDEDPROP_HEADER* h = (KSCAMERA_EXTENDEDPROP_HEADER*)data;
                h->Version = 1; h->PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE; h->Size = need; h->Result = 0;
                h->Flags = StateFor(m_link)->autoV ? KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_AUTOFACEFRAMING : KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_MANUAL;
                h->Capability = KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_AUTOFACEFRAMING | KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_MANUAL;
                if (ret) *ret = need; return S_OK;
            }
            if (op == KSPROPERTY_TYPE_SET) {
                if (dlen < sizeof(KSCAMERA_EXTENDEDPROP_HEADER)) return E_INVALIDARG;
                KSCAMERA_EXTENDEDPROP_HEADER* h = (KSCAMERA_EXTENDEDPROP_HEADER*)data;
                { CamState* st = StateFor(m_link); LONG nv = (h->Flags & KSCAMERA_EXTENDEDPROP_DIGITALWINDOW_AUTOFACEFRAMING) ? 1 : 0; InterlockedExchange(&st->autoV, nv); StateSave(st, L"AutoFraming", (DWORD)nv); Log("auto framing set %ld (%ls)", nv, st->id); }
                if (ret) *ret = dlen; return S_OK;
            }
        }
        return KsResult(g_cfg.ksprop);
    }
    STDMETHODIMP KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG* ret) override { if (ret) *ret = 0; return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    STDMETHODIMP KsEvent(PKSEVENT e, ULONG elen, LPVOID, ULONG, ULONG* ret) override {
        if (ret) *ret = 0;
        if (e && elen >= sizeof(KSEVENT)) Log("KsEvent set=%s id=%lu flags=%lX -> %08lX", GuidText(e->Set).s, e->Id, e->Flags, KsResult(g_cfg.ksevent));
        return KsResult(g_cfg.ksevent);
    }

    // IMFSampleAllocatorControl
    STDMETHODIMP SetDefaultAllocator(DWORD id, IUnknown* a) override {
        Log("SetDefaultAllocator id=%lu %p", id, a);
        if (id != 0) return MF_E_NOT_FOUND;
        AutoLock l(m_cs); if (m_shutdown) return MF_E_SHUTDOWN;
        return m_stream->SetAllocator(a);
    }
    STDMETHODIMP GetAllocatorUsage(DWORD outId, DWORD* inId, MFSampleAllocatorUsage* usage) override {
        if (!inId || !usage) return E_POINTER;
        Log("GetAllocatorUsage id=%lu", outId);
        if (outId != 0) return MF_E_NOT_FOUND;
        *inId = outId; *usage = MFSampleAllocatorUsage_UsesProvidedAllocator;
        return S_OK;
    }
};

// ---------------------------------------------------------------- activation object (receives the device symbolic link)
class Activate final : public IMFActivate {
    long m_ref = 1;
    CRITICAL_SECTION m_cs;
    IMFAttributes* m_a = nullptr;
    Source* m_src = nullptr;
public:
    Activate() { InitializeCriticalSection(&m_cs); }
    ~Activate() { SafeRelease(m_src); SafeRelease(m_a); DeleteCriticalSection(&m_cs); }
    HRESULT Init() { return MFCreateAttributes(&m_a, 8); }

    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IMFAttributes) || r == __uuidof(IMFActivate)) { *p = static_cast<IMFActivate*>(this); AddRef(); return S_OK; }
        *p = nullptr; Log("Activate::QI unsupported %s", GuidText(r).s); return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { long c = InterlockedDecrement(&m_ref); if (!c) delete this; return c; }

    // IMFAttributes
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return m_a->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return m_a->GetItemType(k, t); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return m_a->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r) override { return m_a->Compare(o, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return m_a->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return m_a->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { return m_a->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { return m_a->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* n) override { return m_a->GetStringLength(k, n); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 c, UINT32* n) override { return m_a->GetString(k, v, c, n); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* n) override { return m_a->GetAllocatedString(k, v, n); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* n) override { return m_a->GetBlobSize(k, n); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* n) override { return m_a->GetBlob(k, b, c, n); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* n) override { return m_a->GetAllocatedBlob(k, b, n); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID r, LPVOID* p) override { return m_a->GetUnknown(k, r, p); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return m_a->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return m_a->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return m_a->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return m_a->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return m_a->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return m_a->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return m_a->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return m_a->SetString(k, v); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 c) override { return m_a->SetBlob(k, b, c); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* u) override { return m_a->SetUnknown(k, u); }
    STDMETHODIMP LockStore() override { return m_a->LockStore(); }
    STDMETHODIMP UnlockStore() override { return m_a->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* n) override { return m_a->GetCount(n); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return m_a->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes* d) override { return m_a->CopyAllItems(d); }

    // IMFActivate
    STDMETHODIMP ActivateObject(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        AutoLock l(m_cs);
        Log("ActivateObject riid=%s", GuidText(riid).s);
        DumpAttrs(m_a);
        if (!m_src) {
            Source* s = new (std::nothrow) Source();
            if (!s) return E_OUTOFMEMORY;
            HRESULT hr = s->Init(m_a);
            if (FAILED(hr)) { s->Release(); return hr; }
            m_src = s;
        }
        HRESULT hr = m_src->QueryInterface(riid, ppv);
        Log("ActivateObject -> %08lX", hr);
        return hr;
    }
    STDMETHODIMP ShutdownObject() override { Log("ShutdownObject"); return S_OK; }
    STDMETHODIMP DetachObject() override { Log("DetachObject"); AutoLock l(m_cs); SafeRelease(m_src); return S_OK; }
};

// ---------------------------------------------------------------- COM plumbing
class Factory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (!p) return E_POINTER;
        if (r == __uuidof(IUnknown) || r == __uuidof(IClassFactory)) { *p = static_cast<IClassFactory*>(this); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        Log("CreateInstance riid=%s", GuidText(riid).s);
        Activate* a = new (std::nothrow) Activate();
        if (!a) return E_OUTOFMEMORY;
        HRESULT hr = a->Init();
        if (SUCCEEDED(hr)) {
            hr = a->QueryInterface(riid, ppv);
            if (hr == E_NOINTERFACE) hr = a->ActivateObject(riid, ppv);   // caller asked for the source itself
        }
        a->Release();
        Log("CreateInstance -> %08lX", hr);
        return hr;
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};
static Factory g_factory;

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv)
{
    Log("DllGetClassObject clsid=%s riid=%s", GuidText(clsid).s, GuidText(riid).s);
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (clsid != CLSID_XdrCamSource) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow() { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        WCHAR exe[MAX_PATH] = L""; GetModuleFileNameW(NULL, exe, MAX_PATH);
        Log("=== xdrcamsrc loaded into %ls", exe);
    }
    return TRUE;
}

