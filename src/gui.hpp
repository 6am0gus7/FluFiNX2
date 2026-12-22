// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "library.h"
#include "nx2link/i18n.hpp"
#include "nx2link/profile.hpp"
#include "ui_views.h"
#include <map>

namespace nlauncher {
struct Keys {bool a{},b{},x{},y{},plus{},minus{},l{},r{},zl{},zr{},up{},down{},left{},right{};};
enum class Action {None, Launch, LaunchSw1, LaunchSw1Direct, ListDonors, Inspect, Prepare, Probe, Logs, CheckUpdate, InstallUpdate, Restart, StartMtp, StopMtp, Exit};
struct DonorEntry {std::uint64_t id{};std::string name;};
struct ModEntry {std::string name;bool enabled{};};
struct MtpView {
    enum class State {Starting, WaitingCable, Connected, Session, Transfer, Error};
    enum class Dir {None, ToPc, ToSwitch, Copy};
    State state{State::Starting};
    Dir dir{Dir::None};
    std::uint32_t usb_mps{};
    std::string error;
    std::string filename;
    std::uint64_t done{};
    std::uint64_t total{};
    double speed_mib_s{};
    std::uint64_t bytes_to_switch{};
    std::uint64_t bytes_to_pc{};
    std::uint32_t files_to_switch{};
    std::uint32_t files_to_pc{};
    std::uint64_t sd_free{};
    std::uint64_t sd_total{};
    std::vector<std::string> logs;
};
struct Request {Action action{};std::string path;std::string id;std::string title;nx2link::MemoryProfile memory{};std::string update_path{};std::vector<std::string> dlc_paths{};bool dlc_off{};bool updates_off{};};
class Menu {
public:
    void start();
    Request update(Keys keys);
    void draw(SwitchFrontend::Ui::Canvas& canvas);
    void report(std::string title,std::string detail,bool busy=false,float fraction=-1);
    void offer_update(const std::string& version,uint64_t size);
    void offer_restart();
    void open_donors(std::vector<DonorEntry> list);
    void open_mtp(const MtpView& view);
    void update_mtp(const MtpView& view);
    void close_mtp();
    bool in_mtp()const{return screen==Screen::Mtp;}
    bool mtp_stopping_requested()const{return mtp_stopping;}
    void finish_auto_check(bool failed,bool canceled=false);
    bool startup_updates_enabled()const{return automatic_updates;}
    bool is_english()const{return lang==nx2link::UiLang::En;}
    bool is_spanish()const{return lang==nx2link::UiLang::Es;}
    nx2link::UiLang language()const{return lang;}
    bool beta_channel()const{return beta_updates;}
    bool allow_exploit_manual()const{return allow_exploit_donors;}
    bool auto_mtp_enabled()const{return auto_mtp;}
    std::string game_language_code()const;
    std::string sw1_console_mode_code()const;
    const char* tr(const char* pt,const char* en,const char* es)const{return nx2link::tr_for(lang,pt,en,es);}
    bool begin_startup_check(Action requested,bool operation_active);
    bool in_library()const{return screen==Screen::Library;}
    void finish_job(std::string title,std::string detail);
    bool busy() const{return working;}
    bool wants_cancel() const{return cancel;}
private:
    Request request(Action);
    void open_memory();
    void open_update_picker();
    void load_update_entries();
    void load_game_mods(const Flow::Game& g);
    void save_game_mods(const Flow::Game& g);
    void show_mods_help(const Flow::Game& g);
    void scan();void folders();void save();
    void text(SwitchFrontend::Ui::Canvas&,int,int,std::string_view,int=20,SwitchFrontend::Ui::u32=0);
    std::string fit(std::string,int,int);
    std::vector<std::string> message_lines();
    std::vector<Flow::Game> games;
    std::map<std::string,SwitchFrontend::Ui::Image> icons;
    SwitchFrontend::Ui::Font font;
    std::string folder{Flow::kDefaultGames},picker{ "/" },title,detail;
    std::vector<std::string> dirs;
    enum class Screen {Library,Picker,Options,Message,Memory,Donor,Mods,DeleteConfirm,UpdatePicker,Update,Restart,Settings,Mtp} screen{Screen::Library};
    int selected{},cursor{},folder_cursor{},memory_cursor{},settings_cursor{},donor_cursor{},mods_cursor{},upd_cursor{},delete_cursor{},library_filter{},game_lang{},sw1_console_mode{},opt_sw1_console_mode{};
    std::string upd_picker{"/"};
    std::vector<std::string> upd_entries;
    std::vector<DonorEntry> donors;
    std::vector<ModEntry> mod_entries;
    MtpView mtp_view{};
    bool mtp_stopping{};
    std::string donor_reqs;
    std::uint64_t selected_donor{};
    nx2link::MemoryProfile memory{};std::string update_version;uint64_t update_size{};
    bool working{},cancel{},automatic_updates{true},startup_check_pending{true},beta_updates{},opt_sd_saves{true},opt_standin{true},opt_debug_log{},opt_sw1_direct{},allow_exploit_donors{},auto_mtp{true},update_check_failed{};unsigned opt_gpu_mb{};float progress{-1};
    nx2link::UiLang lang{nx2link::UiLang::Pt};
    std::size_t message_scroll{};unsigned frames{};
};
}
