// SPDX-License-Identifier: GPL-2.0-or-later
#include "gui.hpp"
#include "nx2link/gob_swizzle.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
int main(int argc,char** argv){
    assert(argc==2);Flow::SetCardRoot(argv[1]);
    auto games=Flow::ScanGames(Flow::kDefaultGames);assert(games.size()==6);unsigned split=0;bool accented=false;
    for(const auto& game:games){assert(game.error.empty());assert(!game.id.empty());split+=game.parts==2;accented|=game.title=="Café Nebula";}
    assert(split==2&&accented);
    Flow::WriteSettings(games[0].Folder()+"/game.cfg",{{"save","slot 2"},{"mods","night"}});
    nlauncher::Menu menu;menu.start();nlauncher::Keys keys;
    // Open Options via X on games[0], open Memory (row 2: Mode=0, Mods=1, Memory=2)
    keys.x=true;menu.update(keys);
    keys={};keys.down=true;menu.update(keys);keys={};keys.down=true;menu.update(keys);
    keys={};keys.a=true;menu.update(keys);
    keys={};keys.right=true;menu.update(keys);keys={};keys.down=true;menu.update(keys);keys={};keys.right=true;menu.update(keys);keys={};keys.a=true;menu.update(keys);
    auto cfg=Flow::ReadSettings(games[0].Folder()+"/game.cfg");assert(cfg["memory"]=="2048"&&cfg["room"]=="128"&&cfg["save"]=="slot 2"&&cfg["mods"]=="night");
    keys={};keys.b=true;menu.update(keys); // close message
    keys={};keys.a=true;auto launch=menu.update(keys);assert(launch.action==nlauncher::Action::Launch&&launch.memory.game_mb==2048&&launch.memory.loader_mb==128);
    // Reset memory profile to Automatic
    keys={};keys.x=true;menu.update(keys);
    keys={};keys.down=true;menu.update(keys);keys={};keys.down=true;menu.update(keys);
    keys={};keys.a=true;menu.update(keys);keys={};keys.x=true;menu.update(keys);keys={};keys.a=true;menu.update(keys);keys={};keys.b=true;menu.update(keys);
    // Open Advanced -> Prepare (Options row 3 -> Advanced row 0)
    keys={};keys.x=true;menu.update(keys);
    for(int i=0;i<3;++i){keys={};keys.down=true;menu.update(keys);}
    keys={};keys.a=true;menu.update(keys); // enters Advanced
    keys={};keys.a=true;assert(menu.update(keys).action==nlauncher::Action::Prepare);
    menu.report("Teste","Progresso",true,.5f);assert(menu.update(keys).action==nlauncher::Action::None);
    keys={};keys.b=true;assert(menu.update(keys).action==nlauncher::Action::None);assert(menu.wants_cancel());
    menu.finish_job("OK","Concluído");menu.update(keys);
    // Folder picker via Settings row 1 ("Games folder"): dock -> right x3 -> A -> down -> A -> Y -> B
    keys={};keys.down=true;menu.update(keys);
    for(int i=0;i<3;++i){keys={};keys.right=true;menu.update(keys);}
    keys={};keys.a=true;menu.update(keys);
    keys={};keys.down=true;menu.update(keys);
    keys={};keys.a=true;menu.update(keys);
    keys={};keys.y=true;menu.update(keys);
    keys={};keys.b=true;menu.update(keys);
    auto settings=Flow::ReadSettings(Flow::kMenuCfg);assert(settings["games"]==Flow::kDefaultGames);
    // MRU ordering: launch games[2] and verify it moves to position 0 on reload
    {
        nlauncher::Menu mru;mru.start();
        const std::string target_id=games[2].id;
        keys={};keys.right=true;mru.update(keys);keys={};keys.right=true;mru.update(keys);
        assert(mru.selected_game_id()==target_id);
        keys={};keys.a=true;assert(mru.update(keys).action==nlauncher::Action::Launch);
        assert(mru.selected_game_id()==target_id);
        nlauncher::Menu reloaded;reloaded.start();
        assert(reloaded.selected_game_id()==target_id);
        // Remove recent.txt so fixture order stays clean for remaining assertions
        std::error_code rec;std::filesystem::remove(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/recent.txt")),rec);
    }
    // Platform tabs via L / R (0=All, 1=Switch 2, 2=Switch 1)
    {
        nlauncher::Menu tabs;tabs.start();
        assert(tabs.platform_tab_index()==0&&tabs.visible_game_count()==6);
        keys={};keys.r=true;tabs.update(keys);assert(tabs.platform_tab_index()==1&&tabs.visible_game_count()==6);
        keys={};keys.r=true;tabs.update(keys);assert(tabs.platform_tab_index()==2&&tabs.visible_game_count()==0);
        keys={};keys.r=true;tabs.update(keys);assert(tabs.platform_tab_index()==0&&tabs.visible_game_count()==6);
        keys={};keys.l=true;tabs.update(keys);assert(tabs.platform_tab_index()==2);
        keys={};keys.r=true;tabs.update(keys);assert(tabs.platform_tab_index()==0);
    }
    // Settings via bottom Dock (down -> right x3 -> A): 6 rows (0..5)
    auto open_settings=[&](nlauncher::Menu& m){
        nlauncher::Keys dk;dk.down=true;m.update(dk);
        for(int i=0;i<3;++i){dk={};dk.right=true;m.update(dk);}
        dk={};dk.a=true;m.update(dk);
    };
    auto startupCfg=Flow::ReadSettings(Flow::kMenuCfg);startupCfg["other_setting"]="keep";Flow::WriteSettings(Flow::kMenuCfg,startupCfg);
    nlauncher::Menu enabled;enabled.start();
    assert(!enabled.is_english()&&!enabled.is_spanish());
    open_settings(enabled);assert(!enabled.in_library());keys={};keys.a=true;enabled.update(keys);assert(enabled.is_english());keys={};keys.b=true;enabled.update(keys);
    auto langCfg=Flow::ReadSettings(Flow::kMenuCfg);assert(langCfg["language"]=="en"&&langCfg["other_setting"]=="keep");
    nlauncher::Menu englishMenu;englishMenu.start();assert(englishMenu.is_english());
    open_settings(englishMenu);keys={};keys.right=true;englishMenu.update(keys);assert(englishMenu.is_spanish()&&!englishMenu.is_english());keys={};keys.b=true;englishMenu.update(keys);
    assert(Flow::ReadSettings(Flow::kMenuCfg)["language"]=="es");
    nlauncher::Menu spanishMenu;spanishMenu.start();assert(spanishMenu.is_spanish());
    open_settings(spanishMenu);keys={};keys.right=true;spanishMenu.update(keys);assert(!spanishMenu.is_english()&&!spanishMenu.is_spanish());keys={};keys.b=true;spanishMenu.update(keys);
    assert(Flow::ReadSettings(Flow::kMenuCfg)["language"]=="pt");
    // Row 3: game_language (spanishMenu is already focused on dock_cursor==3 "Settings")
    keys={};keys.a=true;spanishMenu.update(keys);for(int i=0;i<3;++i){keys={};keys.down=true;spanishMenu.update(keys);}keys={};keys.right=true;spanishMenu.update(keys);keys={};keys.right=true;spanishMenu.update(keys);assert(spanishMenu.game_language_code()=="es-419");keys={};keys.b=true;spanishMenu.update(keys);
    assert(Flow::ReadSettings(Flow::kMenuCfg)["game_language"]=="es-419");
    // Row 4: Global Switch 1 Direct display mode
    nlauncher::Menu cmMenu;cmMenu.start();
    open_settings(cmMenu);for(int i=0;i<4;++i){keys={};keys.down=true;cmMenu.update(keys);}
    keys={};keys.right=true;cmMenu.update(keys);assert(cmMenu.sw1_console_mode_code()=="docked");
    keys={};keys.right=true;cmMenu.update(keys);assert(cmMenu.sw1_console_mode_code()=="handheld");
    keys={};keys.b=true;cmMenu.update(keys);
    nlauncher::Menu langReload;langReload.start();assert(langReload.game_language_code()=="es-419");assert(langReload.sw1_console_mode_code()=="handheld");assert(!langReload.allow_exploit_manual());assert(langReload.auto_mtp_enabled());
    open_settings(langReload);for(int i=0;i<4;++i){keys={};keys.down=true;langReload.update(keys);}keys={};keys.right=true;langReload.update(keys);assert(langReload.sw1_console_mode_code().empty());keys={};keys.b=true;langReload.update(keys);
    // Row 5 (1x up from 0): Auto-MTP
    nlauncher::Menu mtpMenu;mtpMenu.start();
    open_settings(mtpMenu);keys={};keys.up=true;mtpMenu.update(keys);keys={};keys.a=true;mtpMenu.update(keys);assert(!mtpMenu.auto_mtp_enabled());assert(Flow::ReadSettings(Flow::kMenuCfg)["auto_mtp"]=="0");keys={};keys.b=true;mtpMenu.update(keys);
    nlauncher::Menu mtpOffReload;mtpOffReload.start();assert(!mtpOffReload.auto_mtp_enabled());
    open_settings(mtpOffReload);keys={};keys.up=true;mtpOffReload.update(keys);keys={};keys.a=true;mtpOffReload.update(keys);assert(mtpOffReload.auto_mtp_enabled());assert(Flow::ReadSettings(Flow::kMenuCfg)["auto_mtp"]=="1");keys={};keys.b=true;mtpOffReload.update(keys);
    // Row 4 (2x up from 0): allow_exploit_donors
    nlauncher::Menu expMenu;expMenu.start();
    open_settings(expMenu);keys={};keys.up=true;expMenu.update(keys);keys={};keys.up=true;expMenu.update(keys);keys={};keys.a=true;expMenu.update(keys);assert(expMenu.allow_exploit_manual());assert(Flow::ReadSettings(Flow::kMenuCfg)["allow_exploit_donors"]=="1");keys={};keys.b=true;expMenu.update(keys);
    nlauncher::Menu expMenu2;expMenu2.start();
    open_settings(expMenu2);keys={};keys.up=true;expMenu2.update(keys);keys={};keys.up=true;expMenu2.update(keys);keys={};keys.a=true;expMenu2.update(keys);assert(!expMenu2.allow_exploit_manual());assert(Flow::ReadSettings(Flow::kMenuCfg)["allow_exploit_donors"]=="0");keys={};keys.b=true;expMenu2.update(keys);
    // Debug log toggle via Options -> Advanced (row 3 -> Advanced row 4)
    assert(!Flow::Exists(games[0].Folder()+"/debug"));
    nlauncher::Menu dbgMenu;dbgMenu.start();
    keys={};keys.x=true;dbgMenu.update(keys);
    for(int i=0;i<3;++i){keys={};keys.down=true;dbgMenu.update(keys);}
    keys={};keys.a=true;dbgMenu.update(keys); // Advanced
    for(int i=0;i<4;++i){keys={};keys.down=true;dbgMenu.update(keys);}
    keys={};keys.a=true;dbgMenu.update(keys);assert(Flow::Exists(games[0].Folder()+"/debug"));
    keys={};keys.a=true;dbgMenu.update(keys);assert(!Flow::Exists(games[0].Folder()+"/debug"));
    keys={};keys.b=true;dbgMenu.update(keys);keys={};keys.b=true;dbgMenu.update(keys);
    // MTP screen via Minus (ZL is no longer bound to MTP)
    keys={};keys.zl=true;assert(dbgMenu.update(keys).action==nlauncher::Action::None);
    keys={};keys.minus=true;assert(dbgMenu.update(keys).action==nlauncher::Action::StartMtp);
    nlauncher::MtpView mtp{};mtp.state=nlauncher::MtpView::State::WaitingCable;
    dbgMenu.open_mtp(mtp);assert(dbgMenu.in_mtp()&&!dbgMenu.in_library()&&!dbgMenu.mtp_stopping_requested());
    keys={};keys.a=true;assert(dbgMenu.update(keys).action==nlauncher::Action::None);
    keys={};keys.b=true;assert(dbgMenu.update(keys).action==nlauncher::Action::StopMtp);assert(dbgMenu.mtp_stopping_requested());
    assert(dbgMenu.update(keys).action==nlauncher::Action::None);
    dbgMenu.close_mtp();assert(dbgMenu.in_library()&&!dbgMenu.in_mtp()&&!dbgMenu.mtp_stopping_requested());
    // Synthetic Switch 1 extracted game: Switch 1 tab, Direct <-> LayeredFS toggle (Options row 0), Display mode (Options row 1)
    {
        const std::string sw1_id="0100123456789000";
        const std::string sw1_game=std::string(Flow::kHome)+"/"+sw1_id+"/game";
        Flow::MakeFolders(sw1_game+"/exefs");
        {
            std::ofstream info(Flow::OnCard(sw1_game+"/info.txt"),std::ios::binary);
            info<<"title_id="<<sw1_id<<"\ntitle=Synthetic SW1\nversion=1.0.0\nkind=1\naspace=3\n";
        }
        nlauncher::Menu sw1;sw1.start();
        // Switch to Switch 1 tab (L once from All -> Switch 1)
        keys={};keys.l=true;sw1.update(keys);
        assert(sw1.platform_tab_index()==2&&sw1.visible_game_count()==1&&sw1.selected_game_id()==sw1_id);
        keys={};keys.a=true;assert(sw1.update(keys).action==nlauncher::Action::LaunchSw1);
        // Open Options via X -> row 0 is ToggleSw1Direct
        keys={};keys.x=true;sw1.update(keys);
        keys={};keys.a=true;sw1.update(keys);
        assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["sw1_mode"]=="direct");
        keys={};keys.b=true;sw1.update(keys); // close info dialog
        keys={};keys.a=true;assert(sw1.update(keys).action==nlauncher::Action::LaunchSw1Direct);
        // Options -> row 1 is Sw1DisplayMode (only shown when Direct!)
        keys={};keys.x=true;sw1.update(keys);
        keys={};keys.down=true;sw1.update(keys);
        keys={};keys.a=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"]=="docked");
        keys={};keys.right=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"]=="handheld");
        keys={};keys.right=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"]=="system");
        keys={};keys.right=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"].empty());
        // Toggle back to LayeredFS (row 0)
        keys={};keys.up=true;sw1.update(keys);
        keys={};keys.a=true;sw1.update(keys);
        assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["sw1_mode"].empty());
        keys={};keys.b=true;sw1.update(keys);
        keys={};keys.a=true;assert(sw1.update(keys).action==nlauncher::Action::LaunchSw1);
        // Reset tab to All and clean up synthetic SW1 folder + recent.txt
        keys={};keys.r=true;sw1.update(keys);assert(sw1.platform_tab_index()==0);
        std::error_code rec;
        std::filesystem::remove_all(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/"+sw1_id)),rec);
        std::filesystem::remove(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/recent.txt")),rec);
    }
    // Verify Switch 2 NUP Direct <-> LayeredFS toggle (Options row 0 in both modes!) and 720p/1080p/4K drawing
    {
        const auto prev_cfg=Flow::ReadSettings(games[0].Folder()+"/game.cfg");
        nlauncher::Menu sw2;sw2.start();
        sw2.set_system_status({13,45,88,false});
        keys={};keys.x=true;sw2.update(keys);
        keys={};keys.a=true;sw2.update(keys); // row 0: Direct -> LayeredFS
        auto lfs_cfg=Flow::ReadSettings(games[0].Folder()+"/game.cfg");
        assert(lfs_cfg["force_lfs"]=="1"&&lfs_cfg["sw2_mode"].empty());
        keys={};keys.b=true;sw2.update(keys); // close info dialog
        keys={};keys.a=true;assert(sw2.update(keys).action==nlauncher::Action::LaunchSw1);
        // Switch back: row 0: LayeredFS -> Direct (no duplicate mode row!)
        keys={};keys.x=true;sw2.update(keys);
        keys={};keys.a=true;sw2.update(keys);
        auto dir_cfg=Flow::ReadSettings(games[0].Folder()+"/game.cfg");
        assert(dir_cfg["sw2_mode"]=="direct"&&dir_cfg["force_lfs"].empty());
        keys={};keys.b=true;sw2.update(keys);
        keys={};keys.a=true;assert(sw2.update(keys).action==nlauncher::Action::Launch);
        SwitchFrontend::Ui::Canvas canvas;sw2.draw(canvas);
        canvas.Resize(1920,1080);sw2.draw(canvas);
        // Exercise smooth animation settling + dock animation
        keys={};keys.right=true;sw2.update(keys);
        assert(sw2.animates());
        for(int step=0;step<80;++step)sw2.tick(0.016f);
        assert(!sw2.animates());
        sw2.draw(canvas);
        keys={};keys.down=true;sw2.update(keys);
        assert(sw2.animates());
        for(int step=0;step<80;++step)sw2.tick(0.016f);
        assert(!sw2.animates());
        sw2.draw(canvas);
        canvas.Resize(3840,2160);sw2.draw(canvas);
        Flow::WriteSettings(games[0].Folder()+"/game.cfg",prev_cfg);
        std::error_code rec;std::filesystem::remove(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/recent.txt")),rec);
    }
    // Verify 12-game carousel cap + 13th "All software" tile opening grid + long title marquee draw
    {
        std::vector<std::string> extras;
        for(int i=0;i<8;++i){
            char hex[20];std::snprintf(hex,sizeof hex,"010099990000%04x",i);
            const std::string id=hex;
            const std::string gdir=std::string(Flow::kHome)+"/"+id+"/game";
            Flow::MakeFolders(gdir+"/exefs");
            std::ofstream info(Flow::OnCard(gdir+"/info.txt"),std::ios::binary);
            if(i==0)info<<"title_id="<<id<<"\ntitle=A Very Long Synthetic Title Name Designed To Exercise The Switch 2 Marquee Scroller Safely\nversion=1.0.0\nkind=1\naspace=3\n";
            else info<<"title_id="<<id<<"\ntitle=Extra Title "<<i<<"\nversion=1.0.0\nkind=1\naspace=3\n";
            extras.push_back(id);
        }
        nlauncher::Menu big;big.start();
        assert(big.visible_game_count()==14);
        // Switch to Switch 1 tab where the long-title synthetic game is slot 0, verify marquee overflow animates & draws cleanly
        keys={};keys.l=true;big.update(keys);
        SwitchFrontend::Ui::Canvas c1080;c1080.Resize(1920,1080);
        big.draw(c1080);
        assert(big.animates());
        for(int step=0;step<120;++step)big.tick(0.016f);
        big.draw(c1080);
        keys={};keys.r=true;big.update(keys); // back to All
        // Move right 12 times to land on the 13th slot ("All software" tile), then A opens AllGames grid
        for(int i=0;i<12;++i){keys={};keys.right=true;big.update(keys);}
        big.snap_animations();
        keys={};keys.a=true;assert(big.update(keys).action==nlauncher::Action::None);
        assert(big.in_library());
        big.draw(c1080);
        keys={};keys.b=true;big.update(keys);
        std::error_code rec;
        for(const auto& id:extras)std::filesystem::remove_all(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/"+id)),rec);
    }
    // Verify 1-level per-game subfolder scanning
    {
        namespace fs=std::filesystem;
        const fs::path src=fs::u8path(Flow::OnCard(games[0].path));
        const fs::path sub_dir=fs::u8path(Flow::OnCard(std::string(Flow::kDefaultGames)+"/Subfolder Title"));
        std::error_code ec;
        fs::create_directories(sub_dir,ec);
        const fs::path dst=sub_dir/src.filename();
        fs::copy(src,dst,fs::copy_options::recursive|fs::copy_options::overwrite_existing,ec);
        assert(!ec);
        auto scanned=Flow::ScanGames(Flow::kDefaultGames);
        bool found_sub=false;
        for(const auto& g:scanned){
            if(g.path.find("/Subfolder Title/")!=std::string::npos&&g.error.empty()&&!g.id.empty()){found_sub=true;break;}
        }
        assert(found_sub&&scanned.size()==7);
        fs::remove_all(sub_dir,ec);
        assert(Flow::ScanGames(Flow::kDefaultGames).size()==6);
    }
    // Exhaustive verification of Turing 16Bx2 GOB swizzle vs exact libounce cpuwinPixelOffset reference
    {
        auto verify_swizzle=[](std::uint32_t w,std::uint32_t h){
            const std::size_t need=nx2link::turing_gob_required_bytes(w,h);
            assert(need>0);
            std::vector<std::uint32_t> src(static_cast<std::size_t>(w)*h);
            for(std::uint32_t y=0;y<h;++y)
                for(std::uint32_t x=0;x<w;++x)
                    src[static_cast<std::size_t>(y)*w+x]=0xFF000000u|((y&0xFFFu)<<12)|(x&0xFFFu);
            const std::uint32_t blocks_y=((h>>3)+15u)>>4;
            std::vector<std::uint8_t> dst(need,0u);
            // Split across two bands to test the 4K dual-core split path too
            const std::uint32_t mid=blocks_y>>1;
            nx2link::swizzle_rgba8_to_turing_gob_band(src.data(),dst.data(),w,h,0,mid);
            nx2link::swizzle_rgba8_to_turing_gob_band(src.data(),dst.data(),w,h,mid,blocks_y);
            for(std::uint32_t y=0;y<h;++y){
                for(std::uint32_t x=0;x<w;++x){
                    const std::uint32_t off=nx2link::turing_gob_pixel_offset(w,x,y);
                    assert(off+4u<=dst.size());
                    std::uint32_t got=0;
                    std::memcpy(&got,dst.data()+off,4);
                    assert(got==src[static_cast<std::size_t>(y)*w+x]);
                }
            }
        };
        verify_swizzle(1280,720);
        verify_swizzle(1920,1080);
        verify_swizzle(3840,2160);
    }
    // Verify touch screen navigation: tabs, game focus + launch, single-tap dock, modal tap-outside, carousel drag
    {
        nlauncher::Menu tm;tm.start();
        SwitchFrontend::Ui::Canvas c1080;c1080.Resize(1920,1080);
        tm.draw(c1080); // populate exact tab rects
        auto tap=[&](float x,float y)->nlauncher::Request{
            tm.update_touch({true,x,y});
            return tm.update_touch({false,x,y});
        };
        // Tap Switch 2 tab -> tab 1, then Todos tab -> tab 0
        tap(290.0f,59.0f);assert(tm.platform_tab_index()==1);
        tap(150.0f,59.0f);assert(tm.platform_tab_index()==0);
        // Tap second game tile (unfocused -> selects it, does NOT launch)
        assert(tap(400.0f,350.0f).action==nlauncher::Action::None);
        assert(tm.selected_game_id()==games[1].id);
        // Tap second game tile again (already focused -> launches it!)
        assert(tap(400.0f,350.0f).action==nlauncher::Action::Launch);
        // Single tap bottom dock icon 0 (USB MTP) -> opens immediately!
        assert(tap(448.0f,566.0f).action==nlauncher::Action::StartMtp);
        // Single tap bottom dock icon 3 (Settings) -> opens Settings immediately; tap outside closes back to HOME
        tap(448.0f+3.0f*96.0f,566.0f);assert(!tm.in_library());
        tap(60.0f,60.0f);assert(tm.in_library());
        // Single tap bottom dock icon 4 (Exit) -> returns Action::Exit immediately
        assert(tap(448.0f+4.0f*96.0f,566.0f).action==nlauncher::Action::Exit);
        // Horizontal drag on carousel moves scroll smoothly without launching
        tm.update_touch({true,700.0f,350.0f});
        tm.update_touch({true,450.0f,350.0f});
        assert(tm.update_touch({false,450.0f,350.0f}).action==nlauncher::Action::None);
        // Tap empty footer area to the left of X Options must NOT open Options!
        tm.draw(c1080);
        tap(700.0f,682.0f);assert(tm.in_library());
        // Open AllGames grid via ZR, draw to populate exact footer_hits, verify vertical drag & tapping "B Voltar" returns to HOME (not Options!)
        keys={};keys.zr=true;tm.update(keys);
        tm.draw(c1080);
        // Vertical drag inside grid should not launch
        tm.update_touch({true,640.0f,520.0f});
        tm.update_touch({true,640.0f,290.0f});
        assert(tm.update_touch({false,640.0f,290.0f}).action==nlauncher::Action::None);
        // Tap far-left of footer must do nothing; tapping B Voltar (~x=910) must NOT open Options
        tap(600.0f,682.0f);assert(tm.in_library());
        std::error_code rec;std::filesystem::remove(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/recent.txt")),rec);
    }
    std::cout<<"PASS: Switch 2 HOME UI, touch controls, 12-game MRU carousel, All software grid, platform tabs, dock, Options+Advanced, SW1/SW2 toggles, 720p/1080p/4K draw, Turing GOB swizzle and subfolder scanning\n";
}
