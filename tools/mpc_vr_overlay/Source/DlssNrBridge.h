// DlssNrBridge.h -- Zero-copy D3D11 <-> D3D12 bridge from MPC-VR to dlssnr_dshow.dll.
// Dynamically loads dlssnr_dshow.dll from MpcVideoRenderer64.ax's own directory so there is
// zero static link dependency and graceful fallback if dlssnr_dshow.dll is absent.
#pragma once

#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <stdint.h>
#include <string>
#include <format>
#include "DX11Helper.h"
#include "DlssNrProbe.h"

class CDlssNrBridge {
public:
	~CDlssNrBridge() { Detach(); }

	bool Attach(ID3D11Device* pDevice, ID3D11DeviceContext* pContext) {
		Detach();
		if (!pDevice || !pContext) return false;
		if (!EnsureLoaded()) return false;

		if (FAILED(pDevice->QueryInterface(IID_PPV_ARGS(&m_pDev5))) ||
			FAILED(pContext->QueryInterface(IID_PPV_ARGS(&m_pCtx4)))) {
			Detach();
			return false;
		}
		if (FAILED(m_pDev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&m_pFence))) || !m_pFence) {
			Detach();
			return false;
		}
		if (FAILED(m_pFence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &m_hFence)) || !m_hFence) {
			Detach();
			return false;
		}
		if (!m_fnAttach(m_hFence)) {
			Detach();
			return false;
		}
		m_attached = true;
		m_fenceVal = 0;
		m_needReset = true;
		m_newFrame = true;
		m_hasValidOut = false;
		m_lastParamRev = -1;
		return true;
	}

	void ReleaseTextures() {
		if (m_attached && m_fnReleaseTex) m_fnReleaseTex();
		if (m_hInTex)  { CloseHandle(m_hInTex);  m_hInTex  = nullptr; }
		if (m_hOutTex) { CloseHandle(m_hOutTex); m_hOutTex = nullptr; }
		m_TexIn.Release();
		m_TexOut.Release();
		m_hasValidOut = false;
	}

	void Detach() {
		ReleaseTextures();
		if (m_attached && m_fnDetach) m_fnDetach();
		m_attached = false;
		if (m_hFence) { CloseHandle(m_hFence); m_hFence = nullptr; }
		m_pFence.Release();
		m_pCtx4.Release();
		m_pDev5.Release();
	}

	void MarkNewFrame(bool discontinuity) {
		m_newFrame = true;
		if (discontinuity) m_needReset = true;
	}

	void MarkReset() {
		m_needReset = true;
		m_hasValidOut = false;
	}

	bool IsAttached() const { return m_attached; }

	bool IsEnabled() const {
		if (!m_attached || !m_fnStatus) return false;
		int en = 0;
		m_fnStatus(&en, nullptr, nullptr, nullptr, nullptr);
		return en != 0;
	}

	bool QueryStatus(int* outEnabled, int* outReady, int* outScalePct, int* outParamRev, float* outGpuMs) const {
		if (!m_attached || !m_fnStatus) return false;
		return m_fnStatus(outEnabled, outReady, outScalePct, outParamRev, outGpuMs) != 0;
	}

	void Configure(int w, int h, bool is10Bit, int colorMatrix, bool fullRange,
	               int transferFunc, float peakNits, double frameIntervalMs) {
		if (!m_attached || !m_fnConfigure || w <= 0 || h <= 0) return;
		m_fnConfigure(w, h, is10Bit ? 1 : 0, colorMatrix, fullRange ? 1 : 0,
		              transferFunc, peakNits, frameIntervalMs);
	}

	// Returns &m_TexOut if DLSSNR processed (or reused valid paused output), else returns pInput unchanged.
	Tex2D_t* Process(ID3D11Device* pDevice, ID3D11DeviceContext* pContext, Tex2D_t* pInput) {
		if (!m_attached || !m_pCtx4 || !m_pFence || !pInput || !pInput->pTexture) return pInput;
		const UINT w = pInput->desc.Width;
		const UINT h = pInput->desc.Height;
		if (w < 64 || h < 64) return pInput;

		int en = 0, ready = 0, scalePct = 100, paramRev = 0;
		float gpuMs = 0.0f;
		m_fnStatus(&en, &ready, &scalePct, &paramRev, &gpuMs);
		if (!en || !ready) {
			m_hasValidOut = false;
			return pInput;
		}

		const DXGI_FORMAT inFmt  = pInput->desc.Format;
		const DXGI_FORMAT outFmt = (inFmt == DXGI_FORMAT_B8G8R8A8_UNORM) ? DXGI_FORMAT_R8G8B8A8_UNORM : inFmt;
		if (!IsSupportedFmt(inFmt) || !IsSupportedFmt(outFmt)) return pInput;

		const bool texChanged = (!m_TexIn.pTexture || !m_TexOut.pTexture ||
		                         m_TexIn.desc.Width != w || m_TexIn.desc.Height != h ||
		                         m_TexIn.desc.Format != inFmt || m_TexOut.desc.Format != outFmt);
		if (texChanged) {
			if (!EnsureSharedTextures(pDevice, w, h, inFmt, outFmt)) return pInput;
			m_newFrame = true;
			m_needReset = true;
			m_hasValidOut = false;
		}

		const bool paramChanged = (paramRev != m_lastParamRev);
		if (!m_newFrame && !paramChanged && m_hasValidOut) {
			return &m_TexOut;
		}

		if (m_newFrame) {
			const double probeCopyStart = dlssnr_probe::NowMs();
			pContext->CopyResource(m_TexIn.pTexture, pInput->pTexture);
			dlssnr_probe::Add(dlssnr_probe::FBridgeCopy, dlssnr_probe::NowMs() - probeCopyStart);
		}

		const double probeSignalStart = dlssnr_probe::NowMs();
		const uint64_t waitVal = ++m_fenceVal;
		const uint64_t sigVal  = ++m_fenceVal;
		if (FAILED(m_pCtx4->Signal(m_pFence, waitVal))) return pInput;
		const double probeFlushStart = dlssnr_probe::NowMs();
		dlssnr_probe::Add(dlssnr_probe::FBridgeSigCall, probeFlushStart - probeSignalStart);
		// Flush D3D11 command buffer so the GPU executes the CopyResource + Signal before D3D12 waits.
		m_pCtx4->Flush();
		dlssnr_probe::Add(dlssnr_probe::FBridgeFlush, dlssnr_probe::NowMs() - probeFlushStart);
		dlssnr_probe::Add(dlssnr_probe::FBridgeSignal, dlssnr_probe::NowMs() - probeSignalStart);
		dlssnr_probe::GpuStamp(pContext, 2);

		const bool doReset = m_needReset || (!m_newFrame && paramChanged);
		const double probeFnStart = dlssnr_probe::NowMs();
		const int rc = m_fnProcess(m_hInTex, m_hOutTex, (int)inFmt, (int)outFmt,
		                           (int)w, (int)h, waitVal, sigVal, doReset ? 1 : 0);
		dlssnr_probe::Add(dlssnr_probe::FBridgeFn, dlssnr_probe::NowMs() - probeFnStart);
		if (rc == 1) {
			const double probeWaitStart = dlssnr_probe::NowMs();
			if (FAILED(m_pCtx4->Wait(m_pFence, sigVal))) return pInput;
			dlssnr_probe::Add(dlssnr_probe::FBridgeWait, dlssnr_probe::NowMs() - probeWaitStart);
			m_newFrame = false;
			m_needReset = false;
			m_hasValidOut = true;
			m_lastParamRev = paramRev;
			return &m_TexOut;
		}

		m_hasValidOut = false;
		return pInput;
	}

	std::wstring StatsLine() const {
		if (!m_attached) return {};
		int en = 0, ready = 0, scalePct = 100, paramRev = 0;
		float gpuMs = 0.0f;
		m_fnStatus(&en, &ready, &scalePct, &paramRev, &gpuMs);
		if (!en)    return L"\nDLSSNR        : ZeroCopy OFF";
		if (!ready) return L"\nDLSSNR        : ZeroCopy initializing...";
		return std::format(L"\nDLSSNR        : ZeroCopy ON ({}%, {:.2f} ms)", scalePct, gpuMs);
	}

