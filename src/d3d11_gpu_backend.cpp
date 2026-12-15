#include "d3d11_gpu_backend.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <d3dcompiler.h>
#if defined(__has_include)
#if __has_include(<d3d11_3.h>)
#include <d3d11_3.h>
#define AVOPS_HAVE_D3D11_3 1
#endif
#endif
#include <cstdlib>

namespace avopsui {
namespace {
// The shader core is stringized here exactly as the tests run it as C++.
#include "gpu_raster_core.hpp"

constexpr unsigned max_records=16384;    // size of the per-instance record ring (2 MiB)
constexpr unsigned pending_limit=1024;   // records queued before the core thread submits them

const char* const field_names[]={
#define AVOPS_NAME_X(name) #name,
	AVOPS_PRIM_FIELDS(AVOPS_NAME_X)
#undef AVOPS_NAME_X
};
static_assert(sizeof(field_names)/sizeof(field_names[0])==32,"GpuPrim has 32 fields");

std::string index_text(const char* prefix,unsigned k){return std::string(prefix)+std::to_string(k);}

// Builds the complete HLSL source. Records arrive as eight int4 per-instance vertex elements (PRIM0..7), are passed to the
// pixel shader unchanged as flat TEXCOORD0..7 and unpacked into `Prim` in both stages, in GpuPrim field order.
// `rov`: declare VRAM as a Rasterizer Ordered View (pixel shaders only). Vertex shaders and the resolve pass never need it.
std::string build_shader_source(bool rov){
	std::string s="struct Prim{";
	for(const char* name:field_names)s+=std::string("int ")+name+";";
	s+="};\n"
	   "Texture2D<uint> source:register(t0);\n";
	s+=rov?"RasterizerOrderedTexture2D<uint> vram:register(u1);\n":"RWTexture2D<uint> vram:register(u1);\n";
	s+=gpu_raster_core_hlsl;
	s+="\nPrim unpack_prim(";
	for(unsigned k=0;k<8;k++)s+=(k?",":"")+index_text("int4 i",k);
	s+="){Prim p;";
	for(unsigned f=0;f<32;f++){s+=std::string("p.")+field_names[f]+"=i"+std::to_string(f/4)+"."+"xyzw"[f%4]+";";}
	s+="return p;}\n";
	s+="struct VsIn{uint vid:SV_VertexID;";
	for(unsigned k=0;k<8;k++)s+=index_text("int4 i",k)+index_text(":PRIM",k)+";";
	s+="};\nstruct VsOut{float4 pos:SV_Position;";
	for(unsigned k=0;k<8;k++)s+=index_text("nointerpolation int4 d",k)+index_text(":TEXCOORD",k)+";";
	s+="nointerpolation uint color:TEXCOORD8;};\n";
	std::string unpack_in="unpack_prim(",unpack_out="unpack_prim(";
	for(unsigned k=0;k<8;k++){
		unpack_in+=(k?",":"")+index_text("v.i",k);
		unpack_out+=(k?",":"")+index_text("i.d",k);
	}
	unpack_in+=")";unpack_out+=")";
	s+="VsOut pass_through(VsIn v){VsOut o;o.pos=float4(0,0,0,1);o.color=0;";
	for(unsigned k=0;k<8;k++)s+=index_text("o.d",k)+"="+index_text("v.i",k)+";";
	s+="return o;}\n";
	// Viewport is 1024x512: x -> x/512-1, y -> 1-y/256.
	s+="VsOut vs_quad(VsIn v){\n"
	   " VsOut o=pass_through(v);Prim p="+unpack_in+";\n"
	   " float cx=(v.vid==1||v.vid==3||v.vid==4)?1.0:0.0;\n"
	   " float cy=(v.vid==2||v.vid==4||v.vid==5)?1.0:0.0;\n"
	   " float x=float(p.x0)+cx*float(p.x1-p.x0+1);\n"
	   " float y=float(p.y0)+cy*float(p.y1-p.y0+1);\n"
	   " o.pos=float4(x/512.0-1.0,1.0-y/256.0,0.0,1.0);\n"
	   " return o;}\n"
	   "VsOut vs_line(VsIn v){\n"
	   " VsOut o=pass_through(v);Prim p="+unpack_in+";\n"
	   " LinePoint lp=line_point(p,int(v.vid));\n"
	   " o.color=lp.color;\n"
	   " if(lp.valid!=0)o.pos=float4((float(lp.x)+0.5)/512.0-1.0,1.0-(float(lp.y)+0.5)/256.0,0.0,1.0);\n"
	   " else o.pos=float4(2.0,2.0,2.0,1.0);\n"
	   " return o;}\n"
	   "void ps_quad(VsOut i){Prim p="+unpack_out+";shade_prim(p,int(i.pos.x),int(i.pos.y));}\n"
	   "void ps_line(VsOut i){Prim p="+unpack_out+";shade_fragment(p,int(i.pos.x),int(i.pos.y),i.color,0);}\n"
	   "float4 vs_full(uint id:SV_VertexID):SV_Position{\n"
	   " float2 uv=float2((id<<1)&2,id&2);\n"
	   " return float4(uv*float2(2.0,-2.0)+float2(-1.0,1.0),0.0,1.0);}\n"
	   "cbuffer Resolve:register(b0){int4 view_a;int4 view_b;};\n"
	   "float4 ps_resolve(float4 pos:SV_Position):SV_Target{\n"
	   " uint rgb=resolve_pixel(view_a.x,view_a.y,view_a.z,view_a.w,int(pos.x),int(pos.y));\n"
	   " return float4(float((rgb>>16)&255)/255.0,float((rgb>>8)&255)/255.0,float(rgb&255)/255.0,1.0);}\n";
	return s;
}
}

D3D11GpuBackend::D3D11GpuBackend(){static_assert(max_ring_records==max_records,"ring size constants must agree");prims_.reserve(pending_limit+64);ops_.reserve(256);}

D3D11GpuBackend::~D3D11GpuBackend(){
	std::lock_guard<std::mutex> lock(mutex_);
	presenter_.reset();
	if(context_){context_->ClearState();context_->Flush();}
}

std::string D3D11GpuBackend::error() const{std::lock_guard<std::mutex> lock(error_mutex_);return error_;}

void D3D11GpuBackend::set_failed(const std::string& message){
	{std::lock_guard<std::mutex> lock(error_mutex_);if(error_.empty())error_=message;}
	failed_=true;
}

void D3D11GpuBackend::check_device(HRESULT hr,const char* what){
	if(SUCCEEDED(hr))return;
	char text[160];
	HRESULT reason=device_?device_->GetDeviceRemovedReason():S_OK;
	std::snprintf(text,sizeof text,"Direct3D 11: %s thất bại (HRESULT 0x%08lX, device removed reason 0x%08lX)",what,static_cast<unsigned long>(hr),static_cast<unsigned long>(reason));
	set_failed(text);
}

bool D3D11GpuBackend::compile(const std::string& source,const char* entry,const char* target,Com<ID3DBlob>& code,std::string& error){
	Com<ID3DBlob> messages;
	const HRESULT hr=D3DCompile(source.data(),source.size(),"avopsemu_gpu",nullptr,nullptr,entry,target,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&messages);
	if(SUCCEEDED(hr))return true;
	error=std::string("Không biên dịch được shader ")+entry+": ";
	if(messages)error.append(static_cast<const char*>(messages->GetBufferPointer()),messages->GetBufferSize());
	return false;
}

bool D3D11GpuBackend::initialize(std::string& error,bool allow_rov){
	std::lock_guard<std::mutex> lock(mutex_);
	auto fail=[&](HRESULT hr,const char* what){
		char text[200];std::snprintf(text,sizeof text,"%s (HRESULT 0x%08lX)",what,static_cast<unsigned long>(hr));error=text;return false;
	};
	// Hardware only: WARP would rasterize on the CPU, which is exactly what this mode must never do.
	// 11_1 first (ROV support is reported only by 11_1-class drivers); a runtime that does not know 11_1 answers E_INVALIDARG.
	const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
	D3D_FEATURE_LEVEL got{};
	HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,levels,2,D3D11_SDK_VERSION,&device_,&got,&context_);
	if(hr==E_INVALIDARG)hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,levels+1,1,D3D11_SDK_VERSION,&device_,&got,&context_);
	if(FAILED(hr))return fail(hr,"Không tạo được thiết bị Direct3D 11 phần cứng (cần GPU feature level 11_0)");
	D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R32_UINT,0};
	hr=device_->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof support);
	const UINT need=D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD|D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE;
	if(FAILED(hr)||(support.OutFormatSupport2&need)!=need)return fail(hr,"GPU không hỗ trợ đọc/ghi UAV R32_UINT");

	// Rasterizer Ordered Views (D3D11.3): optional. Without them, or when AVOPSEMU_D3D11_NO_ROV is set, batching keeps the
	// conservative rule "no overlapping writes inside one draw call" (the V73 behaviour).
	bool rov_supported=false;
