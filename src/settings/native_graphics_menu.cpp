#include "src/settings/native_graphics_menu.h"
#include "src/settings/native_menu_navigation.h"
#include "src/settings/native_menu_highlight.h"
#include "src/renderer/shared/diagnostics.h"
#include "third_party/minhook/include/MinHook.h"
#include <intrin.h>
#include <atomic>
#include <array>
#include <algorithm>
#include <cstring>
#include <memory>
#include <sstream>
#include <vector>
#include <chrono>

extern "C" {void* P5RNativeMenuSpriteOriginal{};void P5RNativeMenuSpriteBridge();}
namespace p5rvr::menu {
namespace {
constexpr size_t objectBytes=0x260,stateBytes=0x958;
template<class T>T field(const void* p,size_t offset){T value{};memcpy(&value,static_cast<const std::byte*>(p)+offset,sizeof(value));return value;}
template<class T>void put(void* p,size_t offset,T value){memcpy(static_cast<std::byte*>(p)+offset,&value,sizeof(value));}
template<class T>T native(uintptr_t rva){return reinterpret_cast<T>(game_base+rva);}
float constant(uintptr_t rva){return field<float>(reinterpret_cast<void*>(game_base+rva),0);}
float canvas_scale(){return field<uint32_t>(reinterpret_cast<void*>(game_base+0x293cfdc),0)==1?1.f:1.5f;}
using Initialize=void*(__fastcall*)(void*,void*);
using Step=void*(__fastcall*)(void*,void*,const int32_t*);
using Draw=void*(__fastcall*)(void*,void*);
using Change=void(__fastcall*)(void*,int32_t);
using Dirty=bool(__fastcall*)(void*);
using Destruct=void*(__fastcall*)(void*);
using List=int32_t(__fastcall*)(void*,const NativeListRequest*,int32_t*,int32_t*,bool);
using Text=int32_t(__fastcall*)(float,float,float,uint32_t,uintptr_t,uint8_t,const char*,uint32_t,uintptr_t,float);
using Footer=void(__fastcall*)(void*,const float*,uint8_t);
using Tail=void(__fastcall*)(void*);
using Choice=void(__fastcall*)(const void*,const int32_t*);
using Sprite=void(__fastcall*)(void*,uint32_t,float,float,float,uint8_t,uint8_t,uint8_t,uint8_t,float,float,float,float,float);
using Quad=void(__fastcall*)(float,float,float,const float*,uint8_t,uint8_t,uint8_t,uint8_t,float,float,float);
using Scrollbar=void(__fastcall*)(float,float,float,float,uintptr_t,uintptr_t,uint8_t,float,uint16_t,uint16_t,uint16_t);
using Ribbon=void(__fastcall*)(void*,float,float,float,uint8_t);
Initialize initializeOriginal{};Step stepOriginal{},applyOriginal{};Draw drawOriginal{};Change changeOriginal{},previewOriginal{};Dirty dirtyOriginal{};Destruct destructOriginal{};List listOriginal{};Text textOriginal{};Footer footerOriginal{};
Tail tailOriginal{};
Ribbon ribbonOriginal{};
std::filesystem::path iniPath;PrepareSettings applyService;
std::atomic<bool> enabled{};
std::string display_value(size_t,const std::string&);
struct DrawValue {std::string text;std::array<int32_t,3> choice{};};
struct DrawModel {Viewport view;std::vector<DrawValue> values;std::string error;bool editing{};};
struct Session {
    void* object;
    SettingsTransaction transaction;
    NativeMenuNavigation navigation;
    std::atomic<std::shared_ptr<const DrawModel>> drawing;
    std::string error;
    bool changed{true};
    bool editing{};size_t previousLocal{};bool moved{};
    NativeMenuHighlight highlight;
    explicit Session(void* p):object(p),transaction(iniPath),navigation(menu_setting_rows().size(),size_t(std::clamp(field<int32_t>(field<void*>(p,0x88),0x218),0,6))),editing((field<uint32_t>(field<void*>(p,0x88),0x1c)&1u)!=0){}
    void publish(){if(!changed)return;auto model=std::make_shared<DrawModel>();model->view=navigation.viewport();model->error=error;model->editing=editing;for(size_t i=0;i<settings().size();++i){
        const auto& setting=settings()[i];const auto& value=transaction.value(i);DrawValue drawn;drawn.text=display_value(i,value);
        if(setting.kind==SettingKind::Number){const auto n=std::stod(value);drawn.choice[1]=3;drawn.choice[0]=n<=setting.minimum?0:n>=setting.maximum?2:1;}
        else{const auto choices=setting_choices(setting);drawn.choice[0]=int32_t(std::find(choices.begin(),choices.end(),value)-choices.begin());drawn.choice[1]=int32_t(choices.size());}
        model->values.push_back(std::move(drawn));}drawing.store(std::move(model));changed=false;}
};
std::atomic<std::shared_ptr<Session>> active;
thread_local Session* updating{};
thread_local bool probingChange{};
struct DrawContext {std::shared_ptr<const DrawModel> model;void* object{};void* state{};const char* value{};NativeMenuHighlight* highlight{};};
thread_local DrawContext* drawing{};
struct Updating {Session* old{updating};explicit Updating(Session* next){updating=next;}~Updating(){updating=old;}};
std::shared_ptr<Session> matching(void* object){auto s=active.load();return s&&s->object==object?s:nullptr;}
void problem(Session& s,const std::exception& e){s.error=e.what();s.changed=true;log("NATIVE_GRAPHICS_MENU error=%s pending=RETAINED",e.what());}

std::string display_value(size_t row,const std::string& value){return setting_display_value(settings()[row],value);}
std::string help_text(const DrawModel& model){
    if(model.view.selected<7&&model.error.empty())return {};
    const std::string full=!model.error.empty()?model.error:std::string(menu_description(settings()[menu_setting_rows()[model.view.selected-7]]));
    return full;
}
void font(float x,float y,float scale,uint32_t rgba,const char* text){const auto factor=canvas_scale();textOriginal(x*factor,y*factor,scale,rgba,0,0,text,2,0,0);}
void draw_brightness(void* object,float x,float y){

    auto source=field<void*>(reinterpret_cast<void*>(game_base+0x286ebc8),0);
    auto slider=field<void*>(object,0x240);const auto position=field<float>(slider,0x74)+field<float>(slider,0x68);
    const auto q=native<Quad>(0x15991a0);auto rectangles=reinterpret_cast<const float*>(game_base+0x18852d0);
    q(x,y,.5f,rectangles,255,255,255,255,1,1,0);q(x,y,.5f,rectangles+8,0,0,0,255,1,1,0);q(x,y,.5f,rectangles+16,120,120,120,255,1,1,0);

    const auto star=x+(position-constant(0x199f064))*constant(0x199d850)*constant(0x199f908)+constant(0x199f5e0);
    native<Sprite>(0x1591f20)(source,0x1cc,star,y+constant(0x199f340),.5f,255,255,255,255,1,1,field<float>(object,0x248),0,0);
    native<Sprite>(0x1591ce0)(source,0x1d0,x-1,y+constant(0x199eb28),.5f,255,255,255,255,1,1,0,0,0);
    native<Sprite>(0x1591ce0)(source,0x1cf,x+constant(0x199fb80),y+constant(0x199eb28)-constant(0x199edd0),.5f,255,255,255,255,1,1,0,0,0);
}
void rows(DrawContext& context){
    const auto& model=*context.model;const auto x=field<float>(context.state,4),y=field<float>(context.state,8);
    const auto itemTable=field<const std::byte*>(reinterpret_cast<void*>(game_base+0x28c41f8),0);
    constexpr unsigned labelIds[]{31,32,33,34,35,37,38};
    for(size_t physical=0;physical<model.view.count();++physical){
        const auto logical=model.view.logical(physical);const float dx=float(physical)*10,dy=float(physical)*54;
        const char* label=logical<7?reinterpret_cast<const char*>(itemTable+0x30+64*labelIds[logical]):settings()[menu_setting_rows()[logical-7]].label;
        const auto labelX=x+713+dx,labelY=y+199+dy;
        font(labelX+1,labelY+1,.5f,0x000000ff,label);font(labelX,labelY,.5f,0xffffffff,label);
        const auto valueX=x+726+dx,valueY=y+187+dy;
        if(logical==3){draw_brightness(context.object,valueX,valueY);continue;}
        alignas(8) std::array<std::byte,0x20> descriptor{};put(descriptor.data(),0,static_cast<std::byte*>(context.state)+0x10);put(descriptor.data(),8,valueX);put(descriptor.data(),12,valueY);put(descriptor.data(),16,.5f);put(descriptor.data(),20,uint32_t(0xffffff00));put(descriptor.data(),24,uint8_t(255));put(descriptor.data(),28,uint32_t(physical));
        int32_t choice[3]{};std::string value;
        if(logical<7){choice[0]=field<int32_t>(context.object,0xa0+logical*4);choice[1]=field<int32_t>(reinterpret_cast<void*>(game_base+0x1885350),logical*4);if(choice[0]<0||choice[0]>=choice[1]||choice[1]>7)continue;choice[2]=field<int32_t>(reinterpret_cast<void*>(game_base+0x1885370),(logical*7+choice[0])*4);}
        else{
            const auto& rendered=model.values[menu_setting_rows()[logical-7]];value=rendered.text;
            std::copy(rendered.choice.begin(),rendered.choice.end(),choice);
            context.value=value.c_str();
        }
        native<Choice>(model.editing&&logical==model.view.selected?0xc43600:0xc43850)(descriptor.data(),choice);context.value=nullptr;
    }
    if(model.view.total>7){
        const auto animation=field<float>(context.state,0x738);
        native<Scrollbar>(0xc51e60)(x+constant(0x19a0f74)-animation*constant(0x19a1a58),y+constant(0x19a0260)+animation*constant(0x199e6b8),.5f,0,0,0,255,constant(0x19a1e08),uint16_t(model.view.first),7,uint16_t(model.view.total));
    }
}

void* __fastcall initialize(void* object,void* parameters){auto result=initializeOriginal(object,parameters);if(!enabled.load())return result;try{auto s=std::make_shared<Session>(object);s->publish();active.store(std::move(s));log("NATIVE_GRAPHICS_MENU opened settings=%zu storage=OWNED commit=NATIVE_OK",menu_setting_rows().size());}catch(const std::exception& e){log("NATIVE_GRAPHICS_MENU open_rejected=%s",e.what());}return result;}
void* __fastcall step(void* object,void* output,const int32_t* message){
    auto s=matching(object);if(!s)return stepOriginal(object,output,message);Updating context(s.get());
    if(message&&message[0]==-3){s->editing=true;s->changed=true;}if(message&&message[0]==-4){s->editing=false;s->changed=true;}
    auto result=stepOriginal(object,output,message);
    try{
        if(s->moved){auto state=field<std::byte*>(object,0x88);native<void(__fastcall*)(void*,uint16_t,uint16_t,uint16_t)>(0x15987a0)(state+0x670,uint16_t(s->navigation.viewport().local_selection()),uint16_t(s->previousLocal),uint16_t(NativeMenuNavigation::gameRows));s->moved=false;}
        s->publish();
    }catch(const std::exception& e){problem(*s,e);}return result;
}
int32_t __fastcall list(void* widget,const NativeListRequest* request,int32_t* local,int32_t* first,bool includeOk){
    auto s=updating;if(!s||widget!=field<void*>(s->object,0x230))return listOriginal(widget,request,local,first,includeOk);
    const auto before=s->navigation.selected();s->previousLocal=s->navigation.viewport().local_selection();auto extended=s->navigation.request(*request);int32_t nextLocal{},nextFirst{};

    struct CountScope{void* widget;int32_t old;explicit CountScope(void* p,int32_t total):widget(p),old(field<int32_t>(p,0x20)){put(p,0x20,total);}~CountScope(){put(widget,0x20,old);}};
    int32_t result{};{CountScope count(widget,int32_t(s->navigation.viewport().total));result=listOriginal(widget,&extended,&nextLocal,&nextFirst,includeOk);}
    try{s->navigation.accept(nextLocal,nextFirst);s->moved=before!=s->navigation.selected();s->changed|=s->moved;}catch(const std::exception& e){problem(*s,e);}

    *local=s->navigation.game_callback_row();*first=0;return result;
}
void __fastcall preview(void* object,int32_t index){if(probingChange)return;if(auto s=matching(object);s&&index==0&&reinterpret_cast<uintptr_t>(_ReturnAddress())==game_base+0xc3512a){try{s->transaction.menu_defaults();s->changed=true;}catch(const std::exception& e){problem(*s,e);}}previewOriginal(object,index);}
void __fastcall change(void* object,int32_t index){
    auto s=updating;if(!s||s->object!=object||!s->navigation.selected_mod()){changeOriginal(object,index);return;}
    try{
        const auto row=menu_setting_rows()[s->navigation.setting_row()];alignas(16) std::array<std::byte,objectBytes> shadow{};alignas(16) std::array<std::byte,stateBytes> state{};memcpy(shadow.data(),object,shadow.size());memcpy(state.data(),field<void*>(object,0x88),state.size());put(shadow.data(),0x88,state.data());

        const auto old=1;put(shadow.data(),0xa0,int32_t(old));probingChange=true;changeOriginal(shadow.data(),0);probingChange=false;
        const auto next=field<int32_t>(shadow.data(),0xa0);if(next!=old){s->transaction.adjust(row,next<old?-1:1);s->error.clear();s->changed=true;}
    }catch(const std::exception& e){probingChange=false;problem(*s,e);}
}
bool __fastcall dirty(void* object){const auto result=dirtyOriginal(object);auto s=matching(object);return result||(s&&s->transaction.dirty());}
void* __fastcall draw(void* queue,void* object){
    auto s=matching(object);auto model=s?s->drawing.load():nullptr;if(!model)return drawOriginal(queue,object);
    alignas(16) std::array<std::byte,objectBytes> shadow{};alignas(16) std::array<std::byte,stateBytes> state{};memcpy(shadow.data(),object,shadow.size());memcpy(state.data(),field<void*>(object,0x88),state.size());put(shadow.data(),0x88,state.data());put(state.data(),0x50,int32_t(0));put(state.data(),0x218,int32_t(model->view.local_selection()));put(state.data(),0x21c,int32_t(0));
    DrawContext context{std::move(model),shadow.data(),state.data(),nullptr,&s->highlight};const auto previous=drawing;drawing=&context;auto result=drawOriginal(queue,shadow.data());drawing=previous;

    memcpy(static_cast<std::byte*>(field<void*>(object,0x88))+0x670,state.data()+0x670,0x130);return result;
}
void __fastcall ribbon(void* common,float x,float y,float scale,uint8_t alpha){
    if(drawing&&common==static_cast<std::byte*>(drawing->state)+0x10){
        const auto now=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto slot=float(drawing->highlight->sample(drawing->model->view.local_selection(),now));

        put(common,0x658,260.f+10.f*slot);put(common,0x65c,182.f+54.f*slot);
    }
    ribbonOriginal(common,x,y,scale,alpha);
}
void __fastcall tail(void* object){
    if(!drawing||object!=drawing->object){tailOriginal(object);return;}
    const auto& model=*drawing->model;
    alignas(8) std::array<std::byte,0x60> widget{};memcpy(widget.data(),field<void*>(object,0x230),widget.size());put(widget.data(),0x58,int32_t(0));put(widget.data(),0x5c,model.editing?int32_t(model.view.local_selection()):-1);
    const auto realWidget=field<void*>(object,0x230);put(object,0x230,widget.data());
    const auto regions=field<void**>(widget.data(),0x38);bool brightnessVisible{};
    for(size_t physical=0;physical<model.view.count();++physical){
        const auto shape=field<const float*>(regions[physical],0x58);const float position[]{shape[0],shape[1]};
        if(model.view.logical(physical)==3){native<void(__fastcall*)(void*,const float*)>(0x173f260)(field<void*>(object,0x240),position);brightnessVisible=true;}
        else{native<void(__fastcall*)(void*,const float*,uint32_t)>(0xc34160)(object,position,uint32_t(physical));native<void(__fastcall*)(void*,uint32_t)>(0xc340c0)(object,uint32_t(physical));}
    }
    const auto slider=field<void*>(object,0x240);for(const auto offset:{0x38u,0x60u}){auto shape=field<std::byte*>(slider,offset);auto flags=field<uint32_t>(shape,0x40);put(shape,0x40,brightnessVisible&&model.editing?flags&~1u:flags|1u);}
    put(object,0x230,realWidget);
}
void __fastcall footer(void* state,const float* base,uint8_t dark){if(drawing&&state==static_cast<std::byte*>(drawing->state)+0x10){try{rows(*drawing);}catch(const std::exception& e){drawing->value=nullptr;log("NATIVE_GRAPHICS_MENU draw_rejected=%s",e.what());}}footerOriginal(state,base,dark);}
int32_t __fastcall text(float x,float y,float scale,uint32_t color,uintptr_t a,uint8_t format,const char* string,uint32_t style,uintptr_t b,float rotation){
    std::string replacement;if(drawing){const auto table=field<uintptr_t>(reinterpret_cast<void*>(game_base+0x28c4218),0);const auto address=reinterpret_cast<uintptr_t>(string);if(address>=table+0x30&&address<table+0x30+46*128)replacement=help_text(*drawing->model);}
    if(!replacement.empty()){

        const auto layout=layout_menu_help(replacement);replacement=layout.text;scale*=layout.scale;
        size_t begin{};int32_t result{};float baseline=y;
        do{const auto end=replacement.find('\n',begin);const auto line=replacement.substr(begin,end==std::string::npos?end:end-begin);result=textOriginal(x,baseline,scale,color,a,format,line.c_str(),style,b,rotation);if(end==std::string::npos)break;begin=end+1;baseline+=24.f*canvas_scale();}while(begin<replacement.size());
        return result;
    }
    return textOriginal(x,y,scale,color,a,format,replacement.empty()?string:replacement.c_str(),style,b,rotation);
}
void* __fastcall apply(void* object,void* output,const int32_t* message){
    if(auto s=matching(object);s&&message&&message[0]==-3&&s->transaction.dirty()){
        try{s->transaction.apply(applyService);s->error.clear();s->changed=true;}
        catch(const std::exception& e){problem(*s,e);s->publish();

            struct Transition{void* callback;void* reserved;void* destroy;bool enabled;};
            const Transition next{reinterpret_cast<void*>(game_base+0xc35570),nullptr,reinterpret_cast<void*>(game_base+0xcfd70),true};
            native<void(__fastcall*)(void*,void*,const Transition*)>(0x123ba0)(static_cast<std::byte*>(object)+0x38,object,&next);
            native<void(__fastcall*)(void*)>(0x1244d0)(output);return output;
        }
    }
    return applyOriginal(object,output,message);
}
void* __fastcall destruct(void* object){if(auto s=matching(object))active.store(nullptr);return destructOriginal(object);}
}

extern "C" bool P5RNativeMenuTryValueSprite(const std::byte* registers,const std::byte* stack)noexcept{
    if(!drawing||!drawing->value)return false;
    try{
        const auto string=drawing->value;drawing->value=nullptr;
        const auto color=(uint32_t(field<uint8_t>(stack,0x30))<<24)|(uint32_t(field<uint8_t>(stack,0x38))<<16)|(uint32_t(field<uint8_t>(stack,0x40))<<8)|field<uint8_t>(stack,0x48);
        const auto scale=std::min(field<float>(stack,0x28),150.f/std::max(1.f,float(strlen(string))*21.f));

        const auto halfWidth=float(strlen(string))*21.f*scale*.5f;
        font(field<float>(registers,64)+halfWidth,field<float>(registers,80)-24.f*scale,scale,color,string);drawing->value=string;return true;
    }catch(...){drawing->value=nullptr;return true;}
}

bool install_native_graphics_menu(const std::filesystem::path& ini,PrepareSettings prepare){
    if(!prepare||!game_base)return false;
    struct Hook{uintptr_t rva;const char* expected;void* callback;void** original;};
    const Hook hooks[]{
        {0xc35ec0,"488bc448895808488968104889701848",reinterpret_cast<void*>(&initialize),reinterpret_cast<void**>(&initializeOriginal)},
        {0xc35570,"4055564156488d6c24b94881ecd00000",reinterpret_cast<void*>(&step),reinterpret_cast<void**>(&stepOriginal)},
        {0x1738d60,"48895c241048896c2418488974242041",reinterpret_cast<void*>(&list),reinterpret_cast<void**>(&listOriginal)},
        {0xc33d00,"48895c241048896c2418565741564883",reinterpret_cast<void*>(&change),reinterpret_cast<void**>(&changeOriginal)},
        {0xc337e0,"40534883ec204863c2488bd948638c81",reinterpret_cast<void*>(&preview),reinterpret_cast<void**>(&previewOriginal)},
        {0xc33e60,"0fbe05fdb3ca014c8bc1440fbf0dfcb3",reinterpret_cast<void*>(&dirty),reinterpret_cast<void**>(&dirtyOriginal)},
        {0xc323e0,"488bc448895808488950105556574154",reinterpret_cast<void*>(&draw),reinterpret_cast<void**>(&drawOriginal)},
        {0xc279c0,"4883ec688b510c41ba7c000000f30f58",reinterpret_cast<void*>(&ribbon),reinterpret_cast<void**>(&ribbonOriginal)},
        {0xc43c50,"488bc453554155415641574881ecd000",reinterpret_cast<void*>(&footer),reinterpret_cast<void**>(&footerOriginal)},
        {0xc33560,"41564883ec504883b928020000004c8b",reinterpret_cast<void*>(&tail),reinterpret_cast<void**>(&tailOriginal)},
        {0x163a250,"48895c24084889742410574883ec708b",reinterpret_cast<void*>(&text),reinterpret_cast<void**>(&textOriginal)},
        {0x1591f20,"e91bcbd113e70f8696220300ccccfa21",reinterpret_cast<void*>(&P5RNativeMenuSpriteBridge),&P5RNativeMenuSpriteOriginal},
        {0xc34e00,"48895c24084889742410574883ec4041",reinterpret_cast<void*>(&apply),reinterpret_cast<void**>(&applyOriginal)},
        {0xc35cd0,"48895c240848896c2410488974241848",reinterpret_cast<void*>(&destruct),reinterpret_cast<void**>(&destructOriginal)}
    };

    for(const auto& h:hooks){const auto count=strlen(h.expected)/2;std::array<uint8_t,16> actual{};if(count>actual.size()||!safe_copy(actual.data(),reinterpret_cast<void*>(game_base+h.rva),count))return false;for(size_t i=0;i<count;++i){unsigned byte{};if(sscanf_s(h.expected+2*i,"%2x",&byte)!=1||actual[i]!=byte){log("NATIVE_GRAPHICS_MENU signature_rejected rva=%llx",h.rva);return false;}}}
    iniPath=ini;applyService=std::move(prepare);const auto initialized=MH_Initialize();if(initialized!=MH_OK&&initialized!=MH_ERROR_ALREADY_INITIALIZED)return false;
    size_t created{};for(const auto& h:hooks){if(MH_CreateHook(reinterpret_cast<void*>(game_base+h.rva),h.callback,h.original)!=MH_OK)break;++created;}
    if(created!=std::size(hooks)){for(size_t i=0;i<created;++i)MH_RemoveHook(reinterpret_cast<void*>(game_base+hooks[i].rva));return false;}
    const auto disable=[&]{enabled=false;active.store(nullptr);for(const auto& h:hooks)MH_QueueDisableHook(reinterpret_cast<void*>(game_base+h.rva));MH_ApplyQueued();};
    for(const auto& h:hooks)if(MH_QueueEnableHook(reinterpret_cast<void*>(game_base+h.rva))!=MH_OK){disable();return false;}
    if(MH_ApplyQueued()!=MH_OK){disable();return false;}
    enabled.store(true);log("NATIVE_GRAPHICS_MENU ready rows=%zu visible=7 rendering=NATIVE_WIDGETS",7+menu_setting_rows().size());return true;
}
}
