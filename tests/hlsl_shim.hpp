#pragma once
// Just enough HLSL vocabulary to compile src/gpu_raster_core.hpp as C++ and run it on the CPU.
#include <cstdint>
#include <cstdlib>
#include <vector>
typedef unsigned int uint;
struct uint2{uint x,y;uint2(uint a,uint b):x(a),y(b){}};
struct int3{int x,y,z;int3(int a,int b,int c):x(a),y(b),z(c){}};
template<class T> struct RWTexture2D{std::vector<T>* data=nullptr;uint width=1024;T& operator[](uint2 p){return (*data)[std::size_t(p.y)*width+p.x];}};
template<class T> struct Texture2D{const std::vector<T>* data=nullptr;uint width=1024;T Load(int3 p)const{return (*data)[std::size_t(p.y)*width+std::size_t(p.x)];}};
inline int min(int a,int b){return a<b?a:b;}
inline int max(int a,int b){return a>b?a:b;}
inline int clamp(int v,int lo,int hi){return v<lo?lo:(v>hi?hi:v);}
