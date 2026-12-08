#include "src/first_person/first_person.h"
#include "src/settings/virtual_key_code.h"
#include <cctype>
#include <charconv>
#include <limits>
#include <map>
#include <sstream>
namespace fp {
namespace {
std::string trim(std::string s){auto a=s.find_first_not_of(" \t\r\n");if(a==s.npos)return {};return s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);}
std::string lower(std::string s){for(auto& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
}
Settings parse_ini(std::string_view text){
    if(text.starts_with("\xef\xbb\xbf"))text.remove_prefix(3);
    Settings c;std::istringstream input{std::string(text)};std::string line,section;
    std::map<std::string,std::string> values;
    while(std::getline(input,line)){
        line=trim(line.substr(0,line.find_first_of(";#")));if(line.empty())continue;
        if(line.front()=='['&&line.back()==']'){section=lower(trim(line.substr(1,line.size()-2)));continue;}
        auto e=line.find('=');if(e==line.npos)throw std::runtime_error("INI entry needs =");
        auto key=section+"."+lower(trim(line.substr(0,e)));if(!values.emplace(key,trim(line.substr(e+1))).second)throw std::runtime_error("duplicate INI option: "+key);
    }
    auto number=[&](const char* k,float& v,float lo,float hi){auto it=values.find(k);if(it==values.end())return;size_t used{};auto n=std::stof(it->second,&used);if(used!=it->second.size()||!std::isfinite(n)||n<lo||n>hi)throw std::runtime_error(std::string("invalid INI option: ")+k);v=n;values.erase(it);};
    auto boolean=[&](const char* k,bool& v){auto it=values.find(k);if(it==values.end())return;auto s=lower(it->second);if(s=="true"||s=="1")v=true;else if(s=="false"||s=="0")v=false;else throw std::runtime_error(std::string("invalid INI boolean: ")+k);values.erase(it);};
    boolean("general.enabledatstartup",c.enabledAtStartup);boolean("controls.inverty",c.invertY);
    boolean("controls.mouselook",c.mouseLook);boolean("controls.invertmousey",c.invertMouseY);boolean("controls.capturemouse",c.captureMouse);
    boolean("controls.freelookinscenes",c.freeLookInScenes);
    boolean("body.keepbodyvisible",c.keepBodyVisible);
    boolean("camera.firstpersoninbattles",c.firstPersonInBattles);
    boolean("camera.preservenativedepth",c.preserveNativeDepth);
    number("controls.mousesensitivity",c.mouseSensitivity,.001f,2.f);
    auto key=[&](const char* option,unsigned& target){
      if(auto it=values.find(option);it!=values.end()){
        const auto& name=it->second;
        target=p5rvr::first_person_virtual_key_code(std::wstring(name.begin(),name.end()));values.erase(it);
      }
    };
    key("controls.togglekey",c.toggleKey);key("controls.cameraforwardkey",c.cameraForwardKey);
    key("controls.camerabackwardkey",c.cameraBackwardKey);key("controls.cameraresetkey",c.cameraResetKey);
    key("controls.releaselookkey",c.releaseLookKey);
    const std::array keys{c.toggleKey,c.cameraForwardKey,c.cameraBackwardKey,c.cameraResetKey,c.releaseLookKey};
    for(size_t i=0;i<keys.size();++i)for(size_t j=i+1;j<keys.size();++j)if(keys[i]==keys[j])throw std::runtime_error("first-person hotkeys must use distinct Windows key constants");
    number("controls.yawspeed",c.yawSpeed,1,720);number("controls.pitchspeed",c.pitchSpeed,1,720);
    number("controls.deadzone",c.deadzone,0,.9f);number("camera.pitchup",c.pitchUp,1,85);number("camera.pitchdown",c.pitchDown,1,85);
    number("camera.horizontalfov",c.horizontalFov,40,120);number("camera.eyeforward",c.eyeForward,-INFINITY,INFINITY);number("camera.nearclip",c.nearClip,.1f,5);
    number("camera.adjuststep",c.cameraAdjustStep,.05f,5);
    number("body.neckshare",c.neckShare,.05f,.8f);
    if(!values.empty())throw std::runtime_error("unknown INI option: "+values.begin()->first);
    return c;
}
Settings parse_vr_ini(std::string_view text){
    if(text.starts_with("\xef\xbb\xbf"))text.remove_prefix(3);
    std::istringstream input{std::string(text)};std::string line,selected;bool firstPerson=false;
    while(std::getline(input,line)){
        const auto code=trim(line.substr(0,line.find_first_of(";#")));
        if(code.starts_with('[')&&code.ends_with(']')){
            const auto section=lower(trim(code.substr(1,code.size()-2)));
            firstPerson=section.starts_with("firstperson.");
            if(firstPerson)selected+='['+section.substr(12)+"]\n";
        }else if(firstPerson)selected+=line+'\n';
    }
    return parse_ini(selected);
}
namespace {
std::string update_eye_forward(std::string_view text,float value,bool vrSettings){
    if(!std::isfinite(value))throw std::runtime_error("cannot save non-finite EyeForward");
    if(vrSettings)parse_vr_ini(text);else parse_ini(text);
    char buffer[64];auto converted=std::to_chars(buffer,buffer+sizeof(buffer),value,std::chars_format::general,std::numeric_limits<float>::max_digits10);
    if(converted.ec!=std::errc{})throw std::runtime_error("cannot format EyeForward");
    const std::string number(buffer,converted.ptr);std::string result(text);
    const std::string newline=text.find("\r\n")!=text.npos?"\r\n":"\n";
    std::string section;size_t insert=std::string::npos;
    for(size_t start=text.starts_with("\xef\xbb\xbf")?3:0;start<text.size();){
        auto end=text.find('\n',start);if(end==text.npos)end=text.size();
        auto line=std::string(text.substr(start,end-start));auto comment=line.find_first_of(";#");
        auto code=line.substr(0,comment);auto clean=trim(code);
        if(clean.starts_with('[')&&clean.ends_with(']'))section=lower(trim(clean.substr(1,clean.size()-2)));
        if(section==(vrSettings?"firstperson.camera":"camera")){
            insert=end<text.size()?end+1:end;
            auto equals=code.find('=');
            if(equals!=code.npos&&lower(trim(code.substr(0,equals)))=="eyeforward"){
                auto begin=code.find_first_not_of(" \t",equals+1);auto finish=code.find_last_not_of(" \t\r");
                result.replace(start+begin,finish-begin+1,number);return result;
            }
        }
        start=end<text.size()?end+1:end;
    }
    if(insert==std::string::npos){
        if(!result.empty()&&result.back()!='\n')result+=newline;
        result+=(vrSettings?"[FirstPerson.Camera]":"[Camera]")+newline+"EyeForward="+number+newline;
    }else{
        auto entry="EyeForward="+number+newline;
        if(insert&&text[insert-1]!='\n')entry=newline+entry;
        result.insert(insert,entry);
    }
    return result;
}
}
std::string update_eye_forward_ini(std::string_view text,float value){return update_eye_forward(text,value,false);}
std::string update_vr_eye_forward_ini(std::string_view text,float value){return update_eye_forward(text,value,true);}
}