#ifdef AVOPS_HAVE_D3D11_3
	if(allow_rov&&GetEnvironmentVariableA("AVOPSEMU_D3D11_NO_ROV",nullptr,0)==0){
		D3D11_FEATURE_DATA_D3D11_OPTIONS2 options2{};
		if(SUCCEEDED(device_->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2,&options2,sizeof options2))&&options2.ROVsSupported)rov_supported=true;
	}
#else
	(void)allow_rov;
#endif

	auto texture=[&](Com<ID3D11Texture2D>& t,DXGI_FORMAT format,unsigned w,unsigned h,D3D11_USAGE usage,UINT bind,UINT cpu){
		D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=1;d.ArraySize=1;d.Format=format;d.SampleDesc.Count=1;
		d.Usage=usage;d.BindFlags=bind;d.CPUAccessFlags=cpu;
		return device_->CreateTexture2D(&d,nullptr,&t);
	};
	hr=texture(vram_,DXGI_FORMAT_R32_UINT,1024,512,D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS,0);
	if(FAILED(hr))return fail(hr,"Không tạo được VRAM trên GPU");
	hr=texture(snapshot_,DXGI_FORMAT_R32_UINT,1024,512,D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0);
	if(FAILED(hr))return fail(hr,"Không tạo được texture snapshot");
	hr=texture(upload_,DXGI_FORMAT_R32_UINT,1024,512,D3D11_USAGE_DYNAMIC,D3D11_BIND_SHADER_RESOURCE,D3D11_CPU_ACCESS_WRITE);
	if(FAILED(hr))return fail(hr,"Không tạo được texture upload");
	hr=texture(readback_,DXGI_FORMAT_R32_UINT,1024,512,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ);
	if(FAILED(hr))return fail(hr,"Không tạo được texture readback");
	hr=texture(dummy_target_,DXGI_FORMAT_R8_UNORM,1024,512,D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0);
	if(FAILED(hr))return fail(hr,"Không tạo được render target giả");
	hr=device_->CreateUnorderedAccessView(vram_.Get(),nullptr,&vram_uav_);
	if(FAILED(hr))return fail(hr,"Không tạo được UAV VRAM");
	hr=device_->CreateShaderResourceView(snapshot_.Get(),nullptr,&snapshot_srv_);
	if(FAILED(hr))return fail(hr,"Không tạo được SRV snapshot");
	hr=device_->CreateShaderResourceView(upload_.Get(),nullptr,&upload_srv_);
	if(FAILED(hr))return fail(hr,"Không tạo được SRV upload");
	hr=device_->CreateRenderTargetView(dummy_target_.Get(),nullptr,&dummy_rtv_);
	if(FAILED(hr))return fail(hr,"Không tạo được RTV giả");

	D3D11_BUFFER_DESC ring{};
	ring.ByteWidth=max_records*sizeof(ps1::GpuPrim);ring.Usage=D3D11_USAGE_DYNAMIC;ring.BindFlags=D3D11_BIND_VERTEX_BUFFER;ring.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
	hr=device_->CreateBuffer(&ring,nullptr,&ring_);
	if(FAILED(hr))return fail(hr,"Không tạo được bộ đệm primitive");
	D3D11_BUFFER_DESC constants{};
	constants.ByteWidth=32;constants.Usage=D3D11_USAGE_DEFAULT;constants.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
	hr=device_->CreateBuffer(&constants,nullptr,&resolve_constants_);
	if(FAILED(hr))return fail(hr,"Không tạo được constant buffer");

	// Vertex shaders and the resolve pass never need ROV, so they always come from the plain-UAV source.
	const std::string source=build_shader_source(false);
	Com<ID3DBlob> vs_quad_code,code;
	if(!compile(source,"vs_quad","vs_5_0",vs_quad_code,error))return false;
	hr=device_->CreateVertexShader(vs_quad_code->GetBufferPointer(),vs_quad_code->GetBufferSize(),nullptr,&vs_quad_);
	if(FAILED(hr))return fail(hr,"CreateVertexShader vs_quad");
	if(!compile(source,"vs_line","vs_5_0",code,error))return false;
	hr=device_->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs_line_);
	if(FAILED(hr))return fail(hr,"CreateVertexShader vs_line");
	code.Reset();
	if(!compile(source,"vs_full","vs_5_0",code,error))return false;
	hr=device_->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs_full_);
	if(FAILED(hr))return fail(hr,"CreateVertexShader vs_full");
	code.Reset();
	if(!compile(source,"ps_resolve","ps_5_0",code,error))return false;
	hr=device_->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps_resolve_);
	if(FAILED(hr))return fail(hr,"CreatePixelShader ps_resolve");
	code.Reset();

	// Lines are always a draw call of their own (never batched), so they keep the plain UAV, like the resolve pass.
	if(!compile(source,"ps_line","ps_5_0",code,error))return false;
	hr=device_->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps_line_);
	if(FAILED(hr))return fail(hr,"CreatePixelShader ps_line");
	code.Reset();
	// Triangles/rectangles/fills/copies are batched, so only ps_quad has a ROV variant: ROV first; any failure (fxc rejects it,
	// the driver refuses it) falls back to the plain UAV and the conservative batching rule.
	auto make_quad_shader=[&](bool rov,std::string& why)->bool{
		const std::string text=rov?build_shader_source(true):source;
		Com<ID3DBlob> quad_code;
		Com<ID3D11PixelShader> quad;
		if(!compile(text,"ps_quad","ps_5_0",quad_code,why))return false;
		const HRESULT r=device_->CreatePixelShader(quad_code->GetBufferPointer(),quad_code->GetBufferSize(),nullptr,&quad);
		if(FAILED(r)){char t[96];std::snprintf(t,sizeof t,"CreatePixelShader ps_quad (HRESULT 0x%08lX)",static_cast<unsigned long>(r));why=t;return false;}
		ps_quad_=quad;return true;
	};
	rov_=false;
	std::string rov_why;
	if(rov_supported&&make_quad_shader(true,rov_why))rov_=true;
	else if(!make_quad_shader(false,error))return false;
	if(rov_supported&&!rov_)rov_fallback_reason_=rov_why; // kept for diagnostics: ROV was available but could not be used
	planner_.set_ordered_writes(rov_);

	D3D11_INPUT_ELEMENT_DESC elements[8];
	for(unsigned k=0;k<8;k++)elements[k]={"PRIM",k,DXGI_FORMAT_R32G32B32A32_SINT,0,k*16,D3D11_INPUT_PER_INSTANCE_DATA,1};
	hr=device_->CreateInputLayout(elements,8,vs_quad_code->GetBufferPointer(),vs_quad_code->GetBufferSize(),&layout_);
	if(FAILED(hr))return fail(hr,"CreateInputLayout");

	D3D11_BLEND_DESC blend{};
	blend.RenderTarget[0].BlendEnable=FALSE;blend.RenderTarget[0].SrcBlend=D3D11_BLEND_ONE;blend.RenderTarget[0].DestBlend=D3D11_BLEND_ZERO;
	blend.RenderTarget[0].BlendOp=D3D11_BLEND_OP_ADD;blend.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ZERO;
	blend.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;blend.RenderTarget[0].RenderTargetWriteMask=0; // the pixel shaders write VRAM through the UAV only
	hr=device_->CreateBlendState(&blend,&no_color_write_);
	if(FAILED(hr))return fail(hr,"CreateBlendState");
	D3D11_RASTERIZER_DESC raster{};
	raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=TRUE;
	hr=device_->CreateRasterizerState(&raster,&rasterizer_);
	if(FAILED(hr))return fail(hr,"CreateRasterizerState");

	const UINT zero[4]={0,0,0,0};
	context_->ClearUnorderedAccessViewUint(vram_uav_.Get(),zero);
	return true;
}

