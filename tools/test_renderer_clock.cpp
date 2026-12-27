#define main stream_harness_main_unused
#include "test_renderer_stream.cpp"
#undef main
#include <thread>
#include <atomic>
#include <chrono>

static double NowQpcMs2() { LARGE_INTEGER f{}, t{}; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (double)t.QuadPart*1000.0/(double)f.QuadPart; }
int main() {
    CoUninitialize();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    _putenv_s("DLSSNR_PROBE", "1");
    IReferenceClock* clk = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SystemClock, nullptr, CLSCTX_INPROC_SERVER, IID_IReferenceClock, (void**)&clk);
    Ck(hr, "CoCreateInstance(SystemClock)"); if (!clk) return 2;
    IBaseFilter* f = nullptr; hr = CoCreateInstance(kClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&f); Ck(hr, "CoCreateInstance(renderer)"); if (!f) return 2;
    IMediaFilter* mf = nullptr; f->QueryInterface(IID_IMediaFilter, (void**)&mf); if (mf) Ck(mf->SetSyncSource(clk), "IMediaFilter::SetSyncSource(system clock)");
    IVideoWindow* vw = nullptr; f->QueryInterface(IID_IVideoWindow, (void**)&vw);
    WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.lpfnWndProc=HostProc; wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=kHostClass;
    RegisterClassExW(&wc);
    HWND host = CreateWindowExW(0,kHostClass,L"",WS_OVERLAPPEDWINDOW,0,0,400,300,nullptr,nullptr,wc.hInstance,nullptr);
    if (vw) vw->put_Owner((OAHWND)host);
    IPin* pin=nullptr; Ck(f->FindPin(L"Input",&pin),"FindPin(Input)"); if(!pin) return 2;
    AM_MEDIA_TYPE mt{}; MakeP010Type(mt);
    Ck(pin->ReceiveConnection(pin,&mt),"ReceiveConnection(P010)");
    IMemInputPin* mip=nullptr; pin->QueryInterface(IID_IMemInputPin,(void**)&mip);
    const int w=3840,h=2160,ch=1080; const size_t len=(size_t)w*2*(h+ch);
    std::vector<BYTE> data(len); FillFrame(data.data(),len,0);
    TestSample* sample = new TestSample(data.data(),(long)len);
    Ck(f->Pause(),"Pause before Run");
    REFERENCE_TIME now=0; clk->GetTime(&now);
    Ck(f->Run(now),"Run(clock-now) for 30fps");
    double t[5]{}; HRESULT last=S_OK;
    for (int i=0;i<4;++i) {
        sample->SetActualDataLength((long)len);
        REFERENCE_TIME ts=(REFERENCE_TIME)(i*333333);
        sample->SetTime(&ts,&ts);
        t[i]=NowQpcMs2();
        hr=mip->Receive(sample);
        t[i+1]=NowQpcMs2();
        printf("30fps receive %d: hr=0x%08X elapsed=%.2f ms\n",i,(unsigned)hr,t[i+1]-t[i]);
        if (FAILED(hr)) { last=hr; break; }
    }
    // The first run pays engine initialisation (~7 s). Once it is warm, Stop and
    // start again at the current clock. 30fps sample PTS must now pace at 33.3ms.
    Ck(f->Stop(), "Stop after warm-up");
    Sleep(100);
    REFERENCE_TIME now3=0; clk->GetTime(&now3);
    Ck(f->Pause(), "Pause before warm 30fps run");
    Ck(f->Run(now3), "Run(clock-now3) warm 30fps");
    double pt[5]{};
    for (int i=0;i<4;++i) {
        REFERENCE_TIME ts=(REFERENCE_TIME)(i*333333);
        sample->SetTime(&ts,&ts);
        pt[i]=NowQpcMs2();
        hr=mip->Receive(sample);
        pt[i+1]=NowQpcMs2();
        printf("warm 30fps receive %d: hr=0x%08X elapsed=%.2f ms\n",i,(unsigned)hr,pt[i+1]-pt[i]);
        if (FAILED(hr)) break;
    }
    const double d1=(pt[2]-pt[1]), d2=(pt[3]-pt[2]);
    printf("warm 30fps deltas: %.2f, %.2f ms (expect about 33.3 each)\n",d1,d2);
    bool clockOk = d1>20.0 && d1<80.0 && d2>20.0 && d2<80.0;
    Ck(clockOk?S_OK:E_FAIL,"30fps clock pacing via m_tStart+AdviseTime");

    // Paused seek/preroll: NewSegment with start 0.5s; first frame must show now,
    // the second Receive must block until Run resumes.
    Ck(f->Pause(),"Pause before seek");
    Ck(pin->NewSegment(5000000, 0, 1.0),"NewSegment(start=0.5s,rate=1)");
    sample->SetTime(nullptr,nullptr); REFERENCE_TIME seekTs=5000000; sample->SetTime(&seekTs,&seekTs);
    double p0=NowQpcMs2(); hr=mip->Receive(sample); double p1=NowQpcMs2();
    printf("paused seek first-frame: hr=0x%08X elapsed=%.2f ms (expect immediate single preroll)\n",(unsigned)hr,p1-p0);
    Ck(SUCCEEDED(hr)&&p1-p0<120.0?S_OK:E_FAIL,"paused seek first frame preroll immediate");

    std::atomic<bool> done{false}; std::atomic<long> hr2{0}; double q0=0, q1=0;
    REFERENCE_TIME nextTs=5333333; sample->SetTime(&nextTs,&nextTs);
    std::thread th([&](){ q0=NowQpcMs2(); HRESULT r=mip->Receive(sample); q1=NowQpcMs2(); hr2=r; done=true; });
    Sleep(180);
    bool blocked = !done.load();
    printf("paused second-frame blocked after 180ms: %s\n",blocked?"YES":"NO");
    {
        HMODULE hd = GetModuleHandleW(L"dlssnr_dshow.dll");
        typedef void (__stdcall* FnCfg)(int,int,int,int,int,int,float,double);
        FnCfg cfg = hd ? (FnCfg)GetProcAddress(hd, "DlssNrZc_Configure") : nullptr;
        if (cfg) { printf("triggering V3 param change (colorMatrix=1) while paused\n"); cfg(3840, 2160, 1, 1, 0, 0, 1000.0f, 16.6667); Sleep(700); }
        else printf("DlssNrZc_Configure missing\n");
    }
    REFERENCE_TIME now2=0; clk->GetTime(&now2);
    Ck(f->Run(now2-5333333),"Run(resume) to release paused second frame");
    for(int i=0;i<200 && !done.load();++i) Sleep(5);
    bool released=done.load(); if(released) th.join(); else th.detach();
    printf("paused second-frame released by Run: %s hr=0x%08X elapsed=%.2f ms\n",released?"YES":"NO",(unsigned)hr2.load(),q1-q0);
    Ck(blocked?S_OK:E_FAIL,"paused second Receive blocks");
    Ck(released?S_OK:E_FAIL,"Run releases paused second Receive");
    if (released) Ck((HRESULT)hr2.load(),"paused second Receive returns OK");

    Ck(f->Stop(),"Stop");
    if (vw) { vw->put_Owner(0); vw->Release(); }
    if (mip) mip->Release(); pin->Release(); if (mf) { mf->SetSyncSource(nullptr); mf->Release(); } if (clk) clk->Release();
    sample->Release(); if(mt.pbFormat) CoTaskMemFree(mt.pbFormat); f->Release(); DestroyWindow(host);
    printf("CLOCK_TEST %s\n", g_fail?"FAIL":"PASS");
    CoUninitialize(); return g_fail?1:0;
}
