#pragma once
#include "game.h"
#include "nv/streamline.h"
#include <cmath>

namespace abf {
inline bool needsFG(const nv::Settings& s){return s.multiplier>1||s.dynamicMFG;}
inline bool needsImage(const nv::Settings& s){return s.mode!=nv::Mode::Off||needsFG(s);}
inline nv::Settings loadPreferences(){
    nv::Settings s{};
    const auto mode=lab.option(L"Mode",lab.active?0:2);
    const auto reflex=lab.option(L"Reflex",lab.active?0:1);
    const auto multiplier=lab.option(L"Multiplier",1);
    s.mode=mode>=0&&mode<=5?nv::Mode(mode):nv::Mode::Off;
    s.reflex=reflex>=0&&reflex<=2?nv::Reflex(reflex):nv::Reflex::Off;
    s.multiplier=multiplier>=1&&multiplier<=6?multiplier:1;
    s.dynamicMFG=lab.option(L"DynamicMFG",0)==1;
    const int limit=lab.option(L"FPSLimit",0);
    s.fpsLimit=limit>=0&&limit<=1000?limit:0;
    if(needsFG(s)&&s.reflex==nv::Reflex::Off)s.reflex=nv::Reflex::On;
    return s;
}
inline bool savePreferences(const nv::Settings& s){
    if(lab.active && !lab.option(L"SaveTest",0))return true;
    const auto save=[](const wchar_t* key,uint32_t n){
        return WritePrivateProfileStringW(L"Graphics",key,std::to_wstring(n).c_str(),lab.ini.c_str())!=0;
    };
    return save(L"Mode",uint32_t(s.mode))&&save(L"Reflex",uint32_t(s.reflex))&&
        save(L"Multiplier",s.multiplier)&&save(L"DynamicMFG",s.dynamicMFG)&&save(L"FPSLimit",s.fpsLimit);
}
// UE 5.4 FConsoleVariable<T> or FConsoleVariableRef<T>. Read through the actual
// GetFloat implementation registered for this object. Never persist UE settings.
struct Variable {
    const wchar_t* name;
    void* object=nullptr;
    float (*read)(void*)=nullptr;
    float saved=0;
    uint32_t flags=0;
    bool snapshot(){
        auto* manager=global<void*>(0x089F37E0);
        if(!manager)return false;
        object=reinterpret_cast<void*(*)(void*,const wchar_t*,bool)>(base+0x00F59F70)(manager,name,false);
        if(!object)return false;
        read=nullptr;
        auto** vt=field<byte**>(object,0);
        for(int n=0;n<32&&!read;++n){
            for(size_t rva:{0x00F5CB40u,0x00F5CB80u,0x00F5CC60u,0x00F5CCF0u,0x00F5CCB0u,0x00F5CD20u}){
                if(vt[n]==base+rva){
                    read=reinterpret_cast<float(*)(void*)>(vt[n]);break;
                }
            }
        }
        if(!read)return false;
        saved=read(object);
        flags=reinterpret_cast<uint32_t(*)(void*)>(base+0x00F5CB30)(object);
        if(lab.active)log("saved %ls=%g flags=%x",name,saved,flags);
        return std::isfinite(saved);
    }
    bool set(float value)const{
        if(!object||!read)return false;
        if(std::abs(read(object)-value)<0.00001f)return true;
        const std::wstring cmd=std::wstring(name)+L" "+std::to_wstring(value);
        return console(cmd.c_str())&&std::abs(read(object)-value)<0.0001f;
    }
    void restore()const{
        if(object&&read&&set(saved))
            reinterpret_cast<void(*)(void*,uint32_t)>(base+0x00F6D360)(object,flags);
    }
};
// Game thread only. AA and render scale have distinct ownership lifetimes.
template<class CVar, class Backend, void (*trace)(const char*,...)>
struct TemporalSettingsFor {
    CVar aa{L"r.AntiAliasingMethod"},pct{L"r.ScreenPercentage"},taau{L"r.TemporalAA.Upsampling"};
    bool owned=false,scaleOwned=false;
    float scale=100.f;
    bool retryAA=false,retryUpsampling=false,retryScale=false;

    bool maintain()const{
        // Variable::set only issues a console command if the current value changed.
        // FG needs an output-sized temporal pass but must leave the user's scale alone.
        return !owned||(aa.set(2)&&taau.set(1)&&(!scaleOwned||pct.set(scale)));
    }

    static bool restore(const CVar& v){
        v.restore();
        return std::abs(v.read(v.object)-v.saved)<0.0001f;
    }
    bool release(){
        if(!owned&&!retryAA&&!retryUpsampling&&!retryScale)return true;
        // Return the saved SetBy priority even when the numeric value already
        // matches. Retry only failed restores, never settings returned to UE.
        const bool hadAA=owned,hadScale=scaleOwned;
        if(scaleOwned||retryScale)retryScale=!restore(pct);
        if(owned||retryUpsampling)retryUpsampling=!restore(taau);
        if(owned||retryAA)retryAA=!restore(aa);
        owned=scaleOwned=false;
        if(retryAA||retryUpsampling||retryScale){
            trace("UE temporal settings restore failed");return false;
        }
        if(!hadAA)trace("deferred UE settings restore completed");
        else if(hadScale)trace("restored AA=%g upsampling=%g percentage=%g",aa.saved,taau.saved,pct.saved);
        else trace("restored AA=%g upsampling=%g",aa.saved,taau.saved);
        return true;
    }
    bool apply(const nv::Settings& s,Backend& backend,uint32_t w,uint32_t h){
        if(!needsImage(s))return release();
        if(!owned&&!release())return false; // Never snapshot an unresolved override.
        const bool automatic=s.mode!=nv::Mode::Off;
        if(automatic){
            nv::Dimensions d{};
            if(!w||!h||!backend.optimal(s.mode,w,h,d)||!d.width||!d.height||d.width>w||d.height>h){
                trace("optimal failed %s",backend.status().message);
                release();return false;
            }
            // UE rounds the primary viewport up to whole pixels.
            scale=std::min(float(d.width)/w,float(d.height)/h)*100.f;
            if(scale<99.999f)scale-=0.0001f;
            trace("optimal %ux%u -> %ux%u, scale %.5f",d.width,d.height,w,h,scale);
        }
        if(!owned){
            if(!aa.snapshot()||!taau.snapshot()){trace("cannot snapshot UE AA settings");return false;}
            owned=true;
        }
        if(automatic&&!scaleOwned){
            // Snapshot on entry to DLSS, so edits made during FG-only are retained.
            if(!pct.snapshot()){trace("cannot snapshot UE render scale");release();return false;}
            scaleOwned=true;
        }else if(!automatic&&scaleOwned){
            if(!restore(pct)){trace("render scale restore failed");release();return false;}
            scaleOwned=false;
        }
        if(maintain())return true;
        trace("cannot apply UE temporal settings");
        release();return false;
    }
};
using TemporalSettings=TemporalSettingsFor<Variable,nv::Backend,log>;
}
