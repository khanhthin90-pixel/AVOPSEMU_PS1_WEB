#pragma once
#include <cstdint>
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

namespace avopsui {

// Experimental: uploads the software-rendered PS1 frame to a texture and lets
// the GPU scale it. PS1 primitives are still rasterized on the CPU.
// All calls must come from the thread that owns the window.
struct PresentOptions {unsigned filter=0;bool scanlines=false;};

class D3D11Presenter {
public:
	// False means nothing was presented and the caller should draw with GDI.
	bool present(HWND window,const uint32_t* pixels,unsigned width,unsigned height,const RECT& destination,const PresentOptions& options);
	// GPU-only rendering: the frame is already a texture on `device`/`context` (owned by the caller, who must also serialize
	// every use of that context). Scales it into the window like present() does, without uploading anything.
	bool present_shared(HWND window,ID3D11Device* device,ID3D11DeviceContext* context,ID3D11ShaderResourceView* frame,unsigned width,unsigned height,const RECT& destination,const PresentOptions& options);
	// Releases all device objects and clears the failure state.
	void reset();
	bool failed() const {return failures_>=max_failures;}
	HRESULT last_error() const {return error_;}

private:
	static constexpr unsigned max_failures=3;
	bool create_device(HWND window);
	bool adopt_device(HWND window,ID3D11Device* device,ID3D11DeviceContext* context);
	bool create_pipeline();
	bool present_view(HWND window,ID3D11ShaderResourceView* frame,unsigned width,unsigned height,const RECT& destination,const PresentOptions& options);
	bool resize(unsigned width,unsigned height);
	bool upload(const uint32_t* pixels,unsigned width,unsigned height);
	bool fail(HRESULT result);
	void release();

	template<class T> using Com=Microsoft::WRL::ComPtr<T>;
	Com<ID3D11Device> device_;
	Com<ID3D11DeviceContext> context_;
	Com<IDXGISwapChain> chain_;
	Com<ID3D11RenderTargetView> target_;
	Com<ID3D11VertexShader> vertex_;
	Com<ID3D11PixelShader> pixel_;
	Com<ID3D11SamplerState> sampler_;
	Com<ID3D11Buffer> constants_;
	Com<ID3D11Texture2D> texture_;
	Com<ID3D11ShaderResourceView> view_;
	HWND window_=nullptr;
	unsigned back_width_=0,back_height_=0,texture_width_=0,texture_height_=0,failures_=0;
	HRESULT error_=S_OK;
};

}
