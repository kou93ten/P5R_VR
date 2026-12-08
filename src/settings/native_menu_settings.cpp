#include "src/settings/native_menu_settings.h"
#include "src/settings/virtual_key_code.h"
#include "src/renderer/shared/ini_file_lock.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <sstream>

namespace p5rvr::menu {
namespace {
constexpr Setting catalog[]{
#include "src/settings/native_menu_catalog.inc"
};
std::mutex commitMutex;
std::atomic<unsigned long> sequence{};
std::string trim(std::string_view s){const auto a=s.find_first_not_of(" \t\r\n");return a==s.npos?"":std::string(s.substr(a,s.find_last_not_of(" \t\r\n")-a+1));}
std::string lower(std::string s){for(auto& c:s)if(c>='A'&&c<='Z')c+=32;return s;}
std::string id(const Setting& s){return lower(std::string(s.section)+"."+s.key);}
std::string read(const std::filesystem::path& p){std::ifstream in(p,std::ios::binary);if(!in)throw std::runtime_error("Cannot read P5R_VR.ini");return {std::istreambuf_iterator<char>(in),{}};}
struct Line {std::string bytes,key,value;size_t valueBegin{},valueEnd{};};
struct Document {
    std::vector<Line> lines;
    std::map<std::string,std::string> values;
    explicit Document(std::string_view text){
        std::string section;
        for(size_t p=0;p<text.size();){
            auto end=text.find('\n',p);end=end==text.npos?text.size():end+1;
            Line line{std::string(text.substr(p,end-p))};p=end;
            std::string_view content=line.bytes;size_t bom{};
            if(lines.empty()&&content.starts_with("\xef\xbb\xbf")){content.remove_prefix(3);bom=3;}
            const auto body=trim(content.substr(0,content.find_first_of(";#")));
            if(!body.empty()&&body.front()=='['&&body.back()==']')section=lower(trim(std::string_view(body).substr(1,body.size()-2)));
            else if(!body.empty()){
                const auto equals=content.find('=');if(equals==content.npos)throw std::invalid_argument("Invalid INI entry");
                line.key=section+"."+lower(trim(content.substr(0,equals)));
                const auto comment=content.find_first_of(";#",equals+1);const auto tail=content.substr(equals+1,comment==content.npos?comment:comment-equals-1);
                line.value=trim(tail);
                const auto first=tail.find_first_not_of(" \t\r\n");
                line.valueBegin=bom+equals+1+(first==tail.npos?0:first);
                line.valueEnd=line.valueBegin+line.value.size();
                if(!values.emplace(line.key,line.value).second)throw std::invalid_argument("Duplicate INI setting: "+line.key);
            }
            lines.push_back(std::move(line));
        }
    }
    std::vector<std::string> snapshot()const{
        std::vector<std::string> result;result.reserve(std::size(catalog));
        for(const auto& s:catalog){const auto i=values.find(id(s));result.push_back(normalize_setting(s,i==values.end()?s.defaultValue:i->second));}
        return result;
    }
    std::string edit(const std::map<std::string,std::string>& edits)const{
        auto remaining=edits;std::string result;
        for(const auto& line:lines){auto i=remaining.find(line.key);if(i==remaining.end())result+=line.bytes;else{result+=line.bytes.substr(0,line.valueBegin)+i->second+line.bytes.substr(line.valueEnd);remaining.erase(i);}}
        const bool crlf=!lines.empty()&&std::any_of(lines.begin(),lines.end(),[](const Line& l){return l.bytes.ends_with("\r\n");});const char* nl=crlf?"\r\n":"\n";

        for(const auto& s:catalog)if(auto i=remaining.find(id(s));i!=remaining.end()){
            const auto wanted=lower(s.section);size_t insert=result.size();bool found{};size_t offset{};
            while(offset<result.size()){
                const auto e=result.find('\n',offset);const auto stop=e==result.npos?result.size():e+1;
                auto text=trim(std::string_view(result).substr(offset,stop-offset));if(offset==0&&text.starts_with("\xef\xbb\xbf"))text.erase(0,3);
                if(text.starts_with('[')&&text.ends_with(']')){if(found){insert=offset;break;}if(lower(trim(std::string_view(text).substr(1,text.size()-2)))==wanted)found=true;}
                offset=stop;
            }
            std::string addition;if(insert&&result[insert-1]!='\n')addition+=nl;
            if(!found)addition+=std::string("[")+s.section+"]"+nl;
            addition+=std::string(s.key)+"="+i->second+nl;result.insert(insert,addition);remaining.erase(i);
        }
        return result;
    }
};
struct Candidate {
    std::filesystem::path path;
    Candidate(const std::filesystem::path& parent,std::string_view bytes){
        for(unsigned attempt=0;attempt<100;++attempt){
            path=parent;path+=L".menu-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++sequence)+L".tmp";
            auto f=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(f==INVALID_HANDLE_VALUE){if(GetLastError()==ERROR_FILE_EXISTS)continue;throw std::system_error(GetLastError(),std::system_category(),"Stage menu INI");}
            DWORD written{};const bool ok=bytes.size()<=MAXDWORD&&WriteFile(f,bytes.data(),DWORD(bytes.size()),&written,nullptr)&&written==bytes.size()&&FlushFileBuffers(f);const auto error=GetLastError();CloseHandle(f);
            if(!ok){DeleteFileW(path.c_str());throw std::system_error(error,std::system_category(),"Write menu INI");}return;
        }
        throw std::runtime_error("Cannot reserve menu INI candidate");
    }
    ~Candidate(){if(!path.empty())DeleteFileW(path.c_str());}
};
void validate_values(const std::vector<std::string>& values){
    if(values.size()!=std::size(catalog))throw std::invalid_argument("Incomplete menu configuration");
    std::map<std::string,double> numbers;std::map<uint32_t,std::string> fpKeys;
    for(size_t i=0;i<values.size();++i){
        normalize_setting(catalog[i],values[i]);
        if(catalog[i].kind==SettingKind::Number)numbers[id(catalog[i])]=std::stod(values[i]);
        if(catalog[i].kind==SettingKind::Key&&std::string_view(catalog[i].section)=="FirstPerson.Controls"){
            const auto value=first_person_virtual_key_code(std::wstring(values[i].begin(),values[i].end()));
            if(!fpKeys.emplace(value,catalog[i].label).second)throw std::invalid_argument("First-person hotkeys must use distinct keys");
        }
    }
    for(const auto& pair:{std::pair{"vrcontrollers.gripreleasethreshold","vrcontrollers.grippressthreshold"},std::pair{"vrcontrollers.dpadreleasethreshold","vrcontrollers.dpadthreshold"}})if(numbers.at(pair.first)>=numbers.at(pair.second))throw std::invalid_argument("Release threshold must be lower than press threshold");
}
}
std::span<const Setting> settings(){return catalog;}
std::span<const size_t> menu_setting_rows(){
    static const auto rows=[] {
        std::vector<size_t> result;
        for(size_t i=0;i<std::size(catalog);++i){
            const std::string_view section=catalog[i].section,key=catalog[i].key;
            const bool hidden=(section=="Diagnostics"&&(key=="PrivateGpuProbe"||key=="ObserveD3D11"))||
                (section=="Trace"&&(key=="Continuous"||key=="Seconds"||key=="EpochStride"))||
                (section=="UI"&&key=="MsaaSamples")||section=="VRControllers"||section=="VRControllerBindings"||
                (section=="FirstPerson.Controls"&&key=="ReleaseLookKey")||
                (section=="FirstPerson.Camera"&&(key=="PreserveNativeDepth"||key=="NearClip"))||
                (section=="Experimental.FrameGeneration"&&key=="AutoGameFrameLimit");
            if(!hidden)result.push_back(i);
        }
        const auto battle=std::find_if(result.begin(),result.end(),[](size_t i){return std::string_view(catalog[i].section)=="FirstPerson.Camera"&&std::string_view(catalog[i].key)=="FirstPersonInBattles";});
        if(battle!=result.end()){
            const auto battleRow=*battle;result.erase(battle);
            const auto resolution=std::find_if(result.begin(),result.end(),[](size_t i){return std::string_view(catalog[i].section)=="Rendering"&&std::string_view(catalog[i].key)=="OpenXRRenderPercent";});
            result.insert(resolution==result.end()?result.end():resolution+1,battleRow);
        }
        return result;
    }();
    return rows;
}
std::string_view menu_description(const Setting& setting){
    if(setting.menuHelp&&*setting.menuHelp)return setting.menuHelp;
    const std::string_view text=setting.help;
    for(size_t i=0;i<text.size();++i)if((text[i]=='.'||text[i]=='!'||text[i]=='?')&&
        (i+1==text.size()||text[i+1]==' '||text[i+1]=='\t'||text[i+1]=='\n'||text[i+1]=='\r'))return text.substr(0,i+1);
    return text;
}
std::string setting_display_value(const Setting& setting,std::string_view value){
    if(setting.kind==SettingKind::Boolean)return value=="true"||value=="1"?"ON":"OFF";
    if(std::string_view(setting.key)=="OpenXRRenderPercent"||std::string_view(setting.key)=="CrowdDensityPercent")return std::string(value)+"%";
    if(std::string_view(setting.key)=="Multiplier")return std::string(value)+"x";
    if(setting.kind!=SettingKind::Key)return std::string(value);
    for(const auto& [symbol,label]:{std::pair{"VK_LMENU","Left Alt"},{"VK_RMENU","Right Alt"},{"VK_MENU","Alt"},
        {"VK_LCONTROL","Left Ctrl"},{"VK_RCONTROL","Right Ctrl"},{"VK_CONTROL","Ctrl"},
        {"VK_LSHIFT","Left Shift"},{"VK_RSHIFT","Right Shift"},{"VK_SHIFT","Shift"},
        {"VK_LWIN","Left Windows"},{"VK_RWIN","Right Windows"},{"VK_RETURN","Enter"},{"VK_BACK","Backspace"},
        {"VK_ESCAPE","Esc"},{"VK_SPACE","Space"},{"VK_PRIOR","Page Up"},{"VK_NEXT","Page Down"},
        {"VK_PAUSE","Pause"},{"VK_NUMLOCK","Num Lock"},{"VK_SNAPSHOT","Print Screen"},{"VK_CAPITAL","Caps Lock"},
        {"VK_SCROLL","Scroll Lock"},{"VK_TAB","Tab"},{"VK_INSERT","Insert"},{"VK_DELETE","Delete"},
        {"VK_HOME","Home"},{"VK_END","End"},{"VK_LEFT","Left"},{"VK_RIGHT","Right"},{"VK_UP","Up"},{"VK_DOWN","Down"},
        {"VK_LBUTTON","Left Mouse"},{"VK_RBUTTON","Right Mouse"},{"VK_MBUTTON","Middle Mouse"},
        {"VK_XBUTTON1","Mouse 4"},{"VK_XBUTTON2","Mouse 5"}})if(value==symbol)return label;
    if(value.starts_with("VK_F")&&value.size()>4&&std::all_of(value.begin()+4,value.end(),[](char c){return c>='0'&&c<='9';}))return std::string(value.substr(3));
    if(value.starts_with("VK_NUMPAD"))return "Numpad "+std::string(value.substr(9));
    if(value.starts_with("VK_")&&value.size()==4)return std::string(value.substr(3));
    const auto code=first_person_virtual_key_code(std::wstring(value.begin(),value.end()));
    const auto scan=MapVirtualKeyW(code,MAPVK_VK_TO_VSC_EX);wchar_t name[128]{};
    if(scan&&GetKeyNameTextW(LONG((scan&0xff)<<16)|((scan&0xff00)?1<<24:0),name,128)>0){
        std::string result;for(const auto c:std::wstring_view(name)){if(c>127){result.clear();break;}result+=char(c);}if(!result.empty())return result;
    }
    std::string result(value.starts_with("VK_")?value.substr(3):value);std::replace(result.begin(),result.end(),'_',' ');return result;
}
HelpLayout layout_menu_help(std::string_view text){

    for(size_t width=72;width<=144;++width){
        std::istringstream words{std::string(text)};std::string word,result;size_t column{},lines=1;bool oversized{};
        while(words>>word){oversized|=word.size()>width;if(column&&column+1+word.size()>width){result+='\n';column=0;++lines;}if(column){result+=' ';++column;}result+=word;column+=word.size();}
        if(lines<=2&&!oversized)return {std::move(result),72.f/float(width)};
    }

    return {std::string(text.substr(0,69))+"...",1};
}
std::vector<std::string> setting_choices(const Setting& s){
    if(s.kind==SettingKind::Key){std::vector<std::string> keys{
#define P5R_VIRTUAL_KEY(key) #key,
#include "src/settings/virtual_key_names.inc"
#undef P5R_VIRTUAL_KEY
    };
        if(std::string_view(s.section).starts_with("FirstPerson."))for(char c='0';c<='Z';++c)if((c<='9')||(c>='A'))keys.push_back(std::string("VK_")+c);
        return keys;
    }
    std::vector<std::string> result;std::string_view text=s.choices;
    while(!text.empty()){auto end=text.find('|');result.emplace_back(text.substr(0,end));if(end==text.npos)break;text.remove_prefix(end+1);}return result;
}
std::string normalize_setting(const Setting& s,std::string_view input){
    const auto text=trim(input);
    if(s.kind==SettingKind::Number){
        std::string number=text;
        if(std::string_view(s.key)=="Multiplier"){if(number.starts_with('x')||number.starts_with('X'))number.erase(0,1);else if(number.ends_with('x')||number.ends_with('X'))number.pop_back();}
        double value{};const auto parsed=std::from_chars(number.data(),number.data()+number.size(),value);
        if(parsed.ec!=std::errc{}||parsed.ptr!=number.data()+number.size()||!std::isfinite(value)||value<s.minimum||value>s.maximum||(s.step>=1&&std::trunc(value)!=value))throw std::invalid_argument(std::string(s.label)+": value outside allowed range");
        return number;
    }
    auto value=lower(text);
    if(s.kind==SettingKind::Boolean){if(value=="true"||value=="1")return std::string_view(s.choices)=="0|1"?"1":"true";if(value=="false"||value=="0")return std::string_view(s.choices)=="0|1"?"0":"false";}
    for(const auto& choice:setting_choices(s))if(lower(choice)==value)return choice;
    throw std::invalid_argument(std::string(s.label)+": unrecognized option");
}
SettingsTransaction::SettingsTransaction(const std::filesystem::path& path):path_(std::filesystem::absolute(path)),source_(read(path_)),initial_(Document(source_).snapshot()),pending_(initial_){}
void SettingsTransaction::set(size_t row,std::string_view value){if(row>=pending_.size())throw std::out_of_range("Unknown native setting row");pending_[row]=normalize_setting(catalog[row],value);}
void SettingsTransaction::adjust(size_t row,int direction){
    if(row>=pending_.size())throw std::out_of_range("Unknown native setting row");if(!direction)return;const auto& s=catalog[row];direction=direction<0?-1:1;
    if(s.kind==SettingKind::Number){
        double value{};const auto& text=pending_.at(row);std::from_chars(text.data(),text.data()+text.size(),value);value=std::clamp(value+direction*s.step,s.minimum,s.maximum);

        if(s.step<1)value=std::round(value/s.step)*s.step;
        char buffer[96];const auto converted=s.step>=1?
            std::to_chars(buffer,buffer+sizeof(buffer),uint64_t(value)):
            std::to_chars(buffer,buffer+sizeof(buffer),value,std::chars_format::general,9);
        if(converted.ec!=std::errc{})throw std::runtime_error("Format menu value");
        set(row,std::string_view(buffer,size_t(converted.ptr-buffer)));
    }else{auto choices=setting_choices(s);auto i=std::find(choices.begin(),choices.end(),pending_.at(row));if(i==choices.end())throw std::logic_error("Invalid staged choice");const auto index=std::clamp<ptrdiff_t>(i-choices.begin()+direction,0,ptrdiff_t(choices.size()-1));set(row,choices[size_t(index)]);}
}
void SettingsTransaction::defaults(){for(size_t i=0;i<pending_.size();++i)pending_[i]=normalize_setting(catalog[i],catalog[i].defaultValue);}
void SettingsTransaction::menu_defaults(){for(const auto i:menu_setting_rows())pending_[i]=normalize_setting(catalog[i],catalog[i].defaultValue);}
void SettingsTransaction::cancel(){pending_=initial_;}
void SettingsTransaction::validate()const{
    validate_values(pending_);
}
void SettingsTransaction::apply(const PrepareSettings& prepare){
    if(!dirty())return;if(!prepare)throw std::invalid_argument("No settings apply service");validate();std::lock_guard lock(commitMutex);IniFileLock fileLock(path_);
    const auto latest=read(path_);Document document(latest);const auto current=document.snapshot();std::map<std::string,std::string> edits;
    for(size_t i=0;i<pending_.size();++i)if(changed(i)){
        if(current[i]!=initial_[i]&&current[i]!=pending_[i])throw std::runtime_error(std::string(catalog[i].label)+" was changed outside the menu; reopen settings");edits[id(catalog[i])]=pending_[i];
    }
    const auto bytes=document.edit(edits);const auto committed=Document(bytes).snapshot();validate_values(committed);Candidate candidate(path_,bytes);auto ready=prepare(candidate.path);if(!ready)throw std::runtime_error("Settings apply service rejected changes");
    if(read(path_)!=latest)throw std::runtime_error("INI changed while applying settings; retry OK");

    auto nextInitial=committed,nextPending=committed;auto nextSource=bytes;
    if(!ReplaceFileW(path_.c_str(),candidate.path.c_str(),nullptr,0,nullptr,nullptr))throw std::system_error(GetLastError(),std::system_category(),"Apply menu INI");candidate.path.clear();
    ready->publish();initial_.swap(nextInitial);pending_.swap(nextPending);source_.swap(nextSource);
}
void Viewport::select(size_t index){if(!total||!visible)throw std::invalid_argument("Empty native list");selected=std::min(index,total-1);first=std::min(first,total>visible?total-visible:0);if(selected<first)first=selected;else if(selected-first>=visible)first=selected-visible+1;}
size_t Viewport::count()const{return first<total?std::min(visible,total-first):0;}
size_t Viewport::local_selection()const{if(selected<first||selected-first>=count())throw std::out_of_range("Native selection outside viewport");return selected-first;}
size_t Viewport::logical(size_t physical)const{if(physical>=count())throw std::out_of_range("Native control outside viewport");return first+physical;}
}
