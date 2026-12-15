#include "d3d11_presenter.hpp"
#include <cstring>
#include <d3dcompiler.h>

namespace avopsui {
namespace {
// One oversized triangle covers the viewport, so no vertex buffer is needed.
constexpr char shader_source[]=R"(
Texture2D frame:register(t0);
SamplerState linear_sampler:register(s0);
cbuffer Settings:register(b0){float2 source_size;float2 prescale;float filter_mode;float scanline;float footprint;float unused;};
// Total length of the dark half-lines between 0 and t (t is in source lines).
float dark_length(float t){return floor(t)*0.5+max(frac(t)-0.5,0);}
struct Out{float4 position:SV_Position;float2 uv:TEXCOORD0;};
Out vs(uint id:SV_VertexID){
	Out o;
	o.uv=float2((id<<1)&2,id&2);
	o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);
	return o;
}
float4 ps(Out i):SV_Target{
	float2 texel=i.uv*source_size;
	float2 uv=i.uv;
	if(filter_mode<0.5){
		uv=(floor(texel)+0.5)/source_size;
	}else if(filter_mode<1.5){
		// Sharp bilinear (public-domain method by TheMaister / rsn8887):
		// blend only in a narrow band at the edge of each source pixel.
		float2 range=0.5-0.5/prescale;
		float2 center=frac(texel)-0.5;
		float2 f=(center-clamp(center,-range,range))*prescale+0.5;
		uv=(floor(texel)+f)/source_size;
	}
	float3 color=frame.Sample(linear_sampler,uv).rgb;
	// Average over the host pixel, so non-integer scales do not give uneven bands.
	float dark=(dark_length(texel.y+footprint*0.5)-dark_length(texel.y-footprint*0.5))/footprint;
	color*=1-scanline*dark;
	return float4(color,1);
}
)";
}

void D3D11Presenter::release(){
	if(context_){context_->ClearState();context_->Flush();}
	view_.Reset();texture_.Reset();constants_.Reset();sampler_.Reset();pixel_.Reset();vertex_.Reset();
	target_.Reset();chain_.Reset();context_.Reset();device_.Reset();
	window_=nullptr;back_width_=back_height_=texture_width_=texture_height_=0;
}

void D3D11Presenter::reset(){release();failures_=0;error_=S_OK;}

bool D3D11Presenter::fail(HRESULT result){
	error_=result;++failures_;release();return false;
}

bool D3D11Presenter::create_device(HWND window){
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count=1;
	desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount=1;
	desc.OutputWindow=window;
	desc.Windowed=TRUE;
	// Blt model on purpose: a flip-model chain would stop GDI from drawing to
	// this window, which the welcome screen and the GDI fallback both need.
	desc.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
	HRESULT hr=D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
		D3D11_SDK_VERSION,&desc,&chain_,&device_,nullptr,&context_);
	if(FAILED(hr))return fail(hr);
	window_=window;

	Com<IDXGIFactory> factory;
	if(SUCCEEDED(chain_->GetParent(__uuidof(IDXGIFactory),reinterpret_cast<void**>(factory.GetAddressOf()))))
		factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER);
	return create_pipeline();
}

bool D3D11Presenter::adopt_device(HWND window,ID3D11Device* device,ID3D11DeviceContext* context){
	device_=device;context_=context;
	Com<IDXGIDevice> dxgi_device;Com<IDXGIAdapter> adapter;Com<IDXGIFactory> factory;
	HRESULT hr=device->QueryInterface(__uuidof(IDXGIDevice),reinterpret_cast<void**>(dxgi_device.GetAddressOf()));
	if(FAILED(hr))return fail(hr);
	hr=dxgi_device->GetAdapter(&adapter);
	if(FAILED(hr))return fail(hr);
	hr=adapter->GetParent(__uuidof(IDXGIFactory),reinterpret_cast<void**>(factory.GetAddressOf()));
	if(FAILED(hr))return fail(hr);
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count=1;
	desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount=1;
	desc.OutputWindow=window;
	desc.Windowed=TRUE;
	desc.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
	hr=factory->CreateSwapChain(device,&desc,&chain_);
	if(FAILED(hr))return fail(hr);
	window_=window;
	factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER);
	return create_pipeline();
}

bool D3D11Presenter::create_pipeline(){
	HRESULT hr;
	Com<ID3DBlob> code;
	hr=D3DCompile(shader_source,sizeof(shader_source)-1,nullptr,nullptr,nullptr,"vs","vs_4_0",0,0,&code,nullptr);
	if(FAILED(hr))return fail(hr);
	hr=device_->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vertex_);
	if(FAILED(hr))return fail(hr);
	code.Reset();
	hr=D3DCompile(shader_source,sizeof(shader_source)-1,nullptr,nullptr,nullptr,"ps","ps_4_0",0,0,&code,nullptr);
	if(FAILED(hr))return fail(hr);
	hr=device_->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&pixel_);
	if(FAILED(hr))return fail(hr);

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR; // nearest is done in the shader
	sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.MaxLOD=D3D11_FLOAT32_MAX;
	hr=device_->CreateSamplerState(&sampler,&sampler_);
	if(FAILED(hr))return fail(hr);
	D3D11_BUFFER_DESC buffer{};
	buffer.ByteWidth=32; // eight floats, matches cbuffer Settings
	buffer.Usage=D3D11_USAGE_DEFAULT;
	buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
	hr=device_->CreateBuffer(&buffer,nullptr,&constants_);
	return FAILED(hr)?fail(hr):true;
}

