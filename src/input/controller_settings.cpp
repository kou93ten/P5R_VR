#include "src/input/controller_input.h"
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <cctype>
namespace p5rvr::controllers {
namespace {
std::string trim(std::string s){auto a=s.find_first_not_of(" \t\r\n");return a==s.npos?"":s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);}
std::string lower(std::string s){for(auto& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
constexpr std::array<const char*,controlCount> controls{"leftlower","leftupper","rightlower","rightupper","leftstickclick","rightstickclick","leftgrip","rightgrip","lefttrigger","righttrigger"};
Output output(std::string text){static const std::map<std::string,Output> names{{"none",None},{"a",A},{"b",B},{"x",X},{"y",Y},{"lb",LB},{"rb",RB},{"lt",LT},{"rt",RT},{"l3",L3},{"r3",R3},{"start",Start},{"menu",Start},{"back",Back},{"view",Back},{"dpadup",Up},{"dpaddown",Down},{"dpadleft",Left},{"dpadright",Right}};auto i=names.find(lower(text));if(i==names.end())throw std::invalid_argument("Unknown VR controller Xbox output: "+text);return i->second;}
}
Settings read_settings(const std::filesystem::path& path){
    Settings s;std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("VR controller settings file unavailable");
    std::map<std::string,std::string> values;std::string line,section;bool first=true;
    while(std::getline(f,line)){if(first&&line.starts_with("\xef\xbb\xbf"))line.erase(0,3);first=false;line=trim(line.substr(0,line.find_first_of(";#")));if(line.empty())continue;if(line.front()=='['&&line.back()==']'){section=lower(trim(line.substr(1,line.size()-2)));continue;}
        if(section!="vrcontrollers"&&section!="vrcontrollerbindings")continue;auto eq=line.find('=');if(eq==line.npos)throw std::invalid_argument("VR controller INI entry needs =");auto key=section+"."+lower(trim(line.substr(0,eq)));if(!values.emplace(key,trim(line.substr(eq+1))).second)throw std::invalid_argument("Duplicate VR controller option: "+key);
    }
    auto take=[&](const std::string& key)->std::string{auto i=values.find(key);if(i==values.end())return {};auto v=i->second;values.erase(i);if(v.empty())throw std::invalid_argument("Empty VR controller option: "+key);return v;};
    auto boolean=[&](const char* key,uint32_t& out){auto v=lower(take(std::string("vrcontrollers.")+key));if(v.empty())return;if(v=="true"||v=="1")out=1;else if(v=="false"||v=="0")out=0;else throw std::invalid_argument(std::string("Invalid VR controller boolean: ")+key);};
    auto number=[&](const char* key,float& out,float lo,float hi){auto v=take(std::string("vrcontrollers.")+key);if(v.empty())return;size_t used{};out=std::stof(v,&used);if(used!=v.size()||!std::isfinite(out)||out<lo||out>hi)throw std::invalid_argument(std::string("Invalid VR controller number: ")+key);};
    auto integer=[&](const char* key,uint32_t& out,uint32_t lo,uint32_t hi){auto v=take(std::string("vrcontrollers.")+key);if(v.empty())return;if(!std::all_of(v.begin(),v.end(),[](unsigned char c){return std::isdigit(c);}))throw std::invalid_argument(std::string("Invalid VR controller integer: ")+key);auto n=std::stoul(v);if(n<lo||n>hi)throw std::invalid_argument(std::string("VR controller option outside range: ")+key);out=uint32_t(n);};
    boolean("enabled",s.enabled);boolean("rumble",s.rumble);boolean("swapsticks",s.swapSticks);
    if(auto v=lower(take("vrcontrollers.inputsource"));!v.empty()){if(v=="auto")s.source=Source::Auto;else if(v=="gamepad")s.source=Source::Gamepad;else if(v=="vr")s.source=Source::VR;else throw std::invalid_argument("VRControllers.InputSource must be Auto, Gamepad or VR");}
    if(auto v=lower(take("vrcontrollers.modifier"));!v.empty()){auto i=std::find(controls.begin(),controls.end(),v);if(i==controls.end())throw std::invalid_argument("Unknown VR controller modifier");s.modifier=Control(i-controls.begin());}
    number("stickdeadzone",s.stickDeadzone,0,.8f);number("activitythreshold",s.activityThreshold,.05f,.95f);
    number("grippressthreshold",s.gripPress,.1f,1);number("gripreleasethreshold",s.gripRelease,0,.99f);
    number("dpadthreshold",s.dpadPress,.1f,1);number("dpadreleasethreshold",s.dpadRelease,0,.99f);
    integer("modifiertapmaxms",s.tapMaxMs,50,1000);integer("inputtimeoutms",s.timeoutMs,50,1000);
    integer("switchguardms",s.switchGuardMs,0,500);
    if(s.gripRelease>=s.gripPress||s.dpadRelease>=s.dpadPress)throw std::invalid_argument("VR controller release thresholds must be lower than press thresholds");
    if(auto v=take("vrcontrollerbindings.modifiertap");!v.empty())s.tap=output(v);
    for(size_t c=0;c<controlCount;++c){if(auto v=take(std::string("vrcontrollerbindings.")+controls[c]);!v.empty())s.normal[c]=output(v);if(auto v=take(std::string("vrcontrollerbindings.modified")+controls[c]);!v.empty())s.modified[c]=output(v);}
    if(!values.empty())throw std::invalid_argument("Unknown VR controller option: "+values.begin()->first);return s;
}
}
