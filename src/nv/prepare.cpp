#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "prepare.h"
#include <wrl/client.h>
#include <d3dcompiler.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace abf::nv {
using Microsoft::WRL::ComPtr;

namespace {
constexpr char Decode[] = R"(
cbuffer View : register(b0) {
    row_major float4x4 clipToPrev;
    uint2 origin;
    uint2 size;
};
Texture2D<float> deviceZ : register(t0);
Texture2D<float4> encodedMotion : register(t1);
RWTexture2D<float> outZ : register(u0);
RWTexture2D<float2> outMotion : register(u1);

[numthreads(8,8,1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint2 p=tid.xy;
    if (any(p>=size)) return;
    uint2 src=p+origin;
    float z=deviceZ.Load(int3(src,0));
    float2 packed=encodedMotion.Load(int3(src,0)).xy;
    // UE stores current minus previous in NDC, with Y pointing up.
    // Zero X marks a clear value, including a null D3D12 SRV in camera-only mode.
    float2 delta;
    if (packed.x>0.0) {
        // The SM5 passes c4b91255 and 4708b2c3 in ABF build 27221829
        // read signed sqrt(2*abs(NDC)) after unpacking UNORM.
        // Invert that companding only for authored motion. Camera reprojection
        // below is already linear. Treating q as NDC amplifies subpixel motion.
        float2 q=(packed-(32767.0/65535.0))*(2.0/0.499);
        delta=0.5*q*abs(q);
    } else {
        // The viewport can be smaller than the pooled scene texture.
        float2 uv=(float2(p)+0.5)/float2(size);
        float2 screen=uv*float2(2.,-2.)+float2(-1.,1.);
        float4 prev=mul(float4(screen,z,1.),clipToPrev);
        delta=(prev.w>1e-6) ? screen-prev.xy/prev.w : float2(0.,0.);
    }
    // Preserve raw device depth and supply previous UV minus current UV.
    outZ[p]=z;
    outMotion[p]=clamp(delta*float2(-0.5,0.5),-1.,1.);
}
)";
struct Input {
    float clipToPrev[16];
    uint32_t x,y,width,height;
};
static_assert(sizeof(Input)==20*sizeof(uint32_t));

DXGI_FORMAT depthSrv(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_R16_UNORM: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
DXGI_FORMAT velocitySrv(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_UNORM: return DXGI_FORMAT_R16G16B16A16_UNORM;
    case DXGI_FORMAT_R16G16_TYPELESS:
    case DXGI_FORMAT_R16G16_UNORM: return DXGI_FORMAT_R16G16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
bool usable(const D3D12_RESOURCE_DESC& d, const Input& p) {
    return d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.SampleDesc.Count==1 &&
           (d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)==0 && d.DepthOrArraySize==1 &&
           uint64_t(p.x)+p.width<=d.Width && uint64_t(p.y)+p.height<=d.Height;
}
constexpr auto Read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto Write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
using Image=ComPtr<ID3D12Resource>;
struct Outputs {
    Image depth, velocity;
    uint32_t width=0,height=0;
    bool init(ID3D12Device* device, uint32_t w, uint32_t h) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=w;
        d.Height=h;
        d.MipLevels=d.DepthOrArraySize=1;
        d.SampleDesc.Count=1;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        d.Format=DXGI_FORMAT_R32_FLOAT;
        if (FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,Write,nullptr,
                                                   IID_PPV_ARGS(&depth)))) return false;
        d.Format=DXGI_FORMAT_R16G16_FLOAT;
        if (FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,Write,nullptr,
                                                  IID_PPV_ARGS(&velocity)))) return false;
        depth->SetName(L"ABF DeviceZ");
        velocity->SetName(L"ABF UV Motion");
        width=w; height=h;
        return true;
    }
    void transition(ID3D12GraphicsCommandList* cl,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barriers[2]{};
        barriers[0].Transition={depth.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
        barriers[1].Transition={velocity.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
        cl->ResourceBarrier(2,barriers);
    }
};
struct Slot {
    uint64_t id=0, fenceValue=0;
    Image inputDepth, inputVelocity;
    Outputs output;
};
}

struct Prepare::Impl {
    std::mutex lock;
    std::atomic<const char*> lastError{""};
    std::atomic<uint64_t> lastTicket{};
    uint64_t nextFence=1;
    std::array<Slot,16> slots{};
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12DescriptorHeap> descriptors;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12CommandQueue> queue;
    Outputs output{};
    UINT stride=0;
    bool fail(const char* msg) { lastError=msg; return false; }

    bool setup(ID3D12Device* native) {
        if (!native || device) return fail("Prepare requires one native device");
        device=native;
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        d.NumDescriptors=static_cast<UINT>(slots.size())*4;
        stride=device->GetDescriptorHandleIncrementSize(d.Type);
        if(FAILED(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&descriptors))) ||
           FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))))
            return fail("Cannot allocate prepare heap/fence");
        D3D12_DESCRIPTOR_RANGE ranges[]={
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,2,0,0,2}
        };
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable={2,ranges};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants={0,0,20};
        D3D12_ROOT_SIGNATURE_DESC sign{};
        sign.NumParameters=2;
        sign.pParameters=params;
        ComPtr<ID3DBlob> blob, shader;
        if(FAILED(D3D12SerializeRootSignature(&sign,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr)) ||
           FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                                              IID_PPV_ARGS(&root))))
            return fail("Cannot create prepare root signature");
        if(FAILED(D3DCompile(Decode,sizeof(Decode)-1,"abfPrepare",nullptr,nullptr,"main","cs_5_0",
                             D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&shader,nullptr)))
            return fail("Cannot compile prepare compute shader");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=root.Get();
        desc.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
        if(FAILED(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&pipeline))))
            return fail("Cannot create prepare PSO");
        return true;
    }
    void input(ID3D12Resource* res, DXGI_FORMAT fmt, D3D12_CPU_DESCRIPTOR_HANDLE& h) {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=fmt;
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(res,&srv,h);
        h.ptr+=stride;
    }
};

