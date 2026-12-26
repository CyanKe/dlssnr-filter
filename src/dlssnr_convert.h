// dlssnr_convert.h -- NV12/P010/HDR -> packed BGR24 (scalar + SSSE3).
#pragma once
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#if defined(_M_X64) || defined(_M_IX86)
#include <tmmintrin.h>
#endif
static inline BYTE DlsNrClip8(int v) { return (BYTE)(v < 0 ? 0 : (v > 255 ? 255 : v)); }
struct DlsNrYuvCoeff { int16_t yOff, yM, rv, gu, gv, bu; };
// Shared Q8 table matching src/dlssnr_engine.cpp bit-for-bit (0=BT.709, 1=BT.601, 2=BT.2020).
static inline DlsNrYuvCoeff DlsNrGetYuvCoeff(int colorMatrix, bool fullRange) {
    if (fullRange) {
        if (colorMatrix == 1) return {  0, 256, 359,  -88, -183, 454 };
        if (colorMatrix == 2) return {  0, 256, 377,  -42, -146, 482 };
        return                       {  0, 256, 403,  -48, -120, 475 };
    }
    if (colorMatrix == 1)     return { 16, 298, 409, -100, -208, 516 };
    if (colorMatrix == 2)     return { 16, 298, 430,  -48, -167, 548 };
    return                           { 16, 298, 459,  -55, -136, 541 };
}
static void DlsNrNv12ToBgr24ScalarEx(const BYTE* src, int w, int h, int strideY, int strideUV,
                                     BYTE* dst, int colorMatrix, bool fullRange) {
    const DlsNrYuvCoeff cf = DlsNrGetYuvCoeff(colorMatrix, fullRange);
    for (int y = 0; y < h; ++y) {
        const BYTE* yrow = src + (size_t)y * strideY;
        const BYTE* uv = src + (size_t)strideY * h + (size_t)(y >> 1) * strideUV;
        BYTE* drow = dst + (size_t)y * w * 3;
        for (int x = 0; x < w; ++x) {
            const int C = yrow[x] - cf.yOff, D = uv[(x >> 1) * 2] - 128, E = uv[(x >> 1) * 2 + 1] - 128;
            drow[x * 3 + 0] = DlsNrClip8((cf.yM * C + cf.bu * D + 128) >> 8);
            drow[x * 3 + 1] = DlsNrClip8((cf.yM * C + cf.gu * D + cf.gv * E + 128) >> 8);
            drow[x * 3 + 2] = DlsNrClip8((cf.yM * C + cf.rv * E + 128) >> 8);
        }
    }
}
static void DlsNrNv12ToBgr24Scalar(const BYTE* s, int w, int h, int sY, int sUV, BYTE* d) { DlsNrNv12ToBgr24ScalarEx(s, w, h, sY, sUV, d, 0, false); }
#if defined(_M_X64) || defined(_M_IX86)
// 8 pixels -> 8 channel bytes in the low half of the register. idx: 0=B 1=G 2=R.
static inline __m128i DlsNrBgr8(__m128i C, __m128i D, __m128i E, int idx, const DlsNrYuvCoeff& cf) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i k128 = _mm_set1_epi32(128);
    __m128i lo, hi, p;
    if (idx == 0) {
        const __m128i k = _mm_setr_epi16(cf.yM, cf.bu, cf.yM, cf.bu, cf.yM, cf.bu, cf.yM, cf.bu);
        lo = _mm_madd_epi16(_mm_unpacklo_epi16(C, D), k);
        hi = _mm_madd_epi16(_mm_unpackhi_epi16(C, D), k);
    } else if (idx == 2) {
        const __m128i k = _mm_setr_epi16(cf.yM, cf.rv, cf.yM, cf.rv, cf.yM, cf.rv, cf.yM, cf.rv);
        lo = _mm_madd_epi16(_mm_unpacklo_epi16(C, E), k);
        hi = _mm_madd_epi16(_mm_unpackhi_epi16(C, E), k);
    } else {
        const __m128i kcd = _mm_setr_epi16(cf.yM, cf.gu, cf.yM, cf.gu, cf.yM, cf.gu, cf.yM, cf.gu);
        const __m128i ke  = _mm_setr_epi16(cf.gv, 0, cf.gv, 0, cf.gv, 0, cf.gv, 0);
        lo = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(C, D), kcd),
                           _mm_madd_epi16(_mm_unpacklo_epi16(E, zero), ke));
        hi = _mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(C, D), kcd),
                           _mm_madd_epi16(_mm_unpackhi_epi16(E, zero), ke));
    }
    // >>8 is arithmetic: the scalar code shifts a signed int.
    lo = _mm_srai_epi32(_mm_add_epi32(lo, k128), 8);
    hi = _mm_srai_epi32(_mm_add_epi32(hi, k128), 8);
    p  = _mm_packs_epi32(lo, hi);                      // 8 x int16 (saturated)
    return _mm_packus_epi16(p, p);                     // 8 bytes, clipped 0..255 = Clip8
}
static void DlsNrNv12ToBgr24SimdEx(const BYTE* src, int w, int h, int strideY, int strideUV,
                                   BYTE* dst, int colorMatrix, bool fullRange) {
    const DlsNrYuvCoeff cf = DlsNrGetYuvCoeff(colorMatrix, fullRange);
    const BYTE* uvbase = src + (size_t)strideY * h;
    const __m128i zero = _mm_setzero_si128();
    const __m128i cOff = _mm_set1_epi16(cf.yOff);
    const __m128i c128 = _mm_set1_epi16(128);
    // bg = [B0 G0 B1 G1 ...]; splice R into every 3rd byte of the BGR stream.
    const __m128i m_bg0 = _mm_setr_epi8(0,1,-1,2,3,-1,4,5,-1,6,7,-1,8,9,-1,10);
    const __m128i m_r0  = _mm_setr_epi8(-1,-1,0,-1,-1,1,-1,-1,2,-1,-1,3,-1,-1,4,-1);
    const __m128i m_bg1 = _mm_setr_epi8(11,-1,12,13,-1,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1);
    const __m128i m_r1  = _mm_setr_epi8(-1,5,-1,-1,6,-1,-1,7,-1,-1,-1,-1,-1,-1,-1,-1);
    for (int y = 0; y < h; ++y) {
        const BYTE* yrow  = src    + (size_t)y * strideY;
        const BYTE* uvrow = uvbase + (size_t)(y >> 1) * strideUV;
        BYTE* drow = dst + (size_t)y * w * 3;
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            __m128i Y = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(yrow + x)), zero);
            __m128i C = _mm_sub_epi16(Y, cOff);
            // 8 px need 4 chroma samples; in a packed NV12 row the chroma for
            // pixel x starts at byte x.
            __m128i UV = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(uvrow + x)), zero);
            __m128i D = _mm_shufflehi_epi16(_mm_shufflelo_epi16(UV, _MM_SHUFFLE(2,2,0,0)),
                                            _MM_SHUFFLE(2,2,0,0));
            __m128i E = _mm_shufflehi_epi16(_mm_shufflelo_epi16(UV, _MM_SHUFFLE(3,3,1,1)),
                                            _MM_SHUFFLE(3,3,1,1));
            D = _mm_sub_epi16(D, c128);
            E = _mm_sub_epi16(E, c128);
            __m128i bg = _mm_unpacklo_epi8(DlsNrBgr8(C, D, E, 0, cf),   // B
                                           DlsNrBgr8(C, D, E, 1, cf));  // G
            __m128i R  = DlsNrBgr8(C, D, E, 2, cf);
            __m128i c0 = _mm_or_si128(_mm_shuffle_epi8(bg, m_bg0),
                                      _mm_shuffle_epi8(R,  m_r0));
            __m128i c1 = _mm_or_si128(_mm_shuffle_epi8(bg, m_bg1),
                                      _mm_shuffle_epi8(R,  m_r1));
            BYTE* d = drow + (size_t)x * 3;
            _mm_storeu_si128((__m128i*)d, c0);          // bytes 0..15
            _mm_storel_epi64((__m128i*)(d + 16), c1);   // bytes 16..23
        }
        for (; x < w; ++x) {                            // tail
            const int Y = yrow[x];
            const int U = uvrow[(x >> 1) * 2];
            const int V = uvrow[(x >> 1) * 2 + 1];
            const int C = Y - cf.yOff, D = U - 128, E = V - 128;
            drow[x * 3 + 0] = DlsNrClip8((cf.yM * C + cf.bu * D + 128) >> 8);
            drow[x * 3 + 1] = DlsNrClip8((cf.yM * C + cf.gu * D + cf.gv * E + 128) >> 8);
            drow[x * 3 + 2] = DlsNrClip8((cf.yM * C + cf.rv * E + 128) >> 8);
        }
    }
}
static void DlsNrNv12ToBgr24Simd(const BYTE* src, int w, int h, int strideY, int strideUV,
                                 BYTE* dst) {
    DlsNrNv12ToBgr24SimdEx(src, w, h, strideY, strideUV, dst, 0, false);
}
#endif  // x86
static void DlsNrNv12ToBgr24Ex(const BYTE* src, int w, int h, int strideY, int strideUV,
                               BYTE* dst, bool useSimd, int colorMatrix, bool fullRange) {
#if defined(_M_X64) || defined(_M_IX86)
    if (useSimd) { DlsNrNv12ToBgr24SimdEx(src, w, h, strideY, strideUV, dst, colorMatrix, fullRange); return; }
#endif
    (void)useSimd;
    DlsNrNv12ToBgr24ScalarEx(src, w, h, strideY, strideUV, dst, colorMatrix, fullRange);
}
static void DlsNrNv12ToBgr24(const BYTE* src, int w, int h, int strideY, int strideUV,
                             BYTE* dst, bool useSimd) {
    DlsNrNv12ToBgr24Ex(src, w, h, strideY, strideUV, dst, useSimd, 0, false);
}
// ---------------------------------------------------------------------------
// High-bit-depth P010 & HDR (PQ / HLG) -> sRGB BGR24 preview converter
// Used identically on both Original and Enhanced buffers in Studio Compare so
// HDR10 / HLG frames display with consistent tone mapping & BT.2020->BT.709
// gamut mapping instead of looking washed out on an 8-bit SDR GDI surface.
// ---------------------------------------------------------------------------
struct DlsNrHdrLuts {
    float pqLin[1024];   // ST.2084 PQ 10-bit code -> linear (1.0 = 203 nits)
    float hlgLin[1024];  // ARIB HLG 10-bit code   -> linear (1.0 = 203 nits)
    BYTE  srgbOetf[4096];// linear [0..1]          -> sRGB 8-bit
    bool  ready = false;
    void Init() {
        if (ready) return;
        const double m1 = 0.1593017578125, m2 = 78.84375;
        const double c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
        const double a = 0.17883277, b = 0.28466892, c = 0.55991073;
        for (int i = 0; i < 1024; ++i) {
            const double e = (double)i / 1023.0;
            // PQ EOTF
            if (e <= 0.0) {
                pqLin[i] = 0.0f;
            } else {
                const double p = pow(e, 1.0 / m2);
                const double num = (p > c1) ? (p - c1) : 0.0;
                const double den = (c2 - c3 * p > 1e-6) ? (c2 - c3 * p) : 1e-6;
                pqLin[i] = (float)(pow(num / den, 1.0 / m1) * (10000.0 / 203.0));
            }
            // HLG OETF^-1
            const double hLin = (e <= 0.5) ? ((e * e) / 3.0) : ((exp((e - c) / a) + b) / 12.0);
            hlgLin[i] = (float)(hLin * (1000.0 / 203.0));
        }
        for (int i = 0; i < 4096; ++i) {
            const double x = (double)i / 4095.0;
            const double s = (x <= 0.0031308) ? (12.92 * x) : (1.055 * pow(x, 1.0 / 2.4) - 0.055);
            int q = (int)(s * 255.0 + 0.5);
            srgbOetf[i] = DlsNrClip8(q);
        }
        ready = true;
    }
};
static inline const DlsNrHdrLuts& DlsNrGetHdrLuts() {
    static DlsNrHdrLuts s_luts;
    if (!s_luts.ready) s_luts.Init();
    return s_luts;
}
static inline void DlsNrToneMapToBgr(float r10, float g10, float b10,
                                     int colorMatrix, int transferFunc,
                                     const DlsNrHdrLuts& luts, BYTE* dstBgr) {
    const int ir = (r10 <= 0.0f) ? 0 : ((r10 >= 1023.0f) ? 1023 : (int)(r10 + 0.5f));
    const int ig = (g10 <= 0.0f) ? 0 : ((g10 >= 1023.0f) ? 1023 : (int)(g10 + 0.5f));
    const int ib = (b10 <= 0.0f) ? 0 : ((b10 >= 1023.0f) ? 1023 : (int)(b10 + 0.5f));
    const float* lut = (transferFunc == 1) ? luts.pqLin : luts.hlgLin;
    float lr = lut[ir], lg = lut[ig], lb = lut[ib];
    // BT.2020 linear -> BT.709 linear gamut conversion for SDR monitor display
    if (colorMatrix == 2) {
        const float r7 =  1.660491f * lr - 0.587641f * lg - 0.072850f * lb;
        const float g7 = -0.124550f * lr + 1.132900f * lg - 0.008349f * lb;
        const float b7 = -0.018151f * lr - 0.100579f * lg + 1.118730f * lb;
        lr = r7 < 0.0f ? 0.0f : r7;
        lg = g7 < 0.0f ? 0.0f : g7;
        lb = b7 < 0.0f ? 0.0f : b7;
    }
    // C1-continuous luminance soft-knee preview tone map (K = 0.50 -> ~101 nits):
    //   0..0.50: 1:1 exact SDR contrast (avoids darkening midtones on GDI preview)
    //   >0.50:   smooth shoulder (1.0 - 0.25/Y) preserving highlight separation
    const float Y = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
    float scale = 1.0f;
    if (Y > 0.50f) {
        const float Ytm = 1.0f - (0.25f / Y);
        scale = Ytm / Y;
    }
    auto toIdx = [](float v) -> int {
        if (v <= 0.0f) return 0;
        if (v >= 1.0f) return 4095;
        return (int)(v * 4095.0f + 0.5f);
    };
    dstBgr[0] = luts.srgbOetf[toIdx(lb * scale)];
    dstBgr[1] = luts.srgbOetf[toIdx(lg * scale)];
    dstBgr[2] = luts.srgbOetf[toIdx(lr * scale)];
}
static void DlsNrP010ToBgr24(const BYTE* src, int w, int h, int strideY, int strideUV,
                             BYTE* dst, int colorMatrix, bool fullRange, int transferFunc) {
    const DlsNrYuvCoeff cf = DlsNrGetYuvCoeff(colorMatrix, fullRange);
    // For SDR P010: Q8 coefficients apply directly to 10-bit (scaled >> 10 -> 8-bit)
    // Wait: yOff10 = cf.yOff * 4, (cf.yM * C10 + ...) >> 10 gives exact 8-bit SDR!
    const int yOff10 = cf.yOff * 4;
    const bool isHdr = (transferFunc == 1 || transferFunc == 2);
    const DlsNrHdrLuts* luts = isHdr ? &DlsNrGetHdrLuts() : nullptr;
    for (int y = 0; y < h; ++y) {
        const uint16_t* yrow  = (const uint16_t*)(src + (size_t)y * strideY);
        const uint16_t* uvrow = (const uint16_t*)(src + (size_t)strideY * h + (size_t)(y >> 1) * strideUV);
        BYTE* drow = dst + (size_t)y * w * 3;
        if (!isHdr) {
            for (int x = 0; x < w; ++x) {
                const int Y = (int)(yrow[x] >> 6);
                const int U = (int)(uvrow[(x >> 1) * 2] >> 6);
                const int V = (int)(uvrow[(x >> 1) * 2 + 1] >> 6);
                const int C = Y - yOff10;
                const int D = U - 512;
                const int E = V - 512;
                drow[x * 3 + 0] = DlsNrClip8((cf.yM * C + cf.bu * D + 512) >> 10);
                drow[x * 3 + 1] = DlsNrClip8((cf.yM * C + cf.gu * D + cf.gv * E + 512) >> 10);
                drow[x * 3 + 2] = DlsNrClip8((cf.yM * C + cf.rv * E + 512) >> 10);
            }
        } else {
            for (int x = 0; x < w; ++x) {
                const int Y = (int)(yrow[x] >> 6);
                const int U = (int)(uvrow[(x >> 1) * 2] >> 6);
                const int V = (int)(uvrow[(x >> 1) * 2 + 1] >> 6);
                const int C = Y - yOff10;
                const int D = U - 512;
                const int E = V - 512;
                const float b10 = (float)((cf.yM * C + cf.bu * D + 128) >> 8);
                const float g10 = (float)((cf.yM * C + cf.gu * D + cf.gv * E + 128) >> 8);
                const float r10 = (float)((cf.yM * C + cf.rv * E + 128) >> 8);
                DlsNrToneMapToBgr(r10, g10, b10, colorMatrix, transferFunc, *luts, drow + (size_t)x * 3);
            }
        }
    }
}
static void DlsNrNv12ToBgr24Hdr(const BYTE* src, int w, int h, int strideY, int strideUV,
                               BYTE* dst, int colorMatrix, bool fullRange, int transferFunc) {
    if (transferFunc != 1 && transferFunc != 2) {
        DlsNrNv12ToBgr24ScalarEx(src, w, h, strideY, strideUV, dst, colorMatrix, fullRange);
        return;
    }
    const DlsNrYuvCoeff cf = DlsNrGetYuvCoeff(colorMatrix, fullRange);
    const DlsNrHdrLuts& luts = DlsNrGetHdrLuts();
    for (int y = 0; y < h; ++y) {
        const BYTE* yrow  = src + (size_t)y * strideY;
        const BYTE* uvrow = src + (size_t)strideY * h + (size_t)(y >> 1) * strideUV;
        BYTE* drow = dst + (size_t)y * w * 3;
        for (int x = 0; x < w; ++x) {
            const int C = (int)yrow[x] - cf.yOff;
            const int D = (int)uvrow[(x >> 1) * 2] - 128;
            const int E = (int)uvrow[(x >> 1) * 2 + 1] - 128;
            const float b10 = (float)((cf.yM * C + cf.bu * D + 128) >> 8) * (1023.0f / 255.0f);
            const float g10 = (float)((cf.yM * C + cf.gu * D + cf.gv * E + 128) >> 8) * (1023.0f / 255.0f);
            const float r10 = (float)((cf.yM * C + cf.rv * E + 128) >> 8) * (1023.0f / 255.0f);
            DlsNrToneMapToBgr(r10, g10, b10, colorMatrix, transferFunc, luts, drow + (size_t)x * 3);
        }
    }
}
