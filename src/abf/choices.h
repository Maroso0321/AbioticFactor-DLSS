#pragma once
#include "nv/streamline.h"
#include <algorithm>
#include <array>
#include <string_view>

namespace abf::options {
// Keep native widget indices private. Stored settings always use SDK-independent values.
enum class Field : unsigned { Quality, Scale, Generation, Latency, Count };
constexpr unsigned count=unsigned(Field::Count);
constexpr const wchar_t* rowTitles[]{L"NVIDIA DLSS",L"RESOLUTION SCALE (AUTO)",L"FRAME GENERATION",L"NVIDIA REFLEX"};
constexpr const wchar_t* titles[]{L"NVIDIA DLSS",L"Resolution Scale (Auto)",L"Frame Generation",L"NVIDIA Reflex"};
constexpr const wchar_t* hints[]{
    L"Quality preserves more detail. Balanced and Performance increase speed. DLAA smooths edges at full resolution.\n\nTurn DLSS off for manual scaling. Turn Frame Generation off as well to restore the game's anti-aliasing method.",
    L"The percentage compares the internal render width with your display width. DLSS adjusts the number of pixels rendered without changing your display resolution.\n\nTo adjust the scale manually, set NVIDIA DLSS to Off.",
    L"Adds frames between rendered frames for smoother motion. Dynamic MFG adjusts the multiplier automatically.\n\nFrame generation turns on Reflex. It can pause during loading or while the game is in the background.",
    L"Reduces input latency. On + Boost keeps GPU clocks higher and may increase power use.\n\nTurning Reflex off also turns frame generation off."
};
struct Choices {
    std::array<const wchar_t*,7> labels{};
    int size=0,selected=0;
    bool enabled=false;
    int lookup(std::wstring_view text)const{
        for(int i=0;i<size;i++)if(text==labels[i])return i;
        return -1;
    }
    void append(const wchar_t* value,bool checked=false){
        if(checked)selected=size;
        labels[size++]=value;
    }
};
inline Choices menu(Field key,const nv::Settings& s,const nv::Capabilities& c,
                    const nv::Status& status,unsigned w,unsigned h){
    Choices a;
    switch(key){
    case Field::Quality:
        a.enabled=status.ready&&c.dlss;
        if(a.enabled){
            for(auto v:{L"Off",L"DLAA",L"DLSS Quality",L"DLSS Balanced",L"DLSS Performance",L"DLSS Ultra Performance"})a.append(v);
            if(s.mode<=nv::Mode::UltraPerformance)a.selected=int(s.mode);
        }break;
    case Field::Generation:
        a.enabled=nv::canGenerateFrames(c,status,w,h);
        if(a.enabled){
            constexpr const wchar_t* names[]{L"Off",L"2x FG",L"3x MFG",L"4x MFG",L"5x MFG",L"6x MFG"};
            for(unsigned n=1;n<=std::min(6u,c.maxMultiplier);n++)a.append(names[n-1],!s.dynamicMFG&&s.multiplier==n);
            if(c.dynamicMFG)a.append(L"Dynamic MFG",s.dynamicMFG);
        }break;
    case Field::Latency:
        a.enabled=status.ready&&c.reflex;
        if(a.enabled){
            for(auto v:{L"Off",L"On",L"On + Boost"})a.append(v);
            if(s.reflex<=nv::Reflex::Boost)a.selected=int(s.reflex);
        }break;
    default:break;
    }
    if(!a.size)a.append(L"Unavailable");
    return a;
}
inline bool change(nv::Settings& s,Field key,const Choices& a,std::wstring_view text){
    const int index=a.lookup(text);
    if(!a.enabled||index<0||index==a.selected)return false;
    switch(key){
    case Field::Quality:s.mode=nv::Mode(index);break;
    case Field::Generation:
        s.dynamicMFG=text==L"Dynamic MFG";
        s.multiplier=s.dynamicMFG?1u:unsigned(index+1);
        if(index&&s.reflex==nv::Reflex::Off)s.reflex=nv::Reflex::On;
        break;
    case Field::Latency:
        s.reflex=nv::Reflex(index);
        if(!index){s.multiplier=1;s.dynamicMFG=false;}
        break;
    default:return false;
    }
    return true;
}
}