bool D3D11Presenter::resize(unsigned width,unsigned height){
	if(target_&&width==back_width_&&height==back_height_)return true;
	context_->OMSetRenderTargets(0,nullptr,nullptr);
	target_.Reset(); // every back-buffer reference must go before ResizeBuffers
	HRESULT hr=chain_->ResizeBuffers(0,width,height,DXGI_FORMAT_UNKNOWN,0);
	if(FAILED(hr))return fail(hr);
	Com<ID3D11Texture2D> back;
	hr=chain_->GetBuffer(0,__uuidof(ID3D11Texture2D),reinterpret_cast<void**>(back.GetAddressOf()));
	if(FAILED(hr))return fail(hr);
	hr=device_->CreateRenderTargetView(back.Get(),nullptr,&target_);
	if(FAILED(hr))return fail(hr);
	back_width_=width;back_height_=height;
	return true;
}

bool D3D11Presenter::upload(const uint32_t* pixels,unsigned width,unsigned height){
	if(!texture_||width!=texture_width_||height!=texture_height_){
		view_.Reset();texture_.Reset();
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width=width;desc.Height=height;desc.MipLevels=1;desc.ArraySize=1;
		desc.Format=DXGI_FORMAT_B8G8R8X8_UNORM; // matches 0x00RRGGBB
		desc.SampleDesc.Count=1;
		desc.Usage=D3D11_USAGE_DYNAMIC;
		desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
		desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
		HRESULT hr=device_->CreateTexture2D(&desc,nullptr,&texture_);
		if(FAILED(hr))return fail(hr);
		hr=device_->CreateShaderResourceView(texture_.Get(),nullptr,&view_);
		if(FAILED(hr))return fail(hr);
		texture_width_=width;texture_height_=height;
	}
	D3D11_MAPPED_SUBRESOURCE mapped{};
	const HRESULT hr=context_->Map(texture_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped);
	if(FAILED(hr))return fail(hr);
	for(unsigned y=0;y<height;y++)
		std::memcpy(static_cast<unsigned char*>(mapped.pData)+std::size_t(y)*mapped.RowPitch,
			pixels+std::size_t(y)*width,std::size_t(width)*sizeof(uint32_t));
	context_->Unmap(texture_.Get(),0);
	return true;
}

bool D3D11Presenter::present(HWND window,const uint32_t* pixels,unsigned width,unsigned height,const RECT& destination,const PresentOptions& options){
	if(failed()||!pixels||!width||!height)return false;
	RECT client{};
	if(!GetClientRect(window,&client)||client.right<=0||client.bottom<=0)return false;
	if(window_&&window_!=window)release();
	if(!device_&&!create_device(window))return false;
	if(!resize(unsigned(client.right),unsigned(client.bottom)))return false;
	if(!upload(pixels,width,height))return false;
	return present_view(window,view_.Get(),width,height,destination,options);
}

bool D3D11Presenter::present_shared(HWND window,ID3D11Device* device,ID3D11DeviceContext* context,ID3D11ShaderResourceView* frame,unsigned width,unsigned height,const RECT& destination,const PresentOptions& options){
	if(failed()||!device||!context||!frame||!width||!height)return false;
	RECT client{};
	if(!GetClientRect(window,&client)||client.right<=0||client.bottom<=0)return false;
	if(device_.Get()!=device||(window_&&window_!=window))release();
	if(!device_&&!adopt_device(window,device,context))return false;
	if(!resize(unsigned(client.right),unsigned(client.bottom)))return false;
	return present_view(window,frame,width,height,destination,options);
}

bool D3D11Presenter::present_view(HWND window,ID3D11ShaderResourceView* frame,unsigned width,unsigned height,const RECT& destination,const PresentOptions& options){
	(void)window;
	const float black[4]={0,0,0,1};
	context_->OMSetRenderTargets(1,target_.GetAddressOf(),nullptr);
	context_->ClearRenderTargetView(target_.Get(),black);
	D3D11_VIEWPORT viewport{};
	viewport.TopLeftX=float(destination.left);viewport.TopLeftY=float(destination.top);
	viewport.Width=float(destination.right-destination.left);viewport.Height=float(destination.bottom-destination.top);
	viewport.MaxDepth=1;
	context_->RSSetViewports(1,&viewport);
	const unsigned scale_x=unsigned(viewport.Width)/width,scale_y=unsigned(viewport.Height)/height;
	const float values[8]={
		float(width),float(height),float(scale_x?scale_x:1),float(scale_y?scale_y:1),
		float(options.filter),
		// Only for low-resolution pictures: 480-line screens have no visible gaps on a CRT.
		options.scanlines&&height<=288&&scale_y>=2?0.35f:0.0f,
		float(height)/(viewport.Height>1?viewport.Height:1),0};
	context_->UpdateSubresource(constants_.Get(),0,nullptr,values,0,0);
	context_->PSSetConstantBuffers(0,1,constants_.GetAddressOf());
	context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context_->VSSetShader(vertex_.Get(),nullptr,0);
	context_->PSSetShader(pixel_.Get(),nullptr,0);
	context_->PSSetShaderResources(0,1,&frame);
	context_->PSSetSamplers(0,1,sampler_.GetAddressOf());
	context_->Draw(3,0);
	ID3D11ShaderResourceView* none=nullptr; // the frame may be a texture the renderer binds as an unordered access view next
	context_->PSSetShaderResources(0,1,&none);

	// Interval 0: never block the UI thread waiting for vertical sync.
	const HRESULT hr=chain_->Present(0,0);
	if(FAILED(hr))return fail(hr); // includes device removed/reset; retried next frame
	failures_=0;
	return true;
}

}