void D3D11GpuBackend::bind_draw_state(){
	ID3D11RenderTargetView* rtv=dummy_rtv_.Get();
	ID3D11UnorderedAccessView* uav=vram_uav_.Get();
	// UAV slots start after the render target slot, hence u1 in the shaders. The render target only gives the draw its size.
	context_->OMSetRenderTargetsAndUnorderedAccessViews(1,&rtv,nullptr,1,1,&uav,nullptr);
	const D3D11_VIEWPORT viewport{0.0f,0.0f,1024.0f,512.0f,0.0f,1.0f};
	context_->RSSetViewports(1,&viewport);
	context_->RSSetState(rasterizer_.Get());
	context_->OMSetBlendState(no_color_write_.Get(),nullptr,0xffffffffu);
	context_->IASetInputLayout(layout_.Get());
	ID3D11Buffer* vertex_buffer=ring_.Get();
	const UINT stride=sizeof(ps1::GpuPrim),offset=0;
	context_->IASetVertexBuffers(0,1,&vertex_buffer,&stride,&offset);
}

void D3D11GpuBackend::queue_quad(const ps1::GpuPrim& p,int source){
	if(prims_.size()>=max_records)execute_pending();
	const ps1::BatchRect write{p.x0,p.y0,p.x1,p.y1};
	// A different texture source, or a preceding line draw, always ends the batch. Otherwise the planner decides (RAW/WAR/WAW).
	if(ops_.empty()||ops_.back().line||ops_.back().source!=source)planner_.close();
	if(planner_.add(write,p))ops_.push_back({unsigned(prims_.size()),0,false,source});
	prims_.push_back(p);ops_.back().count++;
	if(prims_.size()>=pending_limit)execute_pending();
}

