#pragma once
#include "gpu_backend.hpp"
#include "gpu_batch_plan.hpp"
#include "display.hpp"
#include "d3d11_presenter.hpp"
#include <atomic>
#include <cstdint>
#include <d3d11.h>
#include <mutex>
#include <string>
#include <vector>
#include <wrl/client.h>

namespace avopsui {

// 100% GPU PS1 rendering on Direct3D 11 (feature level 11_0). Nothing is rasterized on the CPU:
//  * VRAM is a 1024x512 R32_UINT texture on the GPU (one uint per 15-bit pixel + mask bit), bound as an unordered access view.
//  * Every triangle, rectangle and line is drawn by pixel shaders that run the PS1 rules per pixel (edge test, Gouraud,
//    texture window, CLUT, dither, semi-transparency, mask bit) with the exact arithmetic of the software rasterizer
//    (src/gpu_raster_core.hpp, verified against it by tests/gpu_backend_equivalence_tests.cpp).
//  * Uploads, fills and VRAM-to-VRAM copies are shader passes too. The CPU only reads VRAM back for GP0(C0h) and debug dumps.
//  * Presenting resolves the display area (15/24-bit) from VRAM on the GPU and scales it into the window.
// UAV accesses are unordered inside a single draw call, so primitives are batched into one draw only while no read-after-write,
// write-after-read or (without ROV) write-after-write hazard exists between them (src/gpu_batch_plan.hpp); a hazard starts a new
// draw call, which Direct3D orders. With Rasterizer Ordered Views (D3D11.3, optional) overlapping writes may share a draw call.
// Threading: the core thread calls the GpuBackend methods, the UI thread calls present(). One mutex guards the device context.
// There is deliberately no WARP/CPU fallback: if no hardware Direct3D 11 device exists, initialize() fails.
class D3D11GpuBackend final:public ps1::GpuBackend {
public:
	D3D11GpuBackend();
	~D3D11GpuBackend() override;
	D3D11GpuBackend(const D3D11GpuBackend&)=delete;
	D3D11GpuBackend& operator=(const D3D11GpuBackend&)=delete;

	// Creates the device, shaders and VRAM. On failure `error` explains why and the object stays unusable.
	// `allow_rov=false` (or env AVOPSEMU_D3D11_NO_ROV) forces the conservative batching path used before V74.
	bool initialize(std::string& error,bool allow_rov=true);

	void draw(const ps1::GpuPrim& prim) override;
	void draw_line(const ps1::GpuPrim& prim,unsigned points) override;
	void fill(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t value) override;
	void upload(unsigned x,unsigned y,unsigned w,unsigned h,const uint16_t* pixels,bool check_mask,bool force_mask) override;
	void copy(unsigned sx,unsigned sy,unsigned dx,unsigned dy,unsigned w,unsigned h,bool check_mask,bool force_mask) override;
	void read(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t* out) override;
	void flush() override;

	// UI thread. Draws what is queued, resolves the visible VRAM area and scales it into `destination` of `window`.
	bool present(HWND window,const ps1::DisplayView& view,const RECT& destination,const PresentOptions& options);
	bool failed() const {return failed_.load();}
	std::string error() const;
	// Number of draw calls issued so far (statistics).
	uint64_t draw_calls() const {return draw_calls_.load(std::memory_order_relaxed);}
	// True when VRAM is accessed through a Rasterizer Ordered View and overlapping writes share a draw call.
	bool rov_enabled() const {return rov_;}
	// Non-empty when ROV was supported by the device but its shaders could not be created (the plain path is in use).
	std::string rov_fallback_reason() const {return rov_fallback_reason_;}

private:
	static constexpr unsigned max_ring_records=16384;
	struct DrawOp {unsigned first,count;bool line;int source;}; // first: index into prims_; source: 0 none, 1 VRAM snapshot, 2 upload staging
	template<class T> using Com=Microsoft::WRL::ComPtr<T>;

	bool compile(const std::string& source,const char* entry,const char* target,Com<ID3DBlob>& code,std::string& error);
	void queue_quad(const ps1::GpuPrim& prim,int source);
	void execute_pending();
	void bind_draw_state();
	bool ensure_display(unsigned width,unsigned height);
	void set_failed(const std::string& message);
	void check_device(HRESULT hr,const char* what);

	mutable std::mutex mutex_;
	mutable std::mutex error_mutex_;
	std::atomic<bool> failed_{false};
	std::atomic<uint64_t> draw_calls_{0};
	std::string error_;

	Com<ID3D11Device> device_;
	Com<ID3D11DeviceContext> context_;
	Com<ID3D11Texture2D> vram_,snapshot_,upload_,readback_,dummy_target_,display_;
	Com<ID3D11UnorderedAccessView> vram_uav_;
	Com<ID3D11ShaderResourceView> snapshot_srv_,upload_srv_,display_srv_;
	Com<ID3D11RenderTargetView> dummy_rtv_,display_rtv_;
	Com<ID3D11Buffer> ring_,resolve_constants_; // ring_: per-instance primitive records (vertex buffer)
	Com<ID3D11InputLayout> layout_;
	Com<ID3D11VertexShader> vs_quad_,vs_line_,vs_full_;
	Com<ID3D11PixelShader> ps_quad_,ps_line_,ps_resolve_;
	Com<ID3D11BlendState> no_color_write_;
	Com<ID3D11RasterizerState> rasterizer_;
	unsigned display_width_=0,display_height_=0,ring_pos_=max_ring_records; // first submit maps with DISCARD

	std::vector<ps1::GpuPrim> prims_;
	std::vector<DrawOp> ops_;
	ps1::GpuBatchPlanner planner_;
	bool rov_=false;
	std::string rov_fallback_reason_;
	D3D11Presenter presenter_;
};

}