Prepare::Prepare():impl_(std::make_unique<Impl>()){}
Prepare::~Prepare()=default;
bool Prepare::init(ID3D12Device* native) {return impl_->setup(native);}
const char* Prepare::error() const {return impl_->lastError.load();}
uint64_t Prepare::ticket() const {return impl_->lastTicket.load();}

bool Prepare::convert(ID3D12GraphicsCommandList* cmd, ID3D12Resource* depth,
                      ID3D12Resource* velocity, uint32_t width, uint32_t height, Frame& frame) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (!i.pipeline || !cmd || !depth || !width || !height ||
        cmd->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT)
        return i.fail("Prepare needs direct cmd, depth, nonzero viewport");
    Input p{};
    std::memcpy(p.clipToPrev,frame.camera.clipToPrevClip,sizeof(p.clipToPrev));
    for (float value:p.clipToPrev) if(!std::isfinite(value)) return i.fail("Invalid clipToPrev");
    p.x=frame.color.x; p.y=frame.color.y; p.width=width; p.height=height;
    const auto zDesc=depth->GetDesc();
    const auto zFmt=depthSrv(zDesc.Format);
    if (zFmt==DXGI_FORMAT_UNKNOWN || !usable(zDesc,p)) return i.fail("Unsupported UE device depth");
    auto vFmt=DXGI_FORMAT_R16G16B16A16_UNORM;
    if (velocity) {
        const auto vDesc=velocity->GetDesc();
        if (vDesc.Width==1 && vDesc.Height==1 && (width>1 || height>1)) {
            velocity=nullptr; // UE dummy texture when no velocity pass ran.
        } else {
            vFmt=velocitySrv(vDesc.Format);
            if (vFmt==DXGI_FORMAT_UNKNOWN || !usable(vDesc,p)) return i.fail("Unsupported UE velocity");
        }
    }
    const auto completed=i.fence->GetCompletedValue();
    if (completed==UINT64_MAX) return i.fail("Prepare device removed");
    Slot* free=nullptr;
    for (auto& slot:i.slots) {
        if (slot.fenceValue && slot.fenceValue<=completed) slot={};
        if (!slot.id && !free) free=&slot;
    }
    if (!free) return i.fail("No retired prepare descriptors. Check submitted() sequence");
    const bool fresh=width!=i.output.width || height!=i.output.height;
    if (fresh) {
        Outputs replacement;
        if (!replacement.init(i.device.Get(),width,height)) return i.fail("Cannot allocate converted textures");
        i.output=std::move(replacement);
    }
    // Each outstanding recording owns the raw resources and exact output generation
    // it used. Resizing may replace i.output without releasing an in-flight allocation.
    free->inputDepth=depth; free->inputVelocity=velocity;
    free->output=i.output;
    const size_t offset=size_t(free-i.slots.data())*4u*i.stride;
    auto cpu=i.descriptors->GetCPUDescriptorHandleForHeapStart();
    auto gpu=i.descriptors->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr+=offset; gpu.ptr+=offset;
    i.input(depth,zFmt,cpu);
    i.input(velocity,vFmt,cpu);
    i.device->CreateUnorderedAccessView(i.output.depth.Get(),nullptr,nullptr,cpu);
    cpu.ptr+=i.stride;
    i.device->CreateUnorderedAccessView(i.output.velocity.Get(),nullptr,nullptr,cpu);
    if (!fresh) i.output.transition(cmd,Read,Write);
    auto* heap=i.descriptors.Get();
    cmd->SetDescriptorHeaps(1,&heap);
    cmd->SetComputeRootSignature(i.root.Get());
    cmd->SetPipelineState(i.pipeline.Get());
    cmd->SetComputeRootDescriptorTable(0,gpu);
    cmd->SetComputeRoot32BitConstants(1,20,&p,0);
    cmd->Dispatch((width+7)/8,(height+7)/8,1);
    i.output.transition(cmd,Write,Read);
    frame.depth={i.output.depth.Get(),Read,width,height};
    frame.velocity={i.output.velocity.Get(),Read,width,height};
    frame.camera.mvScaleX=frame.camera.mvScaleY=1.f;
    frame.camera.dilated=frame.camera.jitteredVelocity=false;
    free->id=++i.lastTicket;
    i.lastError="";
    return true;
}

bool Prepare::submitted(ID3D12CommandQueue* queue, uint64_t id) {
    auto& i=*impl_;
    std::lock_guard guard(i.lock);
    if (!i.pipeline || !id || !queue || queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT ||
        (i.queue && i.queue.Get()!=queue)) return i.fail("Prepare requires a single direct queue");
    for (auto& slot:i.slots) if (slot.id==id && !slot.fenceValue) {
        if (FAILED(queue->Signal(i.fence.Get(),i.nextFence))) return i.fail("Prepare fence signal failed");
        if (!i.queue) i.queue=queue;
        slot.fenceValue=i.nextFence++;
        return true;
    }
    return i.fail("Unknown or already submitted prepare ticket");
}

void Prepare::shutdown(){ impl_=std::make_unique<Impl>(); }
} // namespace abf::nv
