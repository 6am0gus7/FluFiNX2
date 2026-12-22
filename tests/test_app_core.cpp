// SPDX-License-Identifier: MIT
#include "nx2link/i18n.hpp"
#include "nx2link/profile.hpp"
#include "nx2link/layout.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
using namespace nx2link;
namespace fs=std::filesystem;
static unsigned cases;
template<class F> void rejects(F f){bool threw=false;try{f();}catch(const std::exception&){threw=true;}assert(threw);++cases;}
static void write(const fs::path& p,const std::vector<uint8_t>& b){fs::create_directories(p.parent_path());std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(b.data()),b.size());assert(bool(f));}
static std::vector<uint8_t> read(const fs::path& p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char** argv){
    assert(argc==2);auto root=fs::path(argv[1]);fs::create_directories(root);
    assert(parse_memory("8192",true)==8192&&parse_memory("",false)==0&&step_memory(0,-1,true)==8992&&step_memory(8992,1,true)==0);++cases;
    rejects([&]{parse_memory("8993",true);});rejects([&]{parse_memory("64",false);});
    auto args=launch_arguments("sdmc:/switch/flufinx2/flufinx2.nro","sdmc:/Jogos com espaços/Game.nup","sdmc:/switch/flufinx2/flufinx2.nro",512);assert(args.find(" room=512")!=std::string::npos&&args.find("\"room=")==std::string::npos);++cases;
    rejects([&]{launch_arguments("x","bad\"path","y",0);});
    // 1. Migrate legacy /switch/n-launcher -> /switch/flufinx2 (rename whole folder + rewrite menu.cfg)
    auto sd_nl=root/"card_nl";auto leg_nl=sd_nl/"switch/n-launcher";
    write(leg_nl/"content/hash/0000.bin",{7,8});
    write(leg_nl/"0400000000000000/save/a",{9});
    write(leg_nl/"compat/compat0.nso",{1,2,3});
    write(leg_nl/"n-launcher.nro",{0x4E,0x52,0x4F,0x30});
    {std::ofstream cfg(leg_nl/"menu.cfg");cfg<<"games=/switch/n-launcher/input\n";}
    auto moved_nl=migrate_layout(sd_nl,"sdmc:/switch/n-launcher/n-launcher.nro");
    assert(moved_nl.moved&&moved_nl.executable=="sdmc:/switch/flufinx2/n-launcher.nro");
    auto now_nl=sd_nl/"switch/flufinx2";
    assert((read(now_nl/"content/hash/0000.bin")==std::vector<uint8_t>{7,8}));
    assert((read(now_nl/"compat/compat0.nso")==std::vector<uint8_t>{1,2,3}));
    auto cfg_nl=read(now_nl/"menu.cfg");assert(std::string(cfg_nl.begin(),cfg_nl.end()).find("/switch/flufinx2/input")!=std::string::npos);++cases;
    assert(!migrate_layout(sd_nl,moved_nl.executable).moved);++cases;
    // 2. Migrate older legacy /switch/nx2-link -> /switch/flufinx2
    auto sd=root/"card";auto legacy=sd/"switch/nx2-link";
    write(legacy/"content/hash/0000.bin",{7,8});
    write(legacy/"0400000000000000/save/a",{9});
    write(legacy/"nx2-link-switch2.nro",{0x4E,0x52,0x4F,0x30});
    {std::ofstream cfg(legacy/"menu.cfg");cfg<<"games=/switch/nx2-link/input\n";}
    auto moved=migrate_layout(sd,"sdmc:/switch/nx2-link/nx2-link-switch2.nro");
    assert(moved.moved&&moved.executable=="sdmc:/switch/flufinx2/nx2-link-switch2.nro");
    auto now=sd/"switch/flufinx2";
    assert((read(now/"content/hash/0000.bin")==std::vector<uint8_t>{7,8}));
    auto cfg=read(now/"menu.cfg");assert(std::string(cfg.begin(),cfg.end()).find("/switch/flufinx2/input")!=std::string::npos);++cases;
    assert(!migrate_layout(sd,moved.executable).moved);++cases;
    // 3. Preserve conflicts without overwriting
    auto other=root/"both";write(other/"switch/n-launcher/menu.cfg",{1});write(other/"switch/flufinx2/menu.cfg",{2});
    rejects([&]{migrate_layout(other,"sdmc:/switch/flufinx2/flufinx2.nro");});
    assert(read(other/"switch/n-launcher/menu.cfg")[0]==1&&read(other/"switch/flufinx2/menu.cfg")[0]==2);
    // 4. Fresh flufinx2.nro already installed in /switch/flufinx2/ merges non-.nro data (skipping .runtime) from /switch/n-launcher/
    auto fresh=root/"fresh";write(fresh/"switch/n-launcher/content/hash/0000.bin",{3});write(fresh/"switch/n-launcher/.runtime/old.nro",{4});write(fresh/"switch/flufinx2/flufinx2.nro",{5});
    assert(migrate_layout(fresh,"sdmc:/switch/flufinx2/flufinx2.nro").moved);
    assert(read(fresh/"switch/flufinx2/content/hash/0000.bin")[0]==3);
    assert(!fs::exists(fresh/"switch/flufinx2/.runtime/old.nro"));++cases;
    // 5. i18n language parsing and localized error strings (PT / EN / ES)
    assert(parse_ui_lang("pt")==UiLang::Pt&&parse_ui_lang("en")==UiLang::En&&parse_ui_lang("es")==UiLang::Es&&parse_ui_lang("es-ES")==UiLang::Es&&parse_ui_lang("unknown")==UiLang::Pt);
    assert(std::string(ui_lang_code(UiLang::Es))=="es"&&std::string(ui_lang_name(UiLang::Es))=="Español");
    set_ui_lang(UiLang::En);
    try{parse_memory("8993",true);assert(false);}catch(const std::exception& e){assert(std::string(e.what()).find("outside supported range")!=std::string::npos);}
    set_ui_lang(UiLang::Es);
    try{parse_memory("8993",true);assert(false);}catch(const std::exception& e){assert(std::string(e.what()).find("fuera del límite")!=std::string::npos);}
    set_ui_lang(UiLang::Pt);++cases;
    std::cout<<"PASS "<<cases<<" app-core checks: profiles, i18n and FluFiNX2 directory migration\n";
}
