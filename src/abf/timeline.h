#pragma once
#include "camera.h"
#include "preferences.h"
#include "nv/prepare.h"
#include <deque>
namespace abf {
// FEngineLoop -> view family -> RDG temporal pass -> RHI -> DXGI.
// Never infer a rendered frame from the latest game tick (often two ticks ahead).
struct Timeline {
    struct Submission {
        uint32_t id=0;
        uint64_t ticket=0;
        bool tagged=false,hud=false;
    };
    struct Record {
        uint32_t id;
        bool hasView=false;
        View view{};
    };
    std::mutex mutex;
    std::deque<Record> renders;
    std::deque<Submission> pending;
    Submission current{}; // only on the immediate RHI thread
    std::atomic<uint32_t> simulated{0}, completed{0};
    uint32_t previous=0;
    std::atomic<uint32_t> failures{0};
    std::atomic<bool> pingPending{false};
    void ping(){
        const auto id=simulated.load();
        if(id&&id>completed.load()){
            if(!api->mark(id,nv::Marker::Ping))error("ping",id);
        }else pingPending=true;
    }
    nv::Backend* api=nullptr;
    void clear(nv::Prepare& converter){
        std::lock_guard lock(mutex);
        if(current.ticket)converter.submitted(queue,current.ticket);
        for(const auto& f:pending)if(f.ticket)converter.submitted(queue,f.ticket);
        renders.clear();pending.clear();current={};
        simulated=0;completed=0;previous=0;
    }
    void error(const char* stage,uint32_t id){
        if(++failures<=6)log("%s frame=%u: %s",stage,id,api->status().message);
    }
    void begin(){
        const auto id=global<uint32_t>(0x08A28968)+1;
        if(!id||id==simulated.load())return;
        if(!api->begin(id)||!api->mark(id,nv::Marker::SimulationStart)){error("begin",id);return;}
        simulated=id;
        if(pingPending.exchange(false))ping();
        if(lab.active&&id<13)log("simulation %u tick=%u",id,tickId.load());
    }
    void simulationEnd(){
        const auto id=simulated.load();
        if(!id||id==completed.load())return;
        if(!api->mark(id,nv::Marker::SimulationEnd))error("simulation end",id);
        completed=id;
    }
    static uint32_t frame(void* family){return field<uint32_t>(family,0x98)+1;}
    bool live(uint32_t id)const{
        const auto last=simulated.load();
        return id&&id<=completed.load()&&id<=last&&last-id<6;
    }
    void renderStart(uint32_t id){
        if(!live(id))return;
        std::lock_guard lock(mutex);
        if(previous>=id)return;
        if(!api->mark(id,nv::Marker::RenderSubmitStart)){error("render start",id);return;}
        previous=id;
        if(renders.size()>=5)renders.pop_front();
        renders.push_back({id});
    }
    void view(const View& v){
        renderStart(v.frame);
        std::lock_guard lock(mutex);
        for(auto& r:renders)if(r.id==v.frame&&!r.hasView){
            r.view=v;r.hasView=true;break;
        }
    }
    bool take(View& out){
        if(current.id)return false;
        std::lock_guard lock(mutex);
        while(!renders.empty()){
            auto r=renders.front();
            if(!live(r.id)){renders.pop_front();continue;}
            if(!r.hasView)return false;
            out=r.view;
            current.id=r.id;
            renders.pop_front();
            return true;
        }
        return false;
    }
    void submit(){
        std::lock_guard lock(mutex);
        if(!current.id&&!renders.empty()&&!renders.front().hasView){
            current.id=renders.front().id;
            renders.pop_front();
        }
        pending.push_back(current);
        current={};
        if(pending.size()>12){
            if(!pending.front().ticket)pending.pop_front();
            ++failures;
        }
    }
    Submission next(){
        std::lock_guard lock(mutex);
        if(pending.empty())return {};
        auto frame=pending.front();pending.pop_front();
        if(!live(frame.id))frame.id=0;
        return frame;
    }
    void beforePresent(uint32_t id){
        if(id&&(!api->mark(id,nv::Marker::RenderSubmitEnd)||!api->mark(id,nv::Marker::PresentStart)))
            error("present start",id);
    }
    void afterPresent(uint32_t id){
        if(!id)return;
        if(!api->mark(id,nv::Marker::PresentEnd))error("present end",id);
        if(!api->afterPresent(id))error("after present",id);
    }
};
}