private:
	using FnAttach     = int   (__stdcall*)(HANDLE);
	using FnDetach     = void  (__stdcall*)();
	using FnReleaseTex = void  (__stdcall*)();
	using FnConfigure  = void  (__stdcall*)(int, int, int, int, int, int, float, double);
	using FnProcess    = int   (__stdcall*)(HANDLE, HANDLE, int, int, int, int, uint64_t, uint64_t, int);
	using FnStatus     = int   (__stdcall*)(int*, int*, int*, int*, float*);

	static bool IsSupportedFmt(DXGI_FORMAT fmt) {
		return fmt == DXGI_FORMAT_B8G8R8A8_UNORM ||
		       fmt == DXGI_FORMAT_R8G8B8A8_UNORM ||
		       fmt == DXGI_FORMAT_R10G10B10A2_UNORM ||
		       fmt == DXGI_FORMAT_R16G16B16A16_FLOAT;
	}

	bool EnsureLoaded() {
		if (m_hDll) return true;
		if (m_loadTried) return false;
		m_loadTried = true;

		HMODULE hSelf = nullptr;
		if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
		                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		                        (LPCWSTR)&IsSupportedFmt, &hSelf) || !hSelf) {
			return false;
		}
		wchar_t path[MAX_PATH] = {};
		if (!GetModuleFileNameW(hSelf, path, MAX_PATH)) return false;
		wchar_t* slash = wcsrchr(path, L'\\');
		if (!slash) return false;
		wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - path), L"dlssnr_dshow.dll");

		m_hDll = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (!m_hDll) return false;

		m_fnAttach     = (FnAttach)    GetProcAddress(m_hDll, "DlssNrZc_Attach");
		m_fnDetach     = (FnDetach)    GetProcAddress(m_hDll, "DlssNrZc_Detach");
		m_fnReleaseTex = (FnReleaseTex)GetProcAddress(m_hDll, "DlssNrZc_ReleaseTextures");
		m_fnConfigure  = (FnConfigure) GetProcAddress(m_hDll, "DlssNrZc_Configure");
		m_fnProcess    = (FnProcess)   GetProcAddress(m_hDll, "DlssNrZc_Process");
		m_fnStatus     = (FnStatus)    GetProcAddress(m_hDll, "DlssNrZc_Status");
		if (!m_fnAttach || !m_fnDetach || !m_fnReleaseTex || !m_fnConfigure || !m_fnProcess || !m_fnStatus) {
			m_hDll = nullptr;
			return false;
		}
		return true;
	}

	static bool CreateSharedTex(ID3D11Device* pDevice, UINT w, UINT h, DXGI_FORMAT fmt,
	                            bool allowUav, Tex2D_t& outTex, HANDLE* outHandle) {
		outTex.Release();
		*outHandle = nullptr;

		D3D11_TEXTURE2D_DESC desc = {};
		desc.Width            = w;
		desc.Height           = h;
		desc.MipLevels        = 1;
		desc.ArraySize        = 1;
		desc.Format           = fmt;
		desc.SampleDesc.Count = 1;
		desc.Usage            = D3D11_USAGE_DEFAULT;
		desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET |
		                        (allowUav ? D3D11_BIND_UNORDERED_ACCESS : 0u);
		desc.MiscFlags        = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;

		if (FAILED(pDevice->CreateTexture2D(&desc, nullptr, &outTex.pTexture)) || !outTex.pTexture) {
			return false;
		}
		outTex.pTexture->GetDesc(&outTex.desc);

		D3D11_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Format              = fmt;
		srv.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = 1;
		if (FAILED(pDevice->CreateShaderResourceView(outTex.pTexture, &srv, &outTex.pShaderResource))) {
			outTex.Release();
			return false;
		}

		CComPtr<IDXGIResource1> pRes1;
		if (FAILED(outTex.pTexture->QueryInterface(IID_PPV_ARGS(&pRes1))) ||
			FAILED(pRes1->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
			                                 nullptr, outHandle)) || !*outHandle) {
			outTex.Release();
			return false;
		}
		return true;
	}

	bool EnsureSharedTextures(ID3D11Device* pDevice, UINT w, UINT h, DXGI_FORMAT inFmt, DXGI_FORMAT outFmt) {
		ReleaseTextures();
		if (!CreateSharedTex(pDevice, w, h, inFmt,  false, m_TexIn,  &m_hInTex) ||
			!CreateSharedTex(pDevice, w, h, outFmt, true,  m_TexOut, &m_hOutTex)) {
			ReleaseTextures();
			return false;
		}
		return true;
	}

	HMODULE      m_hDll         = nullptr;
	bool         m_loadTried    = false;
	FnAttach     m_fnAttach     = nullptr;
	FnDetach     m_fnDetach     = nullptr;
	FnReleaseTex m_fnReleaseTex = nullptr;
	FnConfigure  m_fnConfigure  = nullptr;
	FnProcess    m_fnProcess    = nullptr;
	FnStatus     m_fnStatus     = nullptr;

	CComPtr<ID3D11Device5>        m_pDev5;
	CComPtr<ID3D11DeviceContext4> m_pCtx4;
	CComPtr<ID3D11Fence>          m_pFence;
	HANDLE                        m_hFence  = nullptr;
	HANDLE                        m_hInTex  = nullptr;
	HANDLE                        m_hOutTex = nullptr;
	Tex2D_t                       m_TexIn;
	Tex2D_t                       m_TexOut;
	uint64_t                      m_fenceVal     = 0;
	bool                          m_attached     = false;
	bool                          m_newFrame     = false;
	bool                          m_needReset    = true;
	bool                          m_hasValidOut  = false;
	int                           m_lastParamRev = -1;
};
