// dlssnr_layers.h -- Layered parameter model (one NGX feature per layer).
#pragma once
#include <stdio.h>
#include <wchar.h>

namespace dlssnr {

enum { kMaxLayers = 8 };

struct LayerCfg {
    int style;         // 0..3
    int pctIntensity;  // 0..100
    int pctTone;       // 0..200
    int pctStruct;     // 0..200
    int pctSkin;       // 0..200
    int autoMask;      // 0/1
};

inline LayerCfg LayerDefault() { return { 0, 100, 100, 100, 0, 0 }; }
inline int LayerClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline LayerCfg LayerClamp(LayerCfg l) {
    l.style        = LayerClampInt(l.style, 0, 3);
    l.pctIntensity = LayerClampInt(l.pctIntensity, 0, 100);
    l.pctTone      = LayerClampInt(l.pctTone, 0, 200);
    l.pctStruct    = LayerClampInt(l.pctStruct, 0, 200);
    l.pctSkin      = LayerClampInt(l.pctSkin, 0, 200);
    l.autoMask     = l.autoMask ? 1 : 0;
    return l;
}
inline int LayerClampCount(int n) { return LayerClampInt(n, 1, (int)kMaxLayers); }

inline void LayerKeyName(int layer, const wchar_t* base, wchar_t* out, int cch) {
    if (!out || cch <= 0) return;
    if (layer <= 1) { _snwprintf_s(out, (size_t)cch, _TRUNCATE, L"%s", base); return; }
    _snwprintf_s(out, (size_t)cch, _TRUNCATE, L"layer%d_%s", LayerClampCount(layer), base);
}

} // namespace dlssnr
