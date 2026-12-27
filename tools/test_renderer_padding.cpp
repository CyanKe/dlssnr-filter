// test_renderer_padding.cpp -- padded-stride + rcSource synthetic P010 test.
// Does not use a decoder or PotPlayer: creates the filter by CLSID, connects a
// P010 VIDEOINFOHEADER2 type directly, feeds 4K P010 samples and checks stats.
#include <windows.h>
#include <dshow.h>
#include <amvideo.h>
#include <dvdmedia.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <vector>

static const GUID kClsid = { 0x7db5f66c, 0xb083, 0x4b89, { 0xad,0xed,0xee,0xb7,0x57,0x13,0x64,0x59 } };
static const GUID kP010 = { 0x30313050, 0x0000, 0x0010, { 0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71 } };
static const wchar_t* kHostClass = L"DlssNrRendererStreamHost";
static const wchar_t* kChildClass = L"DLSSNRD3D12RendererChild";
static int g_fail = 0;
static void Ck(HRESULT hr, const char* what) { printf("%-42s hr=0x%08X %s\n", what, (unsigned)hr, SUCCEEDED(hr) ? "OK" : "FAIL"); if (FAILED(hr)) ++g_fail; }
static LRESULT CALLBACK HostProc(HWND h, UINT m, WPARAM w, LPARAM l) { if (m == WM_DESTROY) return 0; return DefWindowProcW(h, m, w, l); }

class TestSample : public IMediaSample {
public:
    TestSample(BYTE* data, long len) : m_ref(1), m_data(data), m_len(len), m_pos(0), m_actual(len), m_ts(0), m_te(0), m_disc(false), m_sync(true), m_preroll(false) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IMediaSample) { *ppv = static_cast<IMediaSample*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    STDMETHODIMP GetPointer(BYTE** pp) override { if (!pp) return E_POINTER; *pp = m_data + m_pos; return S_OK; }
    long STDMETHODCALLTYPE GetSize() override { return m_len - m_pos; }
    long STDMETHODCALLTYPE GetActualDataLength() override { return m_actual; }
    STDMETHODIMP SetActualDataLength(long n) override { if (n < 0 || m_pos + n > m_len) return E_FAIL; m_actual = n; return S_OK; }
    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE**) override { return S_FALSE; }
    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE*) override { return S_OK; }
    STDMETHODIMP IsSyncPoint() override { return m_sync ? S_OK : S_FALSE; }
    STDMETHODIMP SetSyncPoint(BOOL b) override { m_sync = b != FALSE; return S_OK; }
    STDMETHODIMP IsPreroll() override { return m_preroll ? S_OK : S_FALSE; }
    STDMETHODIMP SetPreroll(BOOL b) override { m_preroll = b != FALSE; return S_OK; }
    STDMETHODIMP IsDiscontinuity() override { return m_disc ? S_OK : S_FALSE; }
    STDMETHODIMP SetDiscontinuity(BOOL b) override { m_disc = b != FALSE; return S_OK; }
    STDMETHODIMP GetTime(REFERENCE_TIME* s, REFERENCE_TIME* e) override { if (s) *s = m_ts; if (e) *e = m_te; return S_OK; }
    STDMETHODIMP SetTime(REFERENCE_TIME* s, REFERENCE_TIME* e) override { if (s) m_ts = *s; if (e) m_te = *e; return S_OK; }
    STDMETHODIMP GetMediaTime(LONGLONG* s, LONGLONG* e) override { if (s) *s = 0; if (e) *e = 0; return S_OK; }
    STDMETHODIMP SetMediaTime(LONGLONG*, LONGLONG*) override { return S_OK; }
    void SetPos(long p) { m_pos = p; }
    void SetPts(REFERENCE_TIME t) { m_ts = t; m_te = t + 166667; }
private:
    LONG m_ref; BYTE* m_data; long m_len; long m_pos; long m_actual;
    REFERENCE_TIME m_ts, m_te; bool m_disc, m_sync, m_preroll;
};

