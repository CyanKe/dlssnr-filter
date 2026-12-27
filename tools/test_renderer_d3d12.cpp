// test_renderer_d3d12.cpp -- registration / COM surface smoke test (no video).
#include <windows.h>
#include <dshow.h>
#include <stdio.h>
#include <string.h>
static const GUID kClsid = { 0x7db5f66c, 0xb083, 0x4b89, { 0xad,0xed,0xee,0xb7,0x57,0x13,0x64,0x59 } };
static const wchar_t* kHost = L"DlssNrRendererComTestHost";
static int fails = 0;
static void Ck(HRESULT hr, const char* what) { printf("%-40s hr=0x%08X %s\n", what, (unsigned)hr, SUCCEEDED(hr) ? "OK" : "FAIL"); if (FAILED(hr)) ++fails; }
static LRESULT CALLBACK HostProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IBaseFilter* f = nullptr;
    HRESULT hr = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&f);
    Ck(hr, "CoCreateInstance(IBaseFilter)");
    if (!f) { CoUninitialize(); return 2; }
    CLSID got{}; Ck(f->GetClassID(&got), "IPersist::GetClassID"); printf("  clsid match=%d\n", memcmp(&got, &kClsid, sizeof(GUID)) == 0);
    IVideoWindow* vw = nullptr; IBasicVideo* bv = nullptr; ISpecifyPropertyPages* pp = nullptr;
    Ck(f->QueryInterface(IID_IVideoWindow, (void**)&vw), "QI IVideoWindow");
    Ck(f->QueryInterface(IID_IBasicVideo, (void**)&bv), "QI IBasicVideo");
    Ck(f->QueryInterface(IID_ISpecifyPropertyPages, (void**)&pp), "QI ISpecifyPropertyPages");
    if (pp) { CAUUID c{}; Ck(pp->GetPages(&c), "GetPages"); printf("  pages=%lu\n", (unsigned long)c.cElems); if (c.pElems) CoTaskMemFree(c.pElems); }
    IEnumPins* ep = nullptr; IPin* pin = nullptr; ULONG fetched = 0;
    Ck(f->EnumPins(&ep), "IBaseFilter::EnumPins");
    if (ep) { Ck(ep->Next(1, &pin, &fetched), "IEnumPins::Next"); ep->Release(); }
    printf("  pins=%lu\n", (unsigned long)fetched);
    if (pin) {
        PIN_DIRECTION dir = PINDIR_OUTPUT; pin->QueryDirection(&dir); printf("  pin direction=%d (input=%d)\n", (int)dir, (int)PINDIR_INPUT);
        IMemInputPin* mip = nullptr; Ck(pin->QueryInterface(IID_IMemInputPin, (void**)&mip), "QI IMemInputPin"); if (mip) mip->Release();
        IPin* found = nullptr; Ck(f->FindPin(L"Input", &found), "FindPin(Input)"); if (found) found->Release();
        IEnumMediaTypes* em = nullptr; Ck(pin->EnumMediaTypes(&em), "IPin::EnumMediaTypes");
        if (em) { AM_MEDIA_TYPE* mt = nullptr; ULONG n = 0; if (em->Next(1, &mt, &n) == S_OK && mt) { printf("  first media type cbFormat=%lu major=%08X subtype=%08X\n", (unsigned long)mt->cbFormat, (unsigned)mt->majortype.Data1, (unsigned)mt->subtype.Data1); if (mt->pbFormat) CoTaskMemFree(mt->pbFormat); if (mt->pUnk) mt->pUnk->Release(); CoTaskMemFree(mt); } em->Release(); }
        pin->Release();
    }
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = HostProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = kHost;
    RegisterClassExW(&wc);
    HWND host = CreateWindowExW(0, kHost, L"", WS_OVERLAPPEDWINDOW, 0, 0, 400, 300, nullptr, nullptr, wc.hInstance, nullptr);
    printf("host hwnd=%p\n", (void*)host);
    if (vw && host) {
        Ck(vw->put_Owner((OAHWND)host), "IVideoWindow::put_Owner");
        Ck(vw->put_WindowStyle(WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN), "IVideoWindow::put_WindowStyle");
        Ck(vw->SetWindowPosition(0, 0, 640, 360), "IVideoWindow::SetWindowPosition");
        Ck(vw->put_Visible(OATRUE), "IVideoWindow::put_Visible");
        HWND child = FindWindowExW(host, nullptr, L"DLSSNRD3D12RendererChild", nullptr);
        printf("child hwnd=%p\n", (void*)child);
        RECT r{}; if (child) GetWindowRect(child, &r); printf("child rect=%ld,%ld,%ldx%ld\n", r.left, r.top, r.right-r.left, r.bottom-r.top);
    }
    FILTER_STATE st = State_Stopped; Ck(f->GetState(0, &st), "IBaseFilter::GetState(stopped)");
    Ck(f->Pause(), "IBaseFilter::Pause"); Ck(f->GetState(0, &st), "GetState(after Pause)"); printf("  state=%d\n", (int)st);
    Ck(f->Run(0), "IBaseFilter::Run"); Ck(f->GetState(0, &st), "GetState(after Run)"); printf("  state=%d\n", (int)st);
    Ck(f->Stop(), "IBaseFilter::Stop");
    if (vw) { vw->put_Owner(0); vw->Release(); }
    if (bv) { long w=0,h=0; bv->GetVideoSize(&w,&h); printf("GetVideoSize before media=%ldx%ld\n",w,h); bv->Release(); }
    if (pp) pp->Release();
    if (host) DestroyWindow(host);
    f->Release();
    CoUninitialize();
    printf("RESULT: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