void D3D11GpuBackend::execute_pending(){
	if(ops_.empty())return;
	if(failed_){prims_.clear();ops_.clear();planner_.close();return;}
	const unsigned count=unsigned(prims_.size());
	D3D11_MAP mode=D3D11_MAP_WRITE_NO_OVERWRITE;
	if(ring_pos_+count>max_records){mode=D3D11_MAP_WRITE_DISCARD;ring_pos_=0;}
	D3D11_MAPPED_SUBRESOURCE mapped{};
	const HRESULT hr=context_->Map(ring_.Get(),0,mode,0,&mapped);
	if(FAILED(hr)){check_device(hr,"Map bộ đệm primitive");prims_.clear();ops_.clear();planner_.close();return;}
	std::memcpy(static_cast<unsigned char*>(mapped.pData)+size_t(ring_pos_)*sizeof(ps1::GpuPrim),prims_.data(),size_t(count)*sizeof(ps1::GpuPrim));
	context_->Unmap(ring_.Get(),0);
	bind_draw_state();
	int source=-1,shape=-1;
	for(const DrawOp& op:ops_){
		if(op.source!=source){
			ID3D11ShaderResourceView* view=op.source==1?snapshot_srv_.Get():(op.source==2?upload_srv_.Get():nullptr);
			context_->PSSetShaderResources(0,1,&view);source=op.source;
		}
		const int wanted=op.line?1:0;
		if(wanted!=shape){
			if(op.line){context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);context_->VSSetShader(vs_line_.Get(),nullptr,0);context_->PSSetShader(ps_line_.Get(),nullptr,0);}
			else{context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);context_->VSSetShader(vs_quad_.Get(),nullptr,0);context_->PSSetShader(ps_quad_.Get(),nullptr,0);}
			shape=wanted;
		}
		// StartInstanceLocation selects the first record: instance data is fetched at (start + instance) * stride.
		if(op.line)context_->DrawInstanced(op.count,1,0,ring_pos_+op.first);
		else context_->DrawInstanced(6,op.count,0,ring_pos_+op.first);
		draw_calls_.fetch_add(1,std::memory_order_relaxed);
	}
	ring_pos_+=count;
	prims_.clear();ops_.clear();planner_.close();
}

