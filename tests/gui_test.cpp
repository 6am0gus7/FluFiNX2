// SPDX-License-Identifier: GPL-2.0-or-later
#include "gui.hpp"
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
    nlauncher::Menu menu;menu.start();nlauncher::Keys keys;keys.y=true;menu.update(keys);keys={};keys.a=true;menu.update(keys);
    keys={};keys.right=true;menu.update(keys);keys={};keys.down=true;menu.update(keys);keys={};keys.right=true;menu.update(keys);keys={};keys.a=true;menu.update(keys);
    auto cfg=Flow::ReadSettings(games[0].Folder()+"/game.cfg");assert(cfg["memory"]=="2048"&&cfg["room"]=="128"&&cfg["save"]=="slot 2"&&cfg["mods"]=="night");
    keys={};keys.b=true;menu.update(keys);keys={};keys.a=true;auto launch=menu.update(keys);assert(launch.action==nlauncher::Action::Launch&&launch.memory.game_mb==2048&&launch.memory.loader_mb==128);
    keys={};keys.y=true;menu.update(keys);keys={};keys.a=true;menu.update(keys);keys={};keys.x=true;menu.update(keys);keys={};keys.a=true;menu.update(keys);keys={};keys.b=true;menu.update(keys);
    keys={};keys.y=true;menu.update(keys);keys={};keys.down=true;menu.update(keys);keys={};keys.a=true;assert(menu.update(keys).action==nlauncher::Action::Prepare);
    menu.report("Teste","Progresso",true,.5f);assert(menu.update(keys).action==nlauncher::Action::None);
    keys={};keys.b=true;assert(menu.update(keys).action==nlauncher::Action::None);assert(menu.wants_cancel());
    menu.finish_job("OK","Concluído");menu.update(keys);keys={};keys.minus=true;menu.update(keys);keys={};keys.y=true;menu.update(keys);
    auto settings=Flow::ReadSettings(Flow::kMenuCfg);assert(settings["games"]==Flow::kDefaultGames);
    nlauncher::Menu again;again.start();keys={};keys.a=true;assert(again.update(keys).action==nlauncher::Action::Launch);
    // Settings now has 6 rows (0..5): 0=language, 1=library_filter, 2=game_language, 3=sw1_console_mode, 4=allow_exploit_donors, 5=auto_mtp.
    auto startupCfg=Flow::ReadSettings(Flow::kMenuCfg);startupCfg["other_setting"]="keep";Flow::WriteSettings(Flow::kMenuCfg,startupCfg);
    nlauncher::Menu enabled;enabled.start();
    assert(!enabled.is_english()&&!enabled.is_spanish());
    keys={};keys.l=true;enabled.update(keys);assert(!enabled.in_library());keys={};keys.a=true;enabled.update(keys);assert(enabled.is_english());keys={};keys.b=true;enabled.update(keys);
    auto langCfg=Flow::ReadSettings(Flow::kMenuCfg);assert(langCfg["language"]=="en"&&langCfg["other_setting"]=="keep");
    nlauncher::Menu englishMenu;englishMenu.start();assert(englishMenu.is_english());
    keys={};keys.l=true;englishMenu.update(keys);keys={};keys.right=true;englishMenu.update(keys);assert(englishMenu.is_spanish()&&!englishMenu.is_english());keys={};keys.b=true;englishMenu.update(keys);
    assert(Flow::ReadSettings(Flow::kMenuCfg)["language"]=="es");
    nlauncher::Menu spanishMenu;spanishMenu.start();assert(spanishMenu.is_spanish());
    keys={};keys.l=true;spanishMenu.update(keys);keys={};keys.right=true;spanishMenu.update(keys);assert(!spanishMenu.is_english()&&!spanishMenu.is_spanish());keys={};keys.b=true;spanishMenu.update(keys);
    assert(Flow::ReadSettings(Flow::kMenuCfg)["language"]=="pt");
    keys={};keys.zr=true;spanishMenu.update(keys);assert(Flow::ReadSettings(Flow::kMenuCfg)["library_filter"]=="folder");
    keys={};keys.zr=true;spanishMenu.update(keys);assert(Flow::ReadSettings(Flow::kMenuCfg)["library_filter"]=="extracted");
    keys={};keys.zr=true;spanishMenu.update(keys);assert(Flow::ReadSettings(Flow::kMenuCfg)["library_filter"]=="all");
    // Row 2: game_language (2x down from 0)
    keys={};keys.l=true;spanishMenu.update(keys);keys={};keys.down=true;spanishMenu.update(keys);keys={};keys.down=true;spanishMenu.update(keys);keys={};keys.right=true;spanishMenu.update(keys);keys={};keys.right=true;spanishMenu.update(keys);assert(spanishMenu.game_language_code()=="es-419");keys={};keys.b=true;spanishMenu.update(keys);
    assert(Flow::ReadSettings(Flow::kMenuCfg)["game_language"]=="es-419");
    // Row 3: Global Switch 1 Direct display mode (3x down from 0): Console -> Docked -> Handheld -> Console.
    keys={};keys.l=true;spanishMenu.update(keys);for(int i=0;i<3;++i){keys={};keys.down=true;spanishMenu.update(keys);}
    keys={};keys.right=true;spanishMenu.update(keys);assert(spanishMenu.sw1_console_mode_code()=="docked");assert(Flow::ReadSettings(Flow::kMenuCfg)["sw1_console_mode"]=="docked");
    keys={};keys.right=true;spanishMenu.update(keys);assert(spanishMenu.sw1_console_mode_code()=="handheld");assert(Flow::ReadSettings(Flow::kMenuCfg)["sw1_console_mode"]=="handheld");
    keys={};keys.b=true;spanishMenu.update(keys);
    nlauncher::Menu langReload;langReload.start();assert(langReload.game_language_code()=="es-419");assert(langReload.sw1_console_mode_code()=="handheld");assert(!langReload.allow_exploit_manual());assert(langReload.auto_mtp_enabled());
    keys={};keys.l=true;langReload.update(keys);for(int i=0;i<3;++i){keys={};keys.down=true;langReload.update(keys);}keys={};keys.right=true;langReload.update(keys);assert(langReload.sw1_console_mode_code().empty());assert(Flow::ReadSettings(Flow::kMenuCfg)["sw1_console_mode"].empty());keys={};keys.b=true;langReload.update(keys);
    // Row 5 (1x up from 0): Auto-MTP
    keys={};keys.l=true;langReload.update(keys);keys={};keys.up=true;langReload.update(keys);keys={};keys.a=true;langReload.update(keys);assert(!langReload.auto_mtp_enabled());assert(Flow::ReadSettings(Flow::kMenuCfg)["auto_mtp"]=="0");keys={};keys.b=true;langReload.update(keys);
    nlauncher::Menu mtpOffReload;mtpOffReload.start();assert(!mtpOffReload.auto_mtp_enabled());
    keys={};keys.l=true;mtpOffReload.update(keys);keys={};keys.up=true;mtpOffReload.update(keys);keys={};keys.a=true;mtpOffReload.update(keys);assert(mtpOffReload.auto_mtp_enabled());assert(Flow::ReadSettings(Flow::kMenuCfg)["auto_mtp"]=="1");keys={};keys.b=true;mtpOffReload.update(keys);
    // Row 4 (2x up from 0): allow_exploit_donors
    keys={};keys.l=true;langReload.update(keys);keys={};keys.up=true;langReload.update(keys);keys={};keys.up=true;langReload.update(keys);keys={};keys.a=true;langReload.update(keys);assert(langReload.allow_exploit_manual());assert(Flow::ReadSettings(Flow::kMenuCfg)["allow_exploit_donors"]=="1");keys={};keys.b=true;langReload.update(keys);
    keys={};keys.l=true;langReload.update(keys);keys={};keys.up=true;langReload.update(keys);keys={};keys.up=true;langReload.update(keys);keys={};keys.a=true;langReload.update(keys);assert(!langReload.allow_exploit_manual());assert(Flow::ReadSettings(Flow::kMenuCfg)["allow_exploit_donors"]=="0");keys={};keys.b=true;langReload.update(keys);
    assert(!Flow::Exists(games[0].Folder()+"/debug"));
    keys={};keys.y=true;enabled.update(keys);for(int i=0;i<8;++i){keys={};keys.down=true;enabled.update(keys);}keys={};keys.a=true;enabled.update(keys);assert(Flow::Exists(games[0].Folder()+"/debug"));
    keys={};keys.a=true;enabled.update(keys);assert(!Flow::Exists(games[0].Folder()+"/debug"));keys={};keys.b=true;enabled.update(keys);
    keys={};keys.zl=true;assert(enabled.update(keys).action==nlauncher::Action::StartMtp);
    nlauncher::MtpView mtp{};mtp.state=nlauncher::MtpView::State::WaitingCable;
    enabled.open_mtp(mtp);assert(enabled.in_mtp()&&!enabled.in_library()&&!enabled.mtp_stopping_requested());
    keys={};keys.a=true;assert(enabled.update(keys).action==nlauncher::Action::None);
    keys={};keys.b=true;assert(enabled.update(keys).action==nlauncher::Action::StopMtp);assert(enabled.mtp_stopping_requested());
    assert(enabled.update(keys).action==nlauncher::Action::None);
    enabled.close_mtp();assert(enabled.in_library()&&!enabled.in_mtp()&&!enabled.mtp_stopping_requested());
    // Synthetic Switch 1 extracted game: verify Direct <-> LayeredFS toggle persists and selects Action::LaunchSw1Direct.
    {
        const std::string sw1_id="0100123456789000";
        const std::string sw1_game=std::string(Flow::kHome)+"/"+sw1_id+"/game";
        Flow::MakeFolders(sw1_game+"/exefs");
        {
            std::ofstream info(Flow::OnCard(sw1_game+"/info.txt"),std::ios::binary);
            info<<"title_id="<<sw1_id<<"\ntitle=Synthetic SW1\nversion=1.0.0\nkind=1\naspace=3\n";
        }
        nlauncher::Menu sw1;sw1.start();
        // Press ZR twice to filter to "Extracted" (shows only our synthetic Switch 1 game).
        keys={};keys.zr=true;sw1.update(keys);keys={};keys.zr=true;sw1.update(keys);
        keys={};keys.a=true;assert(sw1.update(keys).action==nlauncher::Action::LaunchSw1);
        keys={};keys.y=true;sw1.update(keys);
        for(int i=0;i<9;++i){keys={};keys.down=true;sw1.update(keys);}
        keys={};keys.a=true;sw1.update(keys);
        assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["sw1_mode"]=="direct");
        keys={};keys.b=true;sw1.update(keys); // close info dialog
        keys={};keys.a=true;assert(sw1.update(keys).action==nlauncher::Action::LaunchSw1Direct);
        // Verify per-game Switch 1 Direct display mode override (Options row 10): Global -> Docked -> Handheld -> System -> Global.
        keys={};keys.y=true;sw1.update(keys);
        for(int i=0;i<10;++i){keys={};keys.down=true;sw1.update(keys);}
        keys={};keys.a=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"]=="docked");
        keys={};keys.right=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"]=="handheld");
        keys={};keys.right=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"]=="system");
        keys={};keys.right=true;sw1.update(keys);assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["mode"].empty());
        keys={};keys.up=true;sw1.update(keys);
        keys={};keys.a=true;sw1.update(keys);
        assert(Flow::ReadSettings(std::string(Flow::kHome)+"/"+sw1_id+"/game.cfg")["sw1_mode"].empty());
        keys={};keys.b=true;sw1.update(keys);
        keys={};keys.a=true;assert(sw1.update(keys).action==nlauncher::Action::LaunchSw1);
        // Reset filter to All and remove synthetic SW1 folder so preview fixture stays 6 NUPs.
        keys={};keys.zr=true;sw1.update(keys);
        std::error_code rec;std::filesystem::remove_all(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/"+sw1_id)),rec);
    }
    // Verify 1-level per-game subfolder scanning (supports both SW2 .nup and SW1 Direct subfolders).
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
    std::cout<<"PASS: six synthetic titles, split metadata, accents, actions, busy cancellation, profile persistence, startup-check policy, language toggle, preferences, MTP screen, SW1 Direct toggle, subfolder scanning and update confirmation\n";
}
