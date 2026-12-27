#include <windows.h>
#include <dshow.h>
#include <stdio.h>
#include <string.h>
#include <initguid.h>
#include <dvdmedia.h>
static const GUID kP010 = {0x30313050,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71}};
static void run(IFilterMapper2* m, const char* label, DWORD flags, BOOL exact, DWORD merit, BOOL inNeeded, DWORD cIn, const GUID* in, BOOL render, BOOL outNeeded) {
    IEnumMoniker* e=nullptr; HRESULT hr=m->EnumMatchingFilters(&e, flags, exact, merit, inNeeded, cIn, in, nullptr, nullptr, render, outNeeded, 0, nullptr, nullptr, nullptr);
    printf("--- %s: hr=0x%08X\n", label, (unsigned)hr);
    if(FAILED(hr)||!e) return;
    IMoniker* mon=nullptr; ULONG got=0; int n=0, hit=0;
    while(e->Next(1,&mon,&got)==S_OK && mon && got==1){ LPOLESTR s=nullptr; if(SUCCEEDED(mon->GetDisplayName(nullptr,nullptr,&s))&&s){ if(wcsstr(s,L"7db5f66c")||wcsstr(s,L"7DB5F66C")||wcsstr(s,L"71F080AA")||wcsstr(s,L"71f080aa")){ printf("  HIT %ls\n", s); ++hit; } if(n<6) printf("  %ls\n",s); if(n<6){} CoTaskMemFree(s); } mon->Release(); mon=nullptr; ++n; }
    printf("  count=%d hit=%d\n",n,hit); e->Release();
}
int main(){
    CoInitialize(nullptr); IFilterMapper2* m=nullptr; HRESULT hr=CoCreateInstance(CLSID_FilterMapper2,nullptr,CLSCTX_INPROC_SERVER,IID_IFilterMapper2,(void**)&m); printf("mapper hr=0x%08X\n",(unsigned)hr); if(!m)return 1;
    GUID inP[2]={MEDIATYPE_Video,kP010}; GUID inN[2]={MEDIATYPE_Video,MEDIASUBTYPE_NV12}; GUID inRGB[2]={MEDIATYPE_Video,MEDIASUBTYPE_RGB32};
    run(m,"render P010 merit0",0,TRUE,0,TRUE,1,inP,TRUE,FALSE);
    run(m,"render P010 merit DO_NOT_USE",0,TRUE,MERIT_DO_NOT_USE,TRUE,1,inP,TRUE,FALSE);
    run(m,"render NV12 merit0",0,TRUE,0,TRUE,1,inN,TRUE,FALSE);
    run(m,"render RGB32 merit0",0,TRUE,0,TRUE,1,inRGB,TRUE,FALSE);
    run(m,"all render (no types) merit0",0,TRUE,0,FALSE,0,nullptr,TRUE,FALSE);
    run(m,"all render (no types) exact=false",0,FALSE,0,FALSE,0,nullptr,TRUE,FALSE);
    run(m,"all filters (no types)",0,TRUE,0,FALSE,0,nullptr,FALSE,FALSE);
    m->Release(); CoUninitialize(); return 0;
}