void D3D11GpuBackend::draw(const ps1::GpuPrim& prim){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_)return;
	queue_quad(prim,0);
}

void D3D11GpuBackend::draw_line(const ps1::GpuPrim& prim,unsigned points){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_||!points)return;
	if(prims_.size()>=max_records)execute_pending();
	ops_.push_back({unsigned(prims_.size()),points,true,0});
	prims_.push_back(prim);
	planner_.close();
	if(prims_.size()>=pending_limit)execute_pending();
}

void D3D11GpuBackend::fill(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t value){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_)return;
	ps1::GpuPrim base;
	base.ca=value;base.flags=int32_t(ps1::gpu_prim::kind_fill<<ps1::gpu_prim::kind_shift);
	ps1::for_wrapped_rects(x&1023,y&511,w,h,[&](unsigned rx,unsigned ry,unsigned rw,unsigned rh){
		ps1::GpuPrim p=base;p.x0=int(rx);p.y0=int(ry);p.x1=int(rx+rw-1);p.y1=int(ry+rh-1);queue_quad(p,0);
	});
}

void D3D11GpuBackend::upload(unsigned x,unsigned y,unsigned w,unsigned h,const uint16_t* pixels,bool check_mask,bool force_mask){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_||!w||!h)return;
	execute_pending(); // earlier draws may still read the staging texture
	D3D11_MAPPED_SUBRESOURCE mapped{};
	const HRESULT hr=context_->Map(upload_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped);
	if(FAILED(hr)){check_device(hr,"Map texture upload");return;}
	for(unsigned r=0;r<h;r++){
		auto* row=reinterpret_cast<uint32_t*>(static_cast<unsigned char*>(mapped.pData)+size_t(r)*mapped.RowPitch);
		for(unsigned c=0;c<w;c++)row[c]=pixels[size_t(r)*w+c];
	}
	context_->Unmap(upload_.Get(),0);
	ps1::GpuPrim base;
	base.ax=int(x&1023);base.ay=int(y&511);
	base.flags=int32_t((ps1::gpu_prim::kind_copy<<ps1::gpu_prim::kind_shift)|(check_mask?ps1::gpu_prim::check_mask:0u)|(force_mask?ps1::gpu_prim::force_mask:0u));
	ps1::for_wrapped_rects(x&1023,y&511,w,h,[&](unsigned rx,unsigned ry,unsigned rw,unsigned rh){
		ps1::GpuPrim p=base;p.x0=int(rx);p.y0=int(ry);p.x1=int(rx+rw-1);p.y1=int(ry+rh-1);queue_quad(p,2);
	});
	execute_pending();
}

