#include "game.h"
#include "capture.h"
#include "camera.h"
#include "renderer.h"
#include "nv/device.h"
#include "options.h"
#include "lablimit.h"
#include "ui/overlay.h"
#include "nv/streamline.h"
#include <MinHook.h>
#include <commctrl.h>
#include <shellapi.h>

namespace abf {
using Member=void(*)(void*);
static Member tickOriginal=nullptr, initOriginal=nullptr, exitOriginal=nullptr;
static bool (*submitOriginal)(void*,bool);
static void* viewport=nullptr;
static bool (*presentOriginal)(void*,int);
static void* (*taaOriginal)(void*,void*,void*,void*,void*,void*);
static void (*dispatchOriginal)(void*,uint32_t,uint32_t,uint32_t);
static std::atomic<int> captureDispatch{0};
static abf::nv::Backend* sdk=nullptr;
static bool proxy=false;
static ui::Overlay overlay;
static nv::Settings desired{};
static char gpuName[512]{};
static std::atomic<bool> menuReady{false};
static Renderer renderer;
static constexpr UINT_PTR pingId=0x414246;
static LRESULT CALLBACK onPing(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR user){
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(hwnd,onPing,id);
    else if(msg==UINT(user)&&renderer.running)renderer.line.ping();
    return DefSubclassProc(hwnd,msg,w,l);
}
static void (*gameDrawOriginal)(void*,void*,void*);
static void gameDraw(void* self,void* vp,void* canvas){
    if(renderer.running)renderer.line.simulationEnd();
    gameDrawOriginal(self,vp,canvas);
}
static void (*sceneOriginal)(void*,void*);
static void scene(void* self,void* graph){
    if(renderer.running){
        auto* family=static_cast<byte*>(self)+0xa0;
        auto* views=field<void**>(family,8);
        if(views&&field<int>(family,0x10)>0&&views[0]&&!field<bool>(views[0],0x1b08)&&!field<bool>(views[0],0x1b0b))
            renderer.line.renderStart(Timeline::frame(family));
    }
    sceneOriginal(self,graph);
}
static void (*resizeOriginal)(void*,UINT,UINT,bool,byte);
static void resize(void* vp,UINT w,UINT h,bool fullscreen,byte format){
    if(renderer.running)renderer.suspend();
    overlay.beforeResize();
    resizeOriginal(vp,w,h,fullscreen,format);
    if(renderer.api&&w&&h){renderer.width=w;renderer.height=h;renderer.resized=true;}
    log("viewport resized %ux%u",w,h);
}
static void (*renderPassOriginal)(void*,void*,const wchar_t*);
static void renderPass(void* ctx,void* params,const wchar_t* name){
    if(captureDispatch){
        if(name&&!wcscmp(name,L"SlateBatches")){
            auto tex=field<void*>(params,0);
            auto back=field<void*>(viewport,0x90);
            log("slate thread=%u ctx=%p tex=%p back=%p r=%p",GetCurrentThreadId(),ctx,tex,back,
                back?field<void*>(back,0xb8):nullptr);
        }
        auto* texture=field<void*>(params,0);
        if(texture)log("render pass %ls rt %dx%d fmt %d action %d",name?name:L"(null)",
            field<int>(texture,0x44),field<int>(texture,0x48),int(field<byte>(texture,0x53)),int(field<byte>(params,0x15)));
    }
    if(renderer.image&&name&&!wcscmp(name,L"SlateBatches"))renderer.slate(ctx,params,viewport);
    renderPassOriginal(ctx,params,name);
}
static void initViewport(void* vp){
    viewport=vp;
    void* adapter=field<void*>(vp,0x10);
    device=field<ID3D12Device*>(adapter,8);
    engineDevice=field<void*>(adapter,0x7f0);
    window=field<HWND>(vp,0x18);
    auto* rhi=global<void*>(0x08C1E078);
    queue=reinterpret_cast<ID3D12CommandQueue*(*)(void*)>(base+0x0294AB20)(rhi);
    log("viewport %ux%u D3D12 device=%p queue=%p window=%p",field<UINT>(vp,0x20),field<UINT>(vp,0x24),device,queue,window);
    auto*& factory=field<IDXGIFactory2*>(adapter,0x70);
    auto* native=factory;
    DXGI_ADAPTER_DESC1 gpu{};
    const auto adapterId=device?device->GetAdapterLuid():LUID{};
    const bool labOnly=lab.active||lab.limited;
    const bool allowed=factory&&device&&queue&&nv::inspectDevice(device,labOnly,gpu);
    WideCharToMultiByte(CP_UTF8,0,gpu.Description,-1,gpuName,int(sizeof(gpuName)),nullptr,nullptr);
    log("renderer device %08lx:%08lx matched %s=%u",static_cast<unsigned long>(adapterId.HighPart),
        adapterId.LowPart,labOnly?"RTX 5080":(*gpuName?gpuName:"game adapter"),unsigned(allowed));
    if(allowed&&lab.option(L"Streamline",lab.active?0:1) && !sdk && native) {
        sdk=new nv::Backend;
        if(sdk->init((lab.bin/L"AbfRender/nv").c_str(),lab.active?lab.log.parent_path().c_str():nullptr)&&sdk->setDevice(device,labOnly)) {
            if(sdk->capabilities().fg){
                auto* wrap=native;wrap->AddRef();
                if(sdk->upgrade(wrap)) { factory=wrap;log("factory ready"); }
                else { wrap->Release(); log("factory failed: %s",sdk->status().message); }
            }
        } else log("streamline init failed: %s",sdk->status().message);
    }
    const bool wrapped=factory!=native;
    initOriginal(vp);
    if(wrapped){auto* wrapper=factory;factory=native;wrapper->Release();}
    swap=field<IDXGISwapChain3*>(vp,0x40);
    if(swap&&allowed){
        DXGI_SWAP_CHAIN_DESC1 d{};swap->GetDesc1(&d);
        if(sdk){
            proxy=wrapped&&sdk->bindSwapchain(swap);
            auto c=sdk->capabilities();
            log("proxy=%d DLSS=%d FG=%d max=%u reflex=%d: %s",int(proxy),int(c.dlss),int(c.fg),c.maxMultiplier,int(c.reflex),sdk->status().message);
        }
        desired=sdk?nv::supportedSettings(loadPreferences(),sdk->capabilities(),sdk->status(),d.Width,d.Height):nv::Settings{};
        renderer.attach(sdk,d,desired);
        if(sdk){
            const auto ping=sdk->capabilities().pingMessage;
            if(ping&&!SetWindowSubclass(window,onPing,pingId,ping))log("PCL ping registration unavailable");
        }
        menuReady=overlay.init(window,device,queue,swap);
        log("overlay ready=%d",int(menuReady));
        log("windowThread=%u initThread=%u",GetWindowThreadProcessId(window,nullptr),GetCurrentThreadId());
        log("swapchain %ux%u fmt=%d buffers=%u flags=%u",d.Width,d.Height,d.Format,d.BufferCount,d.Flags);
    }
}
static void tick(void* loop){
    auto id=++tickId;
    if(lab.limited&&id==1)console(L"t.MaxFPS 30");
    renderer.startTick(id);
    options::activePage.refresh(renderer,id);
    tickOriginal(loop);
    if(renderer.running)renderer.line.simulationEnd();
}
static void* taa(void* out,void* graph,void* view,void* params,void* history,void* next){
    const auto n=++taaId;
    renderer.view(view,params);
    auto result=taaOriginal(out,graph,view,params,history,next);
    if(lab.active&&n<=4){
        auto* fam=field<void*>(view,0x10);
        View vv{};
        auto valid=readView(view,params,vv);
        log("view frame=%u/epoch=%llu global=%llu tick=%u rendered=%u valid=%u near=%g",field<unsigned>(fam,0x94),field<unsigned long long>(fam,0x98),
            global<unsigned long long>(0x08A28968),tickId.load(),global<unsigned>(0x08833910),unsigned(valid),vv.camera.nearZ);
    }
    if(lab.active && (n<4||n==20||n==100)){
        auto in=field<Rect>(params,8),to=field<Rect>(params,0x18);
        log("TAA %u pass=%d %dx%d->%dx%d downsample=%d exposure=%g jitter=%.3f %.3f",n,
            field<int>(params,0),in.width(),in.height(),to.width(),to.height(),field<byte>(params,6),
            field<float>(view,0xc524),field<double>(view,0xb8b0),field<double>(view,0xb8b8));
    }
    return result;
}
static void dispatch(void* obj,uint32_t x,uint32_t y,uint32_t z){
    const bool trace=captureDispatch.load(std::memory_order_relaxed)!=0;
    const bool candidate=renderer.image&&z==1&&x==(renderer.width+7)/8&&y==(renderer.height+7)/8;
    if(!candidate&&!trace)return dispatchOriginal(obj,x,y,z);
    auto* c=context(obj);
    if(!c)return dispatchOriginal(obj,x,y,z);
    auto* pso=field<void*>(c,0x2b0+0x30+0x760);
    auto* shader=pso?field<void*>(pso,0x28):nullptr;
    auto* common=c+0x2b0+0x30+0x770;
    const auto hash=shader?field<unsigned>(shader,0x10):0;
    // A zero-group dispatch commits the engine's transitions and descriptors
    // without shading TAA pixels twice. Retry the original dispatch at full
    // size if validation, conversion, or the SDK rejects this frame.
    const bool bypass=candidate&&field<bool>(c,0x14)&&renderer.canReplace(hash);
    dispatchOriginal(obj,bypass?0:x,y,z);
    const int srv=field<int>(common,0x2afc+5*4);
    const int uav=field<int>(common,0x2b2c+5*4);
    if(candidate&&srv==6&&uav==1)renderer.temporal(c,common,hash,x,y);
    if(bypass){
        if(renderer.line.current.tagged)++renderer.replaced;
        else{++renderer.retries;dispatchOriginal(obj,x,y,z);}
    }
    if(srv<0||srv>64||uav<0||uav>16||!shader||x<20||y<20||z!=1)return;
    if(!trace)return;
    if(srv==6&&uav==1){
        auto* list=field<void*>(c,0xa8);
        auto* cmd=list?field<ID3D12GraphicsCommandList*>(list,0x28):nullptr;
        log("temporal thread=%u tick=%u c=%p obj=%p list=%p cmd=%p",GetCurrentThreadId(),tickId.load(),c,obj,list,cmd);
    }
    std::string info;
    for(int u=0;u<=1;++u){
        info+=u?" U":" S";
        auto** inputs=reinterpret_cast<void**>(common+(u?0x1e88+0x310+5*16*8:0xc30+5*64*8));
        for(int j=0;j<(u?uav:srv);++j){
            auto* r=inputs[j];
            if(!r){info+=" -";continue;}
            auto d=field<D3D12_RESOURCE_DESC>(r,0x58);
            char item[90];sprintf_s(item," %llux%u:%d",d.Width,d.Height,d.Format);
            info+=item;
        }
    }
    log("dispatch %ux%u shader=%08x%s",x,y,field<unsigned>(shader,0x10),info.c_str());
}
static bool submit(void* vp,bool sync){
    if(captureDispatch)log("submit thread=%u tick=%u taa=%u",GetCurrentThreadId(),tickId.load(),taaId.load());
    if(renderer.running&&vp==viewport)renderer.line.submit();
    return submitOriginal(vp,sync);
}
static bool present(void* vp,int interval){
    LARGE_INTEGER nowQpc{};
    if(lab.limited){static LabLimiter limiter;nowQpc=limiter.wait();}
    const auto n=++presentId;
    const auto frame=renderer.running&&vp==viewport?renderer.line.next():Timeline::Submission{};
    if(lab.limited&&n%300==0)log("paced frame=%u qpc=%lld",n,nowQpc.QuadPart);
    if(menuReady && tickId>1){
        static ULONGLONG last=GetTickCount64();
        static float fps=0;static unsigned count=0;
        auto now=GetTickCount64();++count;
        if(now-last>400){fps=float(count)*1000.f/float(now-last);count=0;last=now;}
        renderer.readApplied(desired);
        ui::RenderInfo info{renderer.inputWidth,renderer.inputHeight,renderer.width,renderer.height,renderer.managingScale,gpuName};
        if(overlay.draw(desired,sdk?sdk->capabilities():nv::Capabilities{},renderer.api?renderer.displayStatus():(sdk?sdk->status():nv::Status{}),fps,info)){renderer.submitSettings(desired);log("menu apply");}
    }
    renderer.guardFG(frame);
    if(frame.id)renderer.line.beforePresent(frame.id);
    const bool presented=presentOriginal(vp,interval);
    renderer.finish(frame);
    return presented;
}
static void exitGame(void* loop){
    log("closing ticks=%u presents=%u TAA=%u",tickId.load(),presentId.load(),taaId.load());
    menuReady=false;
    if(window)RemoveWindowSubclass(window,onPing,pingId);
    renderer.stop();
    overlay.shutdown();

    if(sdk)drain(queue);
    exitOriginal(loop);
    if(sdk){sdk->shutdown();delete sdk;sdk=nullptr;}
}

static bool flag(const wchar_t* value){
    int count=0;
    auto** args=CommandLineToArgvW(GetCommandLineW(),&count);
    if(!args)return false;
    bool yes=false;
    for(int i=1;i<count;++i)if(!_wcsicmp(args[i],value)){yes=true;break;}
    LocalFree(args);return yes;
}
static void start(){
    wchar_t exe[32768]{}, path[32768]{};
    GetModuleFileNameW(nullptr,exe,32768);
    if(fs::path(exe).filename()!=L"AbioticFactor-Win64-Shipping.exe")return;
    lab.bin=fs::path(exe).parent_path();
    if(flag(L"-NoAbfRender")||flag(L"-server")||flag(L"-nullrhi"))return;
    const auto len=GetEnvironmentVariableW(L"LOCALAPPDATA",path,32768);
    if(!len||len>=32768||!fs::path(path).is_absolute())return;
    auto settings=fs::path(path)/L"AbfRender";
    std::error_code ec;
    fs::create_directories(settings,ec);
    if(ec)return;
    lab.log=settings/L"Render-27221829.log";
    lab.ini=settings/L"Settings.ini";
    lab.limited=flag(L"-AbfLimit30");
    if(lab.option(L"Enabled",1)==0)return;
    if(fs::exists(lab.log,ec)&&fs::file_size(lab.log,ec)>2*1024*1024&&!ec)
        fs::rename(lab.log,settings/L"Render-previous.log",ec);
    if(!matchesBuild()){log("not build 27221829, disabled");return;}
    log("supported game build");
    log("motion decode: UE SM5 signed-square v1");
    if(MH_Initialize()!=MH_OK){log("instrumentation unavailable");return;}
    const bool ok =
        MH_CreateHook(base+0x030A4DD0,options::construct,reinterpret_cast<void**>(&options::originalConstruct))==MH_OK &&
        MH_CreateHook(base+0x030A4FE0,options::destruct,reinterpret_cast<void**>(&options::originalDestruct))==MH_OK &&
        MH_CreateHook(base+0x02966D00,resize,reinterpret_cast<void**>(&resizeOriginal))==MH_OK &&
        MH_CreateHook(base+0x02961DA0,initViewport,reinterpret_cast<void**>(&initOriginal))==MH_OK &&
        MH_CreateHook(base+0x037144C0,gameDraw,reinterpret_cast<void**>(&gameDrawOriginal))==MH_OK &&
        MH_CreateHook(base+0x0209CDE0,scene,reinterpret_cast<void**>(&sceneOriginal))==MH_OK &&
        MH_CreateHook(base+0x03EAF4C0,tick,reinterpret_cast<void**>(&tickOriginal))==MH_OK &&
        MH_CreateHook(base+0x029644F0,submit,reinterpret_cast<void**>(&submitOriginal))==MH_OK &&
        MH_CreateHook(base+0x02964780,present,reinterpret_cast<void**>(&presentOriginal))==MH_OK &&
        MH_CreateHook(base+0x02595310,taa,reinterpret_cast<void**>(&taaOriginal))==MH_OK &&
        MH_CreateHook(base+0x028FB490,dispatch,reinterpret_cast<void**>(&dispatchOriginal))==MH_OK &&
        MH_CreateHook(base+0x028F89C0,renderPass,reinterpret_cast<void**>(&renderPassOriginal))==MH_OK &&
        MH_CreateHook(base+0x03EB6840,exitGame,reinterpret_cast<void**>(&exitOriginal))==MH_OK;
    if(!ok||MH_EnableHook(MH_ALL_HOOKS)!=MH_OK){MH_Uninitialize();log("graphics instrumentation failed");return;}
    log("graphics instrumentation ready");
    if(lab.limited)log("lab limit 1280x720 30 fps");
}
}
extern "C" __declspec(dllexport) const char* AbfRenderReleaseBuild(){return "ABF_RENDER_RELEASE_27221829";}
extern "C" __declspec(dllexport) void InitializeASI() noexcept {
    try{abf::start();}catch(...){/* The game must remain usable if initialization fails. */}
}

