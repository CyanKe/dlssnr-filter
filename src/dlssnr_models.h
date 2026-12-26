// dlssnr_models.h -- DLSSNR.Hint.Render.Preset -> WEIGHTS_* resource table.
#pragma once
#include <wchar.h>

namespace dlssnr {

enum { kMaxModelPreset = 8 };

struct ModelInfo { int preset; const char* resource; const wchar_t* zh; const wchar_t* en; };

inline const ModelInfo* ModelTable() {
    static const ModelInfo t[] = {
        { 0, "",                     L"自动", L"Auto" },
        { 1, "WEIGHTS_HT",           L"HT",   L"HT"   },
        { 2, "WEIGHTS_CC_SMALL_FP8", L"CC-S", L"CC-S" },
        { 0, nullptr, nullptr, nullptr },
    };
    return t;
}
inline int ModelKnownCount() { const auto* t = ModelTable(); int n = 0; while (t[n].zh) ++n; return n; }
inline const ModelInfo* ModelFind(int preset) {
    const auto* t = ModelTable();
    for (int i = 0; t[i].zh; ++i) if (t[i].preset == preset) return &t[i];
    return nullptr;
}
inline int ModelClamp(int preset) { return preset < 0 ? 0 : (preset > (int)kMaxModelPreset ? (int)kMaxModelPreset : preset); }
inline const wchar_t* ModelLabel(int preset, int lang, wchar_t* buf, int cch) {
    if (const auto* m = ModelFind(preset)) return (lang == 1) ? m->en : m->zh;
    if (!buf || cch <= 0) return L"";
    _snwprintf_s(buf, (size_t)cch, _TRUNCATE, L"#%d", preset);
    return buf;
}
inline const char* ModelResource(int preset) { const auto* m = ModelFind(preset); return m ? m->resource : ""; }

} // namespace dlssnr
