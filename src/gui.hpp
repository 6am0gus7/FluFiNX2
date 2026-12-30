// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "library.h"
#include "nx2link/i18n.hpp"
#include "nx2link/profile.hpp"
#include "ui_views.h"
#include <map>

namespace nlauncher {
struct Keys {bool a{},b{},x{},y{},plus{},minus{},l{},r{},zl{},zr{},up{},down{},left{},right{};};
struct TouchInput {bool down{};float x{};float y{};};
enum class Action {None, Launch, LaunchSw1, LaunchSw1Direct, ListDonors, Inspect, Prepare, Probe, Logs, StartMtp, StopMtp, Exit};
struct DonorEntry {std::uint64_t id{};std::string name;};
struct ModEntry {std::string name;bool enabled{};};
struct SystemStatus {int hour{-1};int minute{-1};int battery{-1};bool charging{};};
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
    Request update_touch(TouchInput touch);
    void draw(SwitchFrontend::Ui::Canvas& canvas);
    void report(std::string title,std::string detail,bool busy=false,float fraction=-1);
    void open_donors(std::vector<DonorEntry> list);
    void open_mtp(const MtpView& view);
    void update_mtp(const MtpView& view);
    void close_mtp();
    void set_system_status(const SystemStatus& st){sys_status=st;}
    bool in_mtp()const{return screen==Screen::Mtp;}
    bool mtp_stopping_requested()const{return mtp_stopping;}
    bool is_english()const{return lang==nx2link::UiLang::En;}
    bool is_spanish()const{return lang==nx2link::UiLang::Es;}
    nx2link::UiLang language()const{return lang;}
    bool allow_exploit_manual()const{return allow_exploit_donors;}
    bool auto_mtp_enabled()const{return auto_mtp;}
    std::string game_language_code()const;
    std::string sw1_console_mode_code()const;
    const char* tr(const char* pt,const char* en,const char* es)const{return nx2link::tr_for(lang,pt,en,es);}
    bool in_library()const{return screen==Screen::Library||screen==Screen::AllGames;}
    void finish_job(std::string title,std::string detail);
    bool busy() const{return working;}
    bool wants_cancel() const{return cancel;}
    void tick(float dt);
    void snap_animations();
    bool animates() const;
    void reset_font_cache(){font.Shutdown();scaled_covers.clear();dock_cache_w=0;dock_cache_h=0;}
    int platform_tab_index()const{return platform_tab;}
    std::size_t visible_game_count()const{return games.size();}
    std::string selected_game_id()const{return (!games.empty()&&selected>=0&&selected<int(games.size()))?games[selected].id:std::string{};}
private:
    enum class OptId {
        SwitchToLayered, SwitchToDirectSw2, ToggleSw1Direct, Sw1DisplayMode,
        Donor, Standin, UpdatePicker, ToggleDlc, Mods, Memory,
        Prepare, Inspect, Probe, GpuMem, Logs, DebugLog,
        OpenAdvanced, Delete
    };
    struct OptionRow {OptId id;std::string label;std::string sub;bool danger{};};
    Request request(Action);
    void open_options(bool from_grid);
    void open_memory();
    void open_update_picker();
    void load_update_entries();
    void load_game_mods(const Flow::Game& g);
    void save_game_mods(const Flow::Game& g);
    void show_mods_help(const Flow::Game& g);
    void rebuild_tab_games();
    void record_recent(const Flow::Game& g);
    void sync_carousel_scroll();
    void sync_grid_scroll();
    std::vector<OptionRow> build_options(const Flow::Game& g)const;
    std::vector<OptionRow> build_advanced(const Flow::Game& g)const;
    Request activate_option(OptId id,bool left_dir,bool right_dir);
    void scan();void folders();void save();
    int sx(int x)const;int sy(int y)const;int ss(int v)const;
    void rect(SwitchFrontend::Ui::Canvas&,int,int,int,int,SwitchFrontend::Ui::u32)const;
    void round_rect(SwitchFrontend::Ui::Canvas&,int,int,int,int,int,SwitchFrontend::Ui::u32)const;
    void round_rect_clip(SwitchFrontend::Ui::Canvas&,int,int,int,int,int,SwitchFrontend::Ui::u32,int,int)const;
    void round_outline(SwitchFrontend::Ui::Canvas&,int,int,int,int,int,int,SwitchFrontend::Ui::u32,int=0,int=-1)const;
    void focus_ring(SwitchFrontend::Ui::Canvas&,int,int,int,int,int,SwitchFrontend::Ui::u32=0,int=0,int=-1)const;
    void draw_image(SwitchFrontend::Ui::Canvas&,const std::string& cache_key,const SwitchFrontend::Ui::Image&,int,int,int,int,int=0,int=0,int=-1);
    void draw_disc(SwitchFrontend::Ui::Canvas&,int,int,int,SwitchFrontend::Ui::u32,int=0)const;
    void draw_line(SwitchFrontend::Ui::Canvas&,float,float,float,float,float,SwitchFrontend::Ui::u32)const;
    void draw_triangle(SwitchFrontend::Ui::Canvas&,float,float,float,float,float,float,SwitchFrontend::Ui::u32)const;
    void draw_marquee_title(SwitchFrontend::Ui::Canvas&,std::string_view,int,int,int,int,int,SwitchFrontend::Ui::u32);
    void draw_button_glyph(SwitchFrontend::Ui::Canvas&,int,int,int,const char*,SwitchFrontend::Ui::u32,SwitchFrontend::Ui::u32);
    void draw_top_bar(SwitchFrontend::Ui::Canvas&);
    void draw_dock(SwitchFrontend::Ui::Canvas&,int focused_idx);
    void draw_footer(SwitchFrontend::Ui::Canvas&,const std::vector<std::pair<std::string,std::string>>& hints,const std::string& left_text);
    void text(SwitchFrontend::Ui::Canvas&,int,int,std::string_view,int=20,SwitchFrontend::Ui::u32=0);
    std::string fit(std::string,int,int);
    std::vector<std::string> wrap(std::string_view,int,int);
    std::vector<std::string> message_lines();
    std::vector<Flow::Game> all_games;
    std::vector<Flow::Game> games;
    std::vector<std::string> recent_keys;
    struct ScaledCover {
        int w{},h{},r{};
        std::vector<SwitchFrontend::Ui::u32> px;
    };
    std::map<std::string,SwitchFrontend::Ui::Image> icons;
    std::map<std::string,ScaledCover> scaled_covers;
    SwitchFrontend::Ui::Canvas dock_cache;
    int dock_cache_w{},dock_cache_h{},dock_cache_x0{},dock_cache_y0{};
    SwitchFrontend::Ui::Canvas marquee_strip;
    SwitchFrontend::Ui::Font font;
    std::string folder{Flow::kDefaultGames},picker{"/"},title,detail;
    std::vector<std::string> dirs;
    enum class Screen {Library,AllGames,Picker,Options,Advanced,Message,Memory,Donor,Mods,DeleteConfirm,UpdatePicker,Settings,Mtp} screen{Screen::Library};
    Screen options_return{Screen::Library};
    Screen message_return{Screen::Library};
    Screen picker_return{Screen::Library};
    int platform_tab{}; // 0 = All, 1 = Switch 2, 2 = Switch 1
    int count_all{},count_sw2{},count_sw1{};
    int selected{},carousel_scroll{},grid_scroll{},dock_cursor{};
    bool focus_dock{};
    int cursor{},adv_cursor{},folder_cursor{},memory_cursor{},settings_cursor{},donor_cursor{},mods_cursor{},upd_cursor{},delete_cursor{},library_filter{},game_lang{},sw1_console_mode{},opt_sw1_console_mode{};
    std::string upd_picker{"/"};
    std::vector<std::string> upd_entries;
    std::vector<DonorEntry> donors;
    std::vector<ModEntry> mod_entries;
    MtpView mtp_view{};
    SystemStatus sys_status{};
    bool mtp_stopping{};
    std::string donor_reqs;
    std::uint64_t selected_donor{};
    nx2link::MemoryProfile memory{};
    bool working{},cancel{},opt_sd_saves{true},opt_standin{true},opt_debug_log{},opt_sw1_direct{},allow_exploit_donors{},auto_mtp{true};unsigned opt_gpu_mb{};float progress{-1};
    nx2link::UiLang lang{nx2link::UiLang::Pt};
    std::size_t message_scroll{};unsigned frames{};
    float ui_scale{1.0f};int ui_ox{},ui_oy{};
    float visual_scroll{},visual_focus{},visual_grid_scroll{},anim_time{},marquee_time{};
    float dock_anim[5]{};
    bool title_overflows{};
    int last_title_sel{-1},last_title_tab{-1};
    bool last_title_dock{};
    struct FooterHit {std::string btn;int x0{},x1{};};
    std::vector<FooterHit> footer_hits;
    int tab_x0[3]{102,226,374},tab_x1[3]{216,364,512};
    bool touch_was_down{},touch_dragging{},touch_drag_carousel{},touch_drag_grid{};
    int touch_pressed_dock{-1};
    float touch_start_x{},touch_start_y{},touch_last_x{},touch_last_y{},touch_drag_start_scroll{};
};
}
