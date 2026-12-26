#pragma once
#include "timeline.h"
#include "nv/prepare.h"
#include "capture.h"
#include <optional>

namespace abf {
inline byte* context(void* obj){
    auto* c=static_cast<byte*>(obj);
    if(!c)return nullptr;
    if(field<void*>(c,8)==engineDevice&&field<void*>(c,0x2c8)==c)return c;
    c-=0xe8;
    return field<void*>(c,8)==engineDevice&&field<void*>(c,0x2c8)==c?c:nullptr;
}
inline ID3D12GraphicsCommandList* commandList(byte* c){
    auto* list=c?field<void*>(c,0xa8):nullptr;
    auto* cmd=list?field<ID3D12GraphicsCommandList*>(list,0x28):nullptr;
    return cmd&&cmd->GetType()==D3D12_COMMAND_LIST_TYPE_DIRECT?cmd:nullptr;
}
inline ID3D12Resource* native(void* r){return r?field<ID3D12Resource*>(r,0x20):nullptr;}
struct Bindings {
    byte* ctx;
    ~Bindings(){
        auto* cache=ctx+0x2b0;
        reinterpret_cast<bool(*)(void*,bool)>(base+0x02901C00)(cache+0x33b0,true);
        reinterpret_cast<void(*)(void*)>(base+0x029401F0)(cache);
    }
};
struct Renderer {
    nv::Backend* api=nullptr;
    nv::Prepare prepare;
    TemporalSettings controls;
    Timeline line;
    std::atomic<bool> running{false},image{false},resized{false};
    std::atomic<unsigned> width{0},height{0},epoch{0},inputWidth{0},inputHeight{0};
    std::atomic<bool> managingScale{false};
    std::atomic<uint32_t> attempts{0},faults{0},hudless{0},seen{0},completed{0};
    std::mutex mutex;
    nv::Settings active{};
    std::optional<nv::Settings> requested,published;
    std::atomic<bool> cancelGeneration{false};
    void readApplied(nv::Settings& settings){
        std::lock_guard lock(mutex);
        if(published){settings=*published;published.reset();}
    }
    bool prepared=false,userRequested=false;
    bool replaceAA=true;
    std::atomic<uint32_t> replaced{0},retries{0},lastGoodView{0};
    std::atomic<bool> autoRestored{false};
    uint32_t epochPresents=0;
    uint64_t lastGenerated=0;
    bool reportedGeneration=false;
    nv::Status displayStatus()const{
        auto s=api?api->status():nv::Status{};
        if(autoRestored){
            s.result=-5;
            strcpy_s(s.message,"No matching temporal pass. Game AA restored. See Render-27221829.log.");
        }
        return s;
    }
    bool canReplace(unsigned hash)const{
        return replaceAA&&image&&active.mode!=nv::Mode::Off&&
            (hash==0xc4b91255u||hash==0x4708b2c3u)&&!line.current.id;
    }
    bool fgSuspended=false;
    unsigned stableFrames=0;
    void suspend(){
        if(!api||!needsFG(active)||fgSuspended)return;
        auto safe=active;safe.dynamicMFG=false;safe.multiplier=1;
        fgSuspended=api->configure(safe);
        stableFrames=0;
    }
    unsigned suspensions=0,fgErrors=0;
    // Before Present, suppress interpolation on movie, loading, resize or other
    // frames that have no matching color/depth/motion/clean backbuffer.
    void guardFG(const Timeline::Submission& frame){
        if(!running||!needsFG(active)||fgSuspended||(frame.id&&frame.tagged&&frame.hud))return;
        suspend();
        if(++suspensions<=4)log("FG paused: id=%u tagged=%d hud=%d",frame.id,int(frame.tagged),int(frame.hud));
    }
    void attach(nv::Backend* backend,const DXGI_SWAP_CHAIN_DESC1& d,const nv::Settings& desired){
        if(!backend||!backend->status().ready)return;
        width=d.Width;height=d.Height;
        api=backend;line.api=backend;
        replaceAA=lab.option(L"ReplaceAA",1)!=0;
        requested=desired;
    }
    void submitSettings(const nv::Settings& settings){
        std::lock_guard lock(mutex);
        requested=settings;
        userRequested=true;
    }
    void problem(const char* stage,const char* detail){
        auto n=++faults;
        if(n<=6||n%300==0)log("%s: %s",stage,detail);
    }
    void report(const char* label){
        if(!api)return;
        auto s=api->status();
        log("%s epoch=%u mode=%u reflex=%u fg=%u dyn=%d eval=%llu tagged=%llu attempts=%u hud=%u submits=%u generated=%llu fgStatus=%u report=%d GPU=%.3f latency=%.3f faults=%u markers=%u replaced=%u retries=%u %s",
            label,epoch.load(),uint32_t(s.applied.mode),uint32_t(s.applied.reflex),s.applied.multiplier,int(s.applied.dynamicMFG),
            s.evaluations,s.framesTagged,attempts.load(),hudless.load(),completed.load(),s.generated,s.fgStatus,
            int(s.reportValid),s.gpuActiveMs,s.renderLatencyMs,faults.load(),line.failures.load(),replaced.load(),retries.load(),s.message);
    }
    void configure(nv::Settings s,bool persist){
        // Settings are consumed on the game thread between ticks, never from the
        // presentation callback. Drain old work before changing feature lifetimes.
        {
            reinterpret_cast<void(*)()>(base+0x02B041C0)();
            if(!drain(queue)){problem("configure","GPU drain timeout");return;}
        }
        image=false;running=false;
        line.clear(prepare);
        s=nv::supportedSettings(s,api->capabilities(),api->status(),width,height);
        inputWidth=0;inputHeight=0;
        if(needsImage(s)&&!prepared){
            prepared=prepare.init(device);
            if(!prepared){problem("prepare init",prepare.error());s={};persist=false;}
        }
        // Interpolation is armed on the first complete game frame. The previous
        // viewport might still be presenting a loading screen during this tick.
        auto initial=s;
        initial.dynamicMFG=false;initial.multiplier=1;
        if(!controls.apply(s,*api,width,height)||!api->configure(initial)){
            problem("configuration failed",api->status().message);
            controls.release();
            s={};api->configure(s);persist=false;
        }
        active=s;cancelGeneration=false;
        {
            std::lock_guard lock(mutex);published=s;
        }
        fgSuspended=needsFG(s);suspensions=0;stableFrames=0;fgErrors=0;
        if(fgSuspended)log("requested FG %u dynamic=%u",s.multiplier,unsigned(s.dynamicMFG));
        if(persist)autoRestored=false;
        ++epoch;
        epochPresents=0;
        lastGenerated=api->status().generated;
        reportedGeneration=false;
        lastGoodView=seen.load();
        if(persist&&!savePreferences(s))log("settings save failed");
        managingScale=s.mode!=nv::Mode::Off;
        image=needsImage(s);
        running=image||s.reflex!=nv::Reflex::Off||s.fpsLimit||api->capabilities().pcl;
        report("configuration");
    }
    void startTick(uint32_t id){
        if(!api||id<10)return;
        bool save=false;
        std::optional<nv::Settings> change;
        {
            std::lock_guard lock(mutex);
            if(requested){
                change=requested;requested.reset();
                save=userRequested;userRequested=false;
            }
        }
        if(resized.exchange(false)&&!change)change=active;
        if(cancelGeneration.exchange(false)&&!change){
            change=active;
            change->dynamicMFG=false;change->multiplier=1;
        }
        if(!change&&image&&id%12==0&&!controls.maintain()){
            problem("automatic fallback","game temporal settings were overridden");
            autoRestored=true;change=nv::Settings{};
        }
        if(!change&&image&&active.mode!=nv::Mode::Off){
            const auto good=lastGoodView.load();
            if(seen.load()-good>=90){
                problem("automatic fallback","90 consecutive primary views without a valid evaluation");
                autoRestored=true;
                change=nv::Settings{};
            }
        }
        if(change)configure(*change,save);
        if(running)line.begin();
    }
    void view(void* scene,void* params){
        if(!image)return;
        View v{};
        if(!readView(scene,params,v)||v.output.r!=int(width.load())||v.output.b!=int(height.load()))return;
        auto* family=field<void*>(scene,0x10);
        if(!family)return;
        v.frame=line.frame(family);
        v.paused=field<float>(family,0x8c)<=0;
        const auto n=++seen;
        if(lab.active&&(n<=3||n==100))log("main view frame=%u sim=%u completed=%u jitter=%.4f,%.4f projection=%.4f,%.4f paused=%d reset=%d",v.frame,line.simulated.load(),line.completed.load(),
           v.camera.jitterX,v.camera.jitterY,v.camera.viewToClip[8],v.camera.viewToClip[9],int(field<float>(family,0x8c)<=0),int(v.camera.reset));
        line.view(v);
    }
    void temporal(byte* c,byte* common,unsigned hash,unsigned x,unsigned y){
        if(!image||x!=(width+7)/8||y!=(height+7)/8||!field<bool>(c,0x14))return;
        if(hash!=0xc4b91255u&&hash!=0x4708b2c3u)return;
        auto** inputs=reinterpret_cast<void**>(common+0xc30+5*64*8);
        auto** outputs=reinterpret_cast<void**>(common+0x1e88+0x310+5*16*8);
        auto* color=native(inputs[1]);
        auto* depth=native(inputs[2]);
        auto* motion=native(inputs[3]);
        auto* dst=native(outputs[0]);
        if(!color||!depth||!dst||color==dst)return;
        auto out=dst->GetDesc();
        if(out.Width<width||out.Height<height||out.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT||
           !(out.Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))return;
        View v{};
        if(!line.take(v))return;
        const auto n=++attempts;
        auto* cmd=commandList(c);
        if(!cmd){problem("temporal","no direct command list");return;}
        const auto iw=UINT(v.input.r),ih=UINT(v.input.b),ow=UINT(v.output.r),oh=UINT(v.output.b);
        if(iw>color->GetDesc().Width||ih>color->GetDesc().Height||iw>ow||ih>oh){
            problem("temporal","invalid viewport");return;
        }
        if(lab.active&&(n<=3||n==100))log("input #%u frame=%u %ux%u -> %ux%u default=%u hash=%08x",n,v.frame,iw,ih,ow,oh,unsigned(field<bool>(c,0x14)),hash);
        inputWidth=iw;inputHeight=ih;
        nv::Frame f{};
        f.camera=v.camera;
        f.preExposure=v.exposure;
        f.color={color,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,iw,ih};
        f.output={dst,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,ow,oh};
        Bindings restore{c};
        if(!prepare.convert(cmd,depth,motion,iw,ih,f)){problem("convert",prepare.error());return;}
        line.current.ticket=prepare.ticket();
        D3D12_RESOURCE_BARRIER uav{};
        uav.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;uav.UAV.pResource=dst;
        cmd->ResourceBarrier(1,&uav);
        if(v.paused&&needsFG(active))suspend();
        if(!v.paused&&!cancelGeneration&&fgSuspended&&needsFG(active)&&(!suspensions||++stableFrames>=3)){
            fgSuspended=!api->configure(active);
            stableFrames=0;
            if(fgSuspended){
                problem("FG configure",api->status().message);
                suspensions=1;
                if(++fgErrors>=3)cancelGeneration=true;
            }
        }
        if(fgSuspended&&active.mode==nv::Mode::Off)return;
        line.current.tagged=api->evaluate(v.frame,cmd,f);
        cmd->ResourceBarrier(1,&uav);
        if(!line.current.tagged)problem("DLSS evaluation",api->status().message);
        else lastGoodView=seen.load();
        if(n==1||n==100||(lab.active&&n%300==0))report("temporal");
    }
    void slate(void* ctx,void* params,void* vp){
        auto& work=line.current;
        if(!work.tagged||work.hud||!needsFG(active)||fgSuspended||!vp)return;
        auto* rt=field<void*>(params,0);
        if(!rt||field<UINT>(rt,0x44)!=width||field<UINT>(rt,0x48)!=height)return;
        auto* back=field<void*>(vp,0x90);
        if(lab.active&&attempts<=3)log("slate frame=%u renderTarget=%p dummy=%p back=%p",work.id,rt,field<void*>(vp,0x80),back);
        if(!back||(rt!=back&&rt!=field<void*>(vp,0x80)))return;
        auto* surface=native(field<void*>(back,0xb8));
        auto* c=context(ctx);
        if(!surface||!c){problem("UI","missing surface or context");return;}
        const auto d=surface->GetDesc();
        if(d.Width!=width||d.Height!=height){problem("UI","surface size mismatch");return;}
        // Slate may start a new command list after the scene renderer closes
        // its list. Request a list through the same UE context before tagging.
        if(!field<void*>(c,0xa8)){
            if(lab.active&&attempts<=3)log("opening Slate command list");
            reinterpret_cast<void(*)(void*)>(base+0x028F80D0)(c);
        }
        reinterpret_cast<void(*)(void*)>(base+0x028F5050)(c);
        auto* cmd=commandList(c);
        if(!cmd){problem("UI","no graphics command list");return;}
        Bindings restore{c};
        work.hud=api->hudless(work.id,cmd,{surface,D3D12_RESOURCE_STATE_RENDER_TARGET,width,height});
        if(lab.active&&attempts<=3)log("hud=%d frame=%u format=%d",int(work.hud),work.id,int(d.Format));
        if(work.hud){++hudless;suspensions=0;}else problem("HUD-less color",api->status().message);
    }
    void finish(Timeline::Submission frame){
        if(frame.id){
            line.afterPresent(frame.id);
            if(needsFG(active)&&!fgSuspended&&!needsFG(api->status().applied)){
                fgSuspended=true;
                suspensions=1;stableFrames=0;
                if(++fgErrors>=3)cancelGeneration=true;
                problem("FG suspended",api->status().message);
            }
            ++completed;
            ++epochPresents;
            if(epochPresents==5)report("applied");
            else if(epochPresents%900==0)report("period");
            if(!reportedGeneration&&frame.hud&&api->status().generated>lastGenerated){
                report("period");
                reportedGeneration=true;
            }
        }
        if(frame.ticket&&!prepare.submitted(queue,frame.ticket))problem("submit",prepare.error());
    }
    void stop(){
        if(!api)return;
        reinterpret_cast<void(*)()>(base+0x02B041C0)();
        running=false;image=false;
        report("final");
        if(drain(queue)){
            api->configure({});
            if(prepared)prepare.shutdown();
        }
        controls.release();
    }
};
}
