#pragma once
#include "game.h"
#include "renderer.h"
#include "choices.h"
#include <string_view>
namespace abf::options {
// Build 27221829 only. Native UMG objects are accessed on the game thread.
template<class R,class... T>
inline R ue(uintptr_t offset,T... args){
    return reinterpret_cast<R(*)(T...)>(base+offset)(args...);
}
struct Name {
    wchar_t chars[1024];
    explicit Name(void* obj,size_t offset=0x18) {
        chars[0]=0;
        if(obj)ue<uint32_t>(0x010D6470,static_cast<byte*>(obj)+offset,chars,1024u);
    }
    std::wstring_view str() const{return chars;}
};
inline void* type(void* obj){return obj?field<void*>(obj,0x10):nullptr;}
inline bool is(void* obj,std::wstring_view name){return Name(type(obj)).str()==name;}
struct Weak {
    int index=-1,serial=0;
    void set(void* obj){ue<void>(0x012FC950,this,obj);}
    void* get() const{return index<0?nullptr:ue<void*>(0x01300160,this);}
};
struct Slots {void** data;int size,cap;};
struct Children {
    void** data=nullptr;
    int size=0,cap=0;
    explicit Children(void* owner) {
        if(auto* tree=field<void*>(owner,0x278))ue<void>(0x030A1BD0,tree,this);
    }
    ~Children(){if(data)ue<void>(0x00F8FEF0,data);}
    Children(const Children&)=delete;
    Children& operator=(const Children&)=delete;
    void** begin()const{return data;}
    void** end()const{return size>0?data+size:data;}
    void* find(std::wstring_view id,std::wstring_view kind)const{
        for(auto* w:*this)if(w&&Name(w).str()==id&&is(w,kind))return w;
        return nullptr;
    }
};
struct String {
    const wchar_t* data=nullptr;
    int size=0,cap=0;
    std::wstring_view view()const{return data&&size>0&&size<=cap?std::wstring_view(data,size-1):std::wstring_view{};}
};
struct Text {void* content;uint64_t flags;};
inline void label(void* obj,const wchar_t* value,bool tooltip=false){
    struct View{const wchar_t* s;int n;int zero;};
    View v{value,int(wcslen(value)),0};
    Text text{};
    ue<void*>(0x00FCAE30,&text,&v);
    if(tooltip){
        ue<void>(0x03073D20,obj,&text);
        ue<void>(0x00FC5D10,&text);
    }else{
        // MS x64 passes an owning FText argument indirectly. SetText destroys it.
        ue<void>(0x030733D0,obj,&text);
    }
}
inline void* fresh(void* cls,void* outer){
    alignas(16) byte params[0x90]{};
    ue<void>(0x012DC590,params,cls);
    field<void*>(params,8)=outer;
    field<uint32_t>(params,0x18)=0x40u; // RF_Transient
    return ue<void*>(0x012F61F0,params);
}
inline void* add(void* panel,void* child){return ue<void*>(0x03041530,panel,child);}
inline void copyStyle(void* dst,void* src,size_t offset,uintptr_t getter){
    auto* schema=ue<void*>(getter);
    ue<void>(0x0119D300,schema,static_cast<byte*>(dst)+offset,static_cast<byte*>(src)+offset,1);
}
inline void* combo(void* example,void* owner){
    auto* w=fresh(type(example),field<void*>(owner,0x278));
    if(!w)return nullptr;
    copyStyle(w,example,0x1a0,0x013D5320);
    copyStyle(w,example,0x800,0x013D59A0);
    copyStyle(w,example,0x1550,0x013D53E0);
    copyStyle(w,example,0x1cd8,0x0138AA60);
    std::memcpy(static_cast<byte*>(w)+0x1cc0,static_cast<byte*>(example)+0x1cc0,0x16);
    std::memcpy(static_cast<byte*>(w)+0x1d38,static_cast<byte*>(example)+0x1d38,0x15);
    return w;
}
inline void option(void* w,const wchar_t* value){
    int len=int(wcslen(value))+1;
    String s{value,len,len};
    ue<void>(0x02FCB6B0,w,&s);
}
inline void choose(void* w,int i){ue<void>(0x0300AA10,w,i);}
inline std::wstring_view selected(void* w){return field<String>(w,0x188).view();}
inline void (*originalConstruct)(void*);
inline void (*originalDestruct)(void*);

inline void visible(void* obj,byte v){
    if(obj&&ue<byte>(0x03055FD0,obj)!=v)ue<void>(0x03074310,obj,v);
}
struct NativeRow {
    Weak widget;
    byte before=4;
    bool hidden=false;
    void hide(bool active){
        auto* row=widget.get();
        if(!row||(!active&&!hidden))return;
        if(active&&!hidden)before=ue<byte>(0x03055FD0,row);
        visible(row,active?byte(1):before);
        hidden=active;
    }
};
struct Item {
    Weak row,control;
    Choices choices;
    void update(void* target,Choices next){
        if(choices.labels!=next.labels){
            if(choices.size)ue<void>(0x02FCF320,target);
            for(int n=0;n<next.size;++n)option(target,next.labels[n]);
            ue<void>(0x03070510,target,next.enabled);
        }
        choices=next;
        if(selected(target)!=choices.labels[choices.selected])choose(target,choices.selected);
    }
    bool make(void* page,void* root,void* rowClass,void* example,Field key,Choices values){
        // TSubclassOf is an indirect argument on the shipping MSVC ABI.
        auto* instance=ue<void*>(0x0309DED0,page,&rowClass,uint64_t(0));
        if(!instance)return false;
        Children parts(instance);
        auto* slot=parts.find(L"SettingContent",L"NamedSlot");
        auto* title=parts.find(L"Settings_Text",L"TextBlock");
        if(!slot||!title)return false;
        const bool readout=key==Field::Scale;
        auto* target=readout?fresh(type(title),field<void*>(instance,0x278)):combo(example,instance);
        if(!target)return false;
        if(readout){
            copyStyle(target,title,0x1c0,0x013D6390);
            copyStyle(target,title,0x1e8,0x0138AA60);
            field<float>(target,0x188)=6.f; // FMargin::Top within UTextLayoutWidget
            ue<void>(0x03070B00,target,byte(1));
            label(target,L"Auto");
        }else{
            field<float>(target,0x1cd0)=360.f;
            field<bool>(target,0x1d4c)=true; // Keyboard focus for the native combo.
            update(target,values);
        }
        if(!add(slot,target)||!add(root,instance))return false;
        row.set(instance);control.set(target);
        label(title,rowTitles[unsigned(key)]);
        return true;
    }
};
// The native page can exist well before D3D initialization. Do not keep a
// pointer into an Unreal object across ticks or level changes without a serial.
struct Page {
    Weak video;
    Weak helpTitle,helpBody,helpPanel,helpImage,helpSwitcher;
    NativeRow scale,method,aaQuality;
    std::array<Item,count> items{};
    unsigned epoch=0,iw=0,ih=0;
    bool watching=false,mounted=false,failed=false;
    int hover=-1;
    void description(int which){
        const bool changed=which!=hover;
        hover=which;
        if(which<0)return; // Like native rows, retain the last tip until UE changes it.
        auto* title=helpTitle.get();
        auto* body=helpBody.get();
        if(!title||!body)return;
        // Photo comparisons belong only to the game option that generated them.
        // The game's next hover event will set its own image and visibility again.
        // A native row can finish hiding its description a few ticks after the
        // pointer has moved on. Recheck visibility while the new row owns hover.
        visible(helpImage.get(),1);visible(helpPanel.get(),4);visible(helpSwitcher.get(),4);
        visible(title,4);visible(body,4);
        if(!changed)return;
        label(title,titles[which]);label(body,hints[which]);
    }
    void detach(){
        description(-1);scale.hide(false);method.hide(false);aaQuality.hide(false);
        for(auto& item:items)if(auto* row=item.row.get())ue<void>(0x0306C910,row);
        mounted=false;
    }
    bool mount(void* page,const nv::Settings& current,const nv::Capabilities& caps,const nv::Status& status,unsigned w,unsigned h){
        Children top(page);
        void* root=nullptr;
        void* cls=nullptr;
        void* example=nullptr;
        for(auto* cat:top)if(is(cat,L"W_SettingSubCategory_C")){
            Children group(cat);
            auto* parent=group.find(L"VerticalBox_21",L"VerticalBox");
            if(!parent)continue;
            for(auto* row:group)if(is(row,L"SettingRow_C")){
                Children parts(row);
                auto* slot=parts.find(L"SettingContent",L"NamedSlot");
                if(!slot)continue;
                const auto& slots=field<Slots>(slot,0x178);
                auto* content=slots.size==1&&slots.data&&slots.data[0]?field<void*>(slots.data[0],0x30):nullptr;
                const auto kind=Name(type(content));
                const auto name=kind.str();
                if(name!=L"StyledComboBoxSetting_C"&&name!=L"StyledSliderSetting_C"&&name!=L"DefaultRadioSelectSetting_C")continue;
                const Name setting(content,0x2e0);
                auto id=setting.str();
                if(id==L"Video.ScreenPercentage")scale.widget.set(row);
                if(id==L"Video.AntiAliasingMethod")method.widget.set(row);
                if(id==L"sg.AntiAliasingQuality")aaQuality.widget.set(row);
                if(id==L"r.setres"&&name==L"StyledComboBoxSetting_C"){
                    Children controls(content);
                    example=controls.find(L"ComboBox",L"ComboBoxString");
                    cls=type(row);root=parent;
                }
            }
        }
        if(!root||!example||!cls||!scale.widget.get()||!method.widget.get())return false;
        for(unsigned n=0;n<count;n++){
            auto key=Field(n);
            if(!items[n].make(page,root,cls,example,key,menu(key,current,caps,status,w,h)))return false;
        }
        mounted=true;
        log("native graphics menu ready");
        return true;
    }
    void refresh(Renderer& host,uint32_t tick){
        if(!watching||failed||!host.api||!host.epoch||tick%3)return;
        auto* owner=video.get();
        if(!owner){watching=false;return;}
        bool sync=epoch!=host.epoch||!mounted;
        const auto current=host.active;
        const bool autoScale=current.mode!=nv::Mode::Off;
        if(sync){
            const auto caps=host.api->capabilities();
            const auto status=host.api->status();
            if(!mounted&&!mount(owner,current,caps,status,host.width,host.height)){
                detach();failed=true;log("native video controls unavailable, use F8");return;
            }
            for(unsigned i=0;i<count;++i)if(Field(i)!=Field::Scale){
                if(auto* target=items[i].control.get())
                    items[i].update(target,menu(Field(i),current,caps,status,host.width,host.height));
            }
            epoch=host.epoch;iw=ih=0;
            scale.hide(autoScale);method.hide(needsImage(current));aaQuality.hide(autoScale);
            visible(items[unsigned(Field::Scale)].row.get(),autoScale?4:1);
        }
        const unsigned x=host.inputWidth,y=host.inputHeight,width=host.width;
        if(autoScale&&(sync||x!=iw||y!=ih)){
            iw=x;ih=y;
            wchar_t value[80]{};
            if(x&&y&&width)swprintf_s(value,L"%.1f%%   (%u x %u)",100.0*x/width,x,y);
            else wcscpy_s(value,L"Auto");
            if(auto* text=items[unsigned(Field::Scale)].control.get())label(text,value);
        }
        auto next=current;
        int focused=-1;
        for(unsigned i=0;i<count;++i){
            auto& item=items[i];
            auto* target=item.control.get();
            auto* row=item.row.get();
            if(!row||!target){detach();failed=true;log("video controls expired");return;}
            if(ue<bool>(0x03058810,row)||ue<bool>(0x03058810,target))focused=int(i);
            if(!sync&&Field(i)!=Field::Scale&&change(next,Field(i),item.choices,selected(target))){
                host.submitSettings(next);
                log("native graphics change field=%u mode=%u reflex=%u fg=%u dynamic=%d",i,
                    unsigned(next.mode),unsigned(next.reflex),next.multiplier,int(next.dynamicMFG));
                break;
            }
        }
        description(focused);
    }
};
inline Page activePage;
inline void construct(void* self){
    originalConstruct(self);
    const Name kind(type(self));
    if(kind.str()==L"W_SettingsPage_Video_C"){
        if(activePage.video.get()!=self){
            activePage=Page{};
            activePage.video.set(self);
        }
        activePage.watching=true;
        activePage.epoch=0;activePage.hover=-1;
    }else if(kind.str()==L"W_SettingsMenu_C"){
        Children all(self);
        if(all.find(L"W_SettingsPage_Video",L"W_SettingsPage_Video_C")!=activePage.video.get())return;
        if(auto* hint=all.find(L"W_DescriptiveSettingDisplay",L"W_DescriptiveSettingDisplay_C")){
            Children content(hint);
            activePage.helpPanel.set(hint);
            activePage.helpSwitcher.set(all.find(L"DisplayDesc_WidgetSwitcher",L"WidgetSwitcher"));
            activePage.helpImage.set(content.find(L"Image_172",L"Image"));
            activePage.helpTitle.set(content.find(L"DisplayTextLabel",L"TextBlock"));
            activePage.helpBody.set(content.find(L"DisplayDescText",L"TextBlock"));
        }
    }
}
inline void destruct(void* self){
    if(activePage.watching&&activePage.video.get()==self)activePage.watching=false;
    originalDestruct(self);
}
}