void D3D11GpuBackend::copy(unsigned sx,unsigned sy,unsigned dx,unsigned dy,unsigned w,unsigned h,bool check_mask,bool force_mask){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_||!w||!h)return;
	execute_pending();
	// Snapshot the source first, so overlapping rectangles copy as if read out completely before being written.
	ps1::for_wrapped_rects(sx&1023,sy&511,w,h,[&](unsigned rx,unsigned ry,unsigned rw,unsigned rh){
		const D3D11_BOX box{rx,ry,0,rx+rw,ry+rh,1};
		context_->CopySubresourceRegion(snapshot_.Get(),0,rx,ry,0,vram_.Get(),0,&box);
	});
	ps1::GpuPrim base;
	base.ax=int(dx&1023);base.ay=int(dy&511);base.bx=int(sx&1023);base.by=int(sy&511);
	base.flags=int32_t((ps1::gpu_prim::kind_copy<<ps1::gpu_prim::kind_shift)|(check_mask?ps1::gpu_prim::check_mask:0u)|(force_mask?ps1::gpu_prim::force_mask:0u));
	ps1::for_wrapped_rects(dx&1023,dy&511,w,h,[&](unsigned rx,unsigned ry,unsigned rw,unsigned rh){
		ps1::GpuPrim p=base;p.x0=int(rx);p.y0=int(ry);p.x1=int(rx+rw-1);p.y1=int(ry+rh-1);queue_quad(p,1);
	});
	execute_pending();
}

