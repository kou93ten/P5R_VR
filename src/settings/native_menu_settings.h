#pragma once
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <string_view>
#include <vector>

namespace p5rvr::menu {
enum class SettingKind { Boolean, Choice, Number, Key };
struct Setting {
    const char *section,*key,*label,*help,*defaultValue;
    SettingKind kind;
    const char* choices;
    double minimum,maximum,step;
    const char* menuHelp{};
};
std::span<const Setting> settings();

std::span<const size_t> menu_setting_rows();
std::string_view menu_description(const Setting&);
std::string setting_display_value(const Setting&,std::string_view);
struct HelpLayout {std::string text;float scale{1};};
HelpLayout layout_menu_help(std::string_view);
std::vector<std::string> setting_choices(const Setting&);
std::string normalize_setting(const Setting&,std::string_view);

struct PreparedSettings {
    virtual ~PreparedSettings()=default;
    virtual void publish() noexcept=0;
};
using PrepareSettings=std::function<std::unique_ptr<PreparedSettings>(const std::filesystem::path& validatedCandidate)>;
class SettingsTransaction {
    std::filesystem::path path_;
    std::string source_;
    std::vector<std::string> initial_,pending_;
public:
    explicit SettingsTransaction(const std::filesystem::path&);
    const std::string& value(size_t row)const{return pending_.at(row);}
    void set(size_t,std::string_view);
    void adjust(size_t,int direction);
    void defaults();
    void menu_defaults();
    void cancel();
    bool dirty()const noexcept{return initial_!=pending_;}
    bool changed(size_t row)const{return initial_.at(row)!=pending_.at(row);}
    void validate()const;

    void apply(const PrepareSettings&);
};

struct Viewport {
    size_t total{},visible{7},selected{},first{};
    void select(size_t);
    size_t count()const;
    size_t local_selection()const;
    size_t logical(size_t physical)const;
};
}
