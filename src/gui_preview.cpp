// SPDX-License-Identifier: GPL-2.0-or-later
#include "gui.hpp"
#include <cstdio>
#include <filesystem>
using namespace SwitchFrontend::Ui;
static void save(nlauncher::Menu& menu,Canvas& canvas,const std::string& out){
    menu.draw(canvas);auto* f=std::fopen(out.c_str(),"wb");if(!f)throw std::runtime_error("Preview output unavailable");
    std::fprintf(f,"P6\n%d %d\n255\n",canvas.Width(),canvas.Height());
    for(int i=0;i<canvas.Width()*canvas.Height();++i){auto p=canvas.Data()[i];unsigned char rgb[]={static_cast<unsigned char>(p),static_cast<unsigned char>(p>>8),static_cast<unsigned char>(p>>16)};std::fwrite(rgb,1,3,f);}
    std::fclose(f);
}
int main(int argc,char** argv){
    if(argc!=3)return 2;
    Flow::SetCardRoot(argv[1]);std::filesystem::create_directories(argv[2]);
    nlauncher::Menu menu;Canvas canvas;canvas.Resize(1920,1080);
    menu.set_system_status({13,45,88,false});
    menu.start();
    // Initial HOME preview (focused on slot 0, showing right 1/4 peeking cover)
    save(menu,canvas,std::string(argv[2])+"/library.ppm");
    // Scrolled HOME preview: move right 5 times so carousel scrolls to show left 1/4 peek, then left twice to center on a middle tile
    nlauncher::Keys k;
    for(int i=0;i<5;++i){k={};k.right=true;menu.update(k);}
    k={};k.left=true;menu.update(k);k={};k.left=true;menu.update(k);
    menu.snap_animations();
    save(menu,canvas,std::string(argv[2])+"/library_scrolled.ppm");
    // Move back to slot 0 for remaining previews
    for(int i=0;i<3;++i){k={};k.left=true;menu.update(k);}
    menu.snap_animations();
    // Dock focus preview
    k={};k.down=true;menu.update(k);menu.snap_animations();save(menu,canvas,std::string(argv[2])+"/dock.ppm");
    // Settings via dock (USB=0, Folder=1, Refresh=2, Settings=3)
    for(int i=0;i<3;++i){k={};k.right=true;menu.update(k);}
    k={};k.a=true;menu.update(k);save(menu,canvas,std::string(argv[2])+"/settings.ppm");
    // Folder picker via Settings row 1 ("Games folder")
    k={};k.down=true;menu.update(k);k={};k.a=true;menu.update(k);save(menu,canvas,std::string(argv[2])+"/folder.ppm");
    k={};k.y=true;menu.update(k); // back to Settings
    k={};k.b=true;menu.update(k); // back to HOME (dock)
    k={};k.up=true;menu.update(k); // back to game row
    // Game options via X
    k={};k.x=true;menu.update(k);save(menu,canvas,std::string(argv[2])+"/options.ppm");
    // Memory profile (row 2 in SW2 Direct options: Mode=0, Mods=1, Memory=2)
    k={};k.down=true;menu.update(k);k={};k.down=true;menu.update(k);
    k={};k.a=true;menu.update(k);save(menu,canvas,std::string(argv[2])+"/memory.ppm");
    k={};k.b=true;menu.update(k);k={};k.b=true;menu.update(k);
    menu.report("Preparando o jogo","Conferindo módulos e integridade dos arquivos.\nO NUP original permanece intacto.",true,0.42f);
    save(menu,canvas,std::string(argv[2])+"/progress.ppm");
    nlauncher::MtpView mtp{};
    mtp.state=nlauncher::MtpView::State::Transfer;
    mtp.dir=nlauncher::MtpView::Dir::ToSwitch;
    mtp.usb_mps=1024;
    mtp.filename="Donkey Kong Bananza.nup";
    mtp.done=680ull*1024*1024;
    mtp.total=1600ull*1024*1024;
    mtp.speed_mib_s=154.6;
    mtp.files_to_switch=2;
    mtp.bytes_to_switch=2150ull*1024*1024;
    mtp.sd_free=142ull*1024*1024*1024;
    mtp.sd_total=238ull*1024*1024*1024;
    mtp.logs={"USB: USB 3.0 SuperSpeed (mps=1024)","Session opened by PC","<- PC Pokopia.nup (1.42 GiB)"};
    menu.open_mtp(mtp);
    save(menu,canvas,std::string(argv[2])+"/mtp.ppm");
    menu.close_mtp();
    return 0;
}