void D3D11GpuBackend::read(unsigned x,unsigned y,unsigned w,unsigned h,uint16_t* out){
	std::lock_guard<std::mutex> lock(mutex_);
	const size_t total=size_t(w)*h;
	if(failed_||!total){if(total)std::memset(out,0,total*sizeof(uint16_t));return;}
	execute_pending();
	x&=1023;y&=511;
	ps1::for_wrapped_rects(x,y,w,h,[&](unsigned rx,unsigned ry,unsigned rw,unsigned rh){
		const D3D11_BOX box{rx,ry,0,rx+rw,ry+rh,1};
		context_->CopySubresourceRegion(readback_.Get(),0,rx,ry,0,vram_.Get(),0,&box);
	});
	D3D11_MAPPED_SUBRESOURCE mapped{};
	const HRESULT hr=context_->Map(readback_.Get(),0,D3D11_MAP_READ,0,&mapped); // waits for the GPU
	if(FAILED(hr)){check_device(hr,"Map readback VRAM");std::memset(out,0,total*sizeof(uint16_t));return;}
	for(unsigned r=0;r<h;r++){
		const auto* row=reinterpret_cast<const uint32_t*>(static_cast<const unsigned char*>(mapped.pData)+size_t((y+r)&511)*mapped.RowPitch);
		for(unsigned c=0;c<w;c++)out[size_t(r)*w+c]=uint16_t(row[(x+c)&1023]);
	}
	context_->Unmap(readback_.Get(),0);
}

void D3D11GpuBackend::flush(){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_)return;
	execute_pending();
	context_->Flush();
}

bool D3D11GpuBackend::ensure_display(unsigned width,unsigned height){
	if(display_&&width==display_width_&&height==display_height_)return true;
	display_srv_.Reset();display_rtv_.Reset();display_.Reset();
	D3D11_TEXTURE2D_DESC d{};
	d.Width=width;d.Height=height;d.MipLevels=1;d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;
	d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
	HRESULT hr=device_->CreateTexture2D(&d,nullptr,&display_);
	if(SUCCEEDED(hr))hr=device_->CreateRenderTargetView(display_.Get(),nullptr,&display_rtv_);
	if(SUCCEEDED(hr))hr=device_->CreateShaderResourceView(display_.Get(),nullptr,&display_srv_);
	if(FAILED(hr)){check_device(hr,"Tạo texture hiển thị");return false;}
	display_width_=width;display_height_=height;
	return true;
}

bool D3D11GpuBackend::present(HWND window,const ps1::DisplayView& view,const RECT& destination,const PresentOptions& options){
	std::lock_guard<std::mutex> lock(mutex_);
	if(failed_||!device_)return false;
	const unsigned width=std::clamp(view.width,1u,1024u),height=std::clamp(view.height,1u,512u);
	execute_pending();
	if(!ensure_display(width,height))return false;
	// Scan-out on the GPU: 15-bit or 24-bit VRAM area -> RGB texture. VRAM is read through its UAV (u1) next to the render target.
	const int values[8]={int(view.x&1023),int(view.y&511),view.rgb24?1:0,view.disabled?1:0,0,0,0,0};
	context_->UpdateSubresource(resolve_constants_.Get(),0,nullptr,values,0,0);
	ID3D11RenderTargetView* rtv=display_rtv_.Get();
	ID3D11UnorderedAccessView* uav=vram_uav_.Get();
	context_->OMSetRenderTargetsAndUnorderedAccessViews(1,&rtv,nullptr,1,1,&uav,nullptr);
	const D3D11_VIEWPORT viewport{0.0f,0.0f,float(width),float(height),0.0f,1.0f};
	context_->RSSetViewports(1,&viewport);
	context_->RSSetState(rasterizer_.Get());
	context_->OMSetBlendState(nullptr,nullptr,0xffffffffu);
	context_->IASetInputLayout(nullptr);
	context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context_->VSSetShader(vs_full_.Get(),nullptr,0);
	context_->PSSetShader(ps_resolve_.Get(),nullptr,0);
	ID3D11Buffer* constants=resolve_constants_.Get();
	context_->PSSetConstantBuffers(0,1,&constants);
	context_->Draw(3,0);
	draw_calls_.fetch_add(1,std::memory_order_relaxed);
	const bool shown=presenter_.present_shared(window,device_.Get(),context_.Get(),display_srv_.Get(),width,height,destination,options);
	if(!shown&&presenter_.failed())set_failed("Direct3D 11: không hiển thị được khung hình (swap chain lỗi liên tiếp)");
	return shown;
}

}