static bool MakeP010Type(AM_MEDIA_TYPE& mt) {
    ZeroMemory(&mt, sizeof(mt));
    mt.majortype = MEDIATYPE_Video; mt.subtype = kP010;
    mt.bFixedSizeSamples = TRUE; mt.formattype = FORMAT_VideoInfo2;
    mt.cbFormat = sizeof(VIDEOINFOHEADER2);
    mt.pbFormat = (BYTE*)CoTaskMemAlloc(mt.cbFormat);
    if (!mt.pbFormat) return false;
    ZeroMemory(mt.pbFormat, mt.cbFormat);
    const int w = 3840, h = 2160;
    auto* v = (VIDEOINFOHEADER2*)mt.pbFormat;
    v->bmiHeader.biSize = sizeof(BITMAPINFOHEADER); v->bmiHeader.biWidth = 4096; v->bmiHeader.biHeight = h;
    v->bmiHeader.biPlanes = 1; v->bmiHeader.biBitCount = 24;
    v->bmiHeader.biCompression = MAKEFOURCC('P','0','1','0');
    v->bmiHeader.biSizeImage = (DWORD)(w * 2 * (h + h / 2));
    v->AvgTimePerFrame = 166667;
    v->rcSource = RECT{0,0,w,h}; v->rcTarget = RECT{0,0,4096,h};
    mt.lSampleSize = (ULONG)(4096 * 2 * (h + h / 2));
    return true;
}
static void FillFrame(BYTE* p, size_t n, int frame) {
    const int w = 3840, h = 2160, cw = 1920, ch = 1080;
    auto* y = (uint16_t*)p;
    auto* uv = (uint16_t*)(p + (size_t)w * 2 * h);
    for (int row = 0; row < h; ++row) {
        const int bar = ((frame / 30) + (row / 540)) & 3;
        for (int x = 0; x < w; ++x) {
            int v = 64 + (x + frame * 3 + bar * 100) * 320 / (w - 1);
            if (v > 940) v = 940;
            y[(size_t)row * w + x] = (uint16_t)(v << 6);
        }
    }
    for (size_t i = 0; i < (size_t)cw * ch; ++i) uv[i] = (uint16_t)(512u << 6);
    (void)n;
}
int main(int argc, char** argv) {
    int frames = (argc > 1) ? atoi(argv[1]) : 240;
    if (frames < 1 || frames > 2000) { printf("usage: test_renderer_stream [frames]\n"); return 2; }
    _putenv_s("DLSSNR_PROBE", "1");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IBaseFilter* f = nullptr;
    HRESULT hr = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&f);
    Ck(hr, "CoCreateInstance renderer");
    if (!f) { CoUninitialize(); return 2; }
    IVideoWindow* vw = nullptr; Ck(f->QueryInterface(IID_IVideoWindow, (void**)&vw), "QI IVideoWindow");
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = HostProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);
    HWND host = CreateWindowExW(0, kHostClass, L"", WS_OVERLAPPEDWINDOW, 0, 0, 640, 360, nullptr, nullptr, wc.hInstance, nullptr);
    if (!host) { printf("CreateWindow failed err=%lu\n", GetLastError()); return 2; }
    if (vw) { Ck(vw->put_Owner((OAHWND)host), "put_Owner(hidden host)"); }
    IPin* pin = nullptr; Ck(f->FindPin(L"Input", &pin), "FindPin(Input)");
    if (!pin) return 2;
    AM_MEDIA_TYPE mt{}; if (!MakeP010Type(mt)) return 2;
    Ck(pin->ReceiveConnection(pin, &mt), "ReceiveConnection(P010 3840x2160)");
    if (vw) { vw->SetWindowPosition(0, 0, 1000, 400); HWND ch = FindWindowExW(host, nullptr, kChildClass, nullptr); RECT r{}; if (ch) GetWindowRect(ch, &r); printf("aspect test: requested 1000x400, child=%ldx%ld (expect about 711x400, centered)\n", r.right - r.left, r.bottom - r.top); }
    IMemInputPin* mip = nullptr; Ck(pin->QueryInterface(IID_IMemInputPin, (void**)&mip), "QI IMemInputPin");
    Ck(f->Pause(), "IBaseFilter::Pause");
    Ck(f->Run(0), "IBaseFilter::Run");

    const int w = 3840, h = 2160, ch = 1080;
    const size_t stride = 4096u * 2u;
    const size_t len = stride * (size_t)(h + ch);
    std::vector<BYTE> data(len);
    for (int yy = 0; yy < h; ++yy) for (int xx = 0; xx < w; ++xx) ((uint16_t*)(data.data() + (size_t)yy * stride))[xx] = (uint16_t)((64 + (xx * 300) / w) << 6);
    for (int yy = 0; yy < ch; ++yy) { uint16_t* uv = (uint16_t*)(data.data() + stride * h + (size_t)yy * stride); for (int xx = 0; xx < w; ++xx) uv[xx] = (uint16_t)(512u << 6); }
    TestSample* sample = new TestSample(data.data(), (long)len);
    int ok = 0, failed = 0;
    LARGE_INTEGER freq{}, t0{}, t1{}; QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    for (int i = 0; i < frames; ++i) {
        sample->SetActualDataLength((long)len);
        sample->SetTime(nullptr, nullptr);
        REFERENCE_TIME ts = (REFERENCE_TIME)i * 166667;
        sample->SetTime(&ts, &ts); // no graph clock is attached: PTS is informational only
        hr = mip ? mip->Receive(sample) : E_FAIL;
        if (SUCCEEDED(hr)) ++ok; else { ++failed; printf("Receive(f=%d) failed hr=0x%08X\n", i, (unsigned)hr); break; }
        if ((i + 1) % 60 == 0) printf("fed %d frames\n", i + 1);
    }
    QueryPerformanceCounter(&t1);
    const double sec = (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
    printf("fed=%d ok=%d failed=%d wall=%.3fs (%.2f fps)\n", frames, ok, failed, sec, sec > 0 ? ok / sec : 0.0);
    sample->Release();
    Ck(f->Stop(), "IBaseFilter::Stop");
    if (vw) { vw->put_Owner(0); vw->Release(); }
    if (mip) mip->Release();
    pin->Release();
    if (mt.pbFormat) CoTaskMemFree(mt.pbFormat);
    f->Release();
    DestroyWindow(host);
    CoUninitialize();
    printf("RESULT: %s\n", (failed == 0 && ok == frames) ? "PASS" : "FAIL");
    return (failed == 0 && ok == frames) ? 0 : 1;
}
