#pragma once
// The ABI here is specific to the Win64 UE 5.4.4-1060000 release (Steam build 27221829).
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <atomic>
#include <array>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <algorithm>

namespace abf {
using byte=unsigned char;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
inline byte* const base = reinterpret_cast<byte*>(GetModuleHandleW(nullptr));
template<class T> T& field(void* object, size_t off) {
    return *reinterpret_cast<T*>(static_cast<byte*>(object)+off);
}
template<class T> T global(size_t off){ return field<T>(base,off); }
struct Rect { int l,t,r,b; int width()const{return r-l;} int height()const{return b-t;} };
struct Lab {
    fs::path bin, log, path, ini;
    bool active = false, limited = false;
    int option(const wchar_t* key,int fallback)const{
        return GetPrivateProfileIntW(L"Graphics",key,fallback,ini.c_str());
    }
};
inline Lab lab;
inline std::mutex logMutex;
inline void log(const char* fmt,...) {
    std::lock_guard<std::mutex> guard(logMutex);
    FILE* fp=nullptr; _wfopen_s(&fp,lab.log.c_str(),L"ab"); if(!fp)return;
    fprintf(fp,"%llu ",GetTickCount64());
    va_list args;va_start(args,fmt);vfprintf(fp,fmt,args);va_end(args);fputc('\n',fp);fclose(fp);
}
inline ID3D12Device* device=nullptr;
inline ID3D12CommandQueue* queue=nullptr;
inline IDXGISwapChain3* swap=nullptr;
inline HWND window=nullptr;
inline void* engineDevice=nullptr;
inline std::atomic<uint32_t> tickId{0}, presentId{0}, taaId{0};
inline bool console(const wchar_t* cmd){
    void* mgr=global<void*>(0x089F37E0);
    auto output=reinterpret_cast<void*(*)()>(base+0x01071AD0)();
    if(!mgr||!output)return false;
    return reinterpret_cast<bool(*)(void*,const wchar_t*,void*,void*)>(base+0x00F64380)(mgr,cmd,output,nullptr);
}
inline bool matchesBuild() {
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    auto dir=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    auto* debug=reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base+dir.VirtualAddress);
    constexpr byte signature[]={0x52,0x53,0x44,0x53,0x0b,0x70,0xfa,0x91,0x76,0x19,0x23,0xd9,
                               0xa4,0xee,0x07,0x4b,0x27,0x37,0x8d,0xdb,1,0,0,0};
    for(unsigned i=0;i<dir.Size/sizeof(*debug);++i)
        if(debug[i].Type==IMAGE_DEBUG_TYPE_CODEVIEW && debug[i].SizeOfData>=sizeof(signature) &&
           !std::memcmp(base+debug[i].AddressOfRawData,signature,sizeof(signature)))return true;
    return false;
}
}
