// SPDX-License-Identifier: GPL-2.0-or-later
// N Launcher frontend. Uses the nx2-flow/Toronja software canvas; upstream notices are preserved.
#include "gui.hpp"
#include "images.h"
#include "nx2link/sw1_container.hpp"
#include "nx2link/version.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <stdexcept>

namespace nlauncher {
using namespace SwitchFrontend::Ui;
namespace {
const u32 bg=MakeColor(12,17,25),panel=MakeColor(22,29,40),line=MakeColor(43,54,70);
const u32 white=MakeColor(238,244,250),muted=MakeColor(144,162,184),accent=MakeColor(80,226,184);
void image(Canvas& c,const Image& i,int x,int y,int w,int h){
    if(i.Empty())return;
    for(int dy=0;dy<h;++dy)for(int dx=0;dx<w;++dx)
        c.Data()[(y+dy)*c.Width()+x+dx]=i.px[(dy*i.h/h)*i.w+dx*i.w/w];
}
Flow::Settings game_settings(const Flow::Game& game){
    auto path=game.Folder()+"/game.cfg";auto file=std::filesystem::u8path(Flow::OnCard(path));auto backup=file;backup+=".profile-backup";
    if(!std::filesystem::exists(file)&&std::filesystem::exists(backup))std::filesystem::rename(backup,file);
    return Flow::ReadSettings(path);
}
void save_memory(const Flow::Game& game,const nx2link::MemoryProfile& memory){
    auto path=game.Folder()+"/game.cfg";auto cfg=game_settings(game);cfg["memory"]=memory.game_mb?std::to_string(memory.game_mb):"";cfg["room"]=memory.loader_mb?std::to_string(memory.loader_mb):"";
    auto expected=cfg;for(auto it=expected.begin();it!=expected.end();)if(it->second.empty())it=expected.erase(it);else ++it;
    auto stage=path+".profile-part";
    if(!Flow::WriteSettings(stage,cfg)||Flow::ReadSettings(stage)!=expected)throw std::runtime_error(nx2link::tr("Não foi possível conferir o perfil gravado","Could not verify saved profile","No se pudo verificar el perfil guardado"));
    auto file=std::filesystem::u8path(Flow::OnCard(path)),temporary=std::filesystem::u8path(Flow::OnCard(stage));auto backup=file;backup+=".profile-backup";
    bool existed=std::filesystem::exists(file);if(existed){std::filesystem::remove(backup);std::filesystem::rename(file,backup);}
    try{std::filesystem::rename(temporary,file);}catch(...){if(existed)std::filesystem::rename(backup,file);throw;}
    std::error_code ec;std::filesystem::remove(backup,ec);
    auto told_path=std::filesystem::u8path(Flow::OnCard(game.Folder()+"/told"));
    if(memory.game_mb){
        std::ofstream tf(told_path,std::ios::binary|std::ios::trunc);
        if(tf)tf<<memory.game_mb<<"\n";
    }else{
        std::filesystem::remove(told_path,ec);
    }
}
std::string parent(std::string p){auto n=p.find_last_of('/');return n==0?"/":p.substr(0,n);}
bool sw1_extracted(const Flow::Game& g){return !g.id.empty()&&Flow::Exists(g.Folder()+"/game/info.txt");}
bool sw1_direct_eligible(const Flow::Game& g){
    return g.is_switch1&&!g.id.empty()&&g.id.size()>=2&&g.id[0]=='0'&&g.id[1]=='1'&&
           (g.format=="nsp"||g.format=="xci"||g.format=="sw1");
}
bool sw1_direct_enabled(const Flow::Game& g){
    return sw1_direct_eligible(g)&&Flow::ReadSettings(g.Folder()+"/game.cfg")["sw1_mode"]=="direct";
}
std::string effective_update(const Flow::Game& g){
    if(!g.id.empty()){
        auto cfg=game_settings(g);
        if(cfg["update_path"]=="off")return {};
        if(!cfg["update_path"].empty()&&Flow::Exists(cfg["update_path"]))return cfg["update_path"];
    }
    return g.update_path;
}
bool update_is_disabled(const Flow::Game& g){
    return !g.id.empty()&&game_settings(g)["update_path"]=="off";
}
// The game's DLC files chosen in the update picker (game.cfg dlc_paths, card paths joined by '|'), those still on the card.
std::vector<std::string> picked_dlcs(const Flow::Game& g){
    std::vector<std::string> out;
    if(g.id.empty())return out;
    const std::string all=game_settings(g)["dlc_paths"];
    for(size_t at=0;at<all.size();){
        const size_t end=std::min(all.find('|',at),all.size());
        const std::string one=all.substr(at,end-at);
        if(!one.empty()&&Flow::Exists(one)&&std::find(out.begin(),out.end(),one)==out.end())out.push_back(one);
        at=end+1;
    }
    return out;
}
// Every DLC package of the game: those found in the games folder (the library pairs them by id) and those picked by hand.
std::vector<std::string> game_dlcs(const Flow::Game& g){
    auto out=picked_dlcs(g);
    for(const auto& one:g.dlc_paths)if(std::find(out.begin(),out.end(),one)==out.end())out.push_back(one);
    return out;
}
// The game's DLC turned off (game.cfg dlc=0): none extracted, and the game is told it has none. On by default.
bool dlc_is_off(const Flow::Game& g){return !g.id.empty()&&game_settings(g)["dlc"]=="0";}
// What a Switch 1 package on the card is to a game: 1 an update, 2 one of its DLC, 3 another game's DLC, 0 neither or not
// read (no prod.keys, not a Switch 1 package).
int package_role(const std::string& card_path,const std::string& game_id){
    try{
        nx2link::KeySet keys;std::string kp,ke,e;
        if(!nx2link::load_default_prod_keys(Flow::CardRoot(),keys,kp,ke))return 0;
        nx2link::Input in{std::filesystem::u8path(Flow::OnCard(card_path))};
        nx2link::Sw1Metadata m;
        if(!nx2link::read_sw1_metadata(in,keys,m,e))return 0;
        if(m.is_dlc){
            char hex[20];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(nx2link::aoc_application_of(m.title_id)));
            std::string id=game_id;for(auto& c:id)c=char(std::tolower(static_cast<unsigned char>(c)));
            return id==hex?2:3;
        }
        return m.is_update?1:0;
    }catch(const std::exception&){return 0;}
}
std::string basename_of(const std::string& p){auto n=p.find_last_of('/');return n==std::string::npos?p:p.substr(n+1);}
struct GameLangOption { const char* code; const char* pt; const char* en; const char* es; };
constexpr GameLangOption kGameLangs[]={
    {"","Sistema (padrão)","System (default)","Sistema (predet.)"},
    {"pt-BR","Português (BR)","Portuguese (BR)","Portugués (BR)"},
    {"es-419","Español (LatAm)","Spanish (LatAm)","Español (LatAm)"},
    {"es","Español (ES)","Spanish (ES)","Español (ES)"},
    {"en-US","English (US)","English (US)","Inglés (US)"},
    {"en-GB","English (UK)","English (UK)","Inglés (UK)"},
    {"fr","Français (FR)","French (FR)","Francés (FR)"},
    {"fr-CA","Français (CA)","French (CA)","Francés (CA)"},
    {"de","Deutsch","German","Alemán"},
    {"it","Italiano","Italian","Italiano"},
    {"nl","Nederlands","Dutch","Neerlandés"},
    {"ru","Russo (ru)","Russian (ru)","Ruso (ru)"},
    {"ja","Japonês (ja)","Japanese (ja)","Japonés (ja)"},
    {"ko","Coreano (ko)","Korean (ko)","Coreano (ko)"},
    {"zh-Hans","Chinês Simp.","Chinese Simp.","Chino Simp."},
    {"zh-Hant","Chinês Trad.","Chinese Trad.","Chino Trad."}
};
constexpr int kGameLangCount=int(sizeof(kGameLangs)/sizeof(kGameLangs[0]));
int find_game_lang(const std::string& code){
    for(int i=0;i<kGameLangCount;++i)if(code==kGameLangs[i].code)return i;
    return 0;
}
bool remove_tree_safe(const std::filesystem::path& p,std::string& err,int depth=0){
    if(depth>32){err=nx2link::tr("Pasta muito profunda","Directory too deep","Carpeta demasiado profunda");return false;}
    std::error_code ec;
    if(!std::filesystem::exists(p,ec))return true;
    if(std::filesystem::is_directory(p,ec)){
        std::vector<std::filesystem::path> children;
        {
            std::filesystem::directory_iterator it(p,ec);
            if(ec){err=ec.message();return false;}
            for(;it!=std::filesystem::directory_iterator();it.increment(ec)){
                if(ec){err=ec.message();return false;}
                children.push_back(it->path());
            }
        }
        // Directory handle must be closed before unlinking children on Horizon OS sdmc:.
        for(const auto& ch:children){
            if(!remove_tree_safe(ch,err,depth+1))return false;
        }
    }
    std::filesystem::remove(p,ec);
    if(ec){
        std::error_code ec2;
        if(std::filesystem::exists(p,ec2)){err=ec.message();return false;}
    }
    return true;
}
}
void Menu::text(Canvas& c,int x,int y,std::string_view s,int size,u32 color){font.Draw(c,x,y,s,size,color?color:white);}
std::string Menu::fit(std::string s,int width,int size){
    if(font.Measure(s,size)<=width)return s;
    while(!s.empty()&&font.Measure(s+"…",size)>width){auto pos=s.size()-1;while(pos>0&&(static_cast<unsigned char>(s[pos])&0xc0)==0x80)--pos;s.resize(pos);}
    return s+"…";
}
void Menu::save(){auto cfg=Flow::ReadSettings(Flow::kMenuCfg);cfg["games"]=folder;Flow::WriteSettings(Flow::kMenuCfg,cfg);}
void Menu::scan(){
    games=Flow::ScanGames(folder);
    for(auto& g:games){
        if(!g.is_switch1&&g.format=="nup"&&!g.id.empty()&&Flow::ReadSettings(g.Folder()+"/game.cfg")["force_lfs"]=="1")
            g.is_switch1=true;
    }
    if(library_filter==1){
        games.erase(std::remove_if(games.begin(),games.end(),[](const Flow::Game& g){return g.path.empty();}),games.end());
    }else if(library_filter==2){
        games.erase(std::remove_if(games.begin(),games.end(),[](const Flow::Game& g){return !g.is_switch1||!sw1_extracted(g);}),games.end());
    }
    selected=std::min(selected,std::max(0,int(games.size())-1));
    icons.clear();
}
std::string Menu::game_language_code()const{
    return (game_lang>=0&&game_lang<kGameLangCount)?std::string(kGameLangs[game_lang].code):std::string{};
}
std::string Menu::sw1_console_mode_code()const{
    return sw1_console_mode==1?"docked":sw1_console_mode==2?"handheld":std::string{};
}
void Menu::start(){auto cfg=Flow::ReadSettings(Flow::kMenuCfg);automatic_updates=cfg["check_updates"]!="0";startup_check_pending=automatic_updates;lang=nx2link::parse_ui_lang(cfg["language"]);nx2link::set_ui_lang(lang);beta_updates=cfg["update_channel"]=="beta";allow_exploit_donors=cfg["allow_exploit_donors"]=="1";auto_mtp=cfg["auto_mtp"]!="0";library_filter=cfg["library_filter"]=="folder"?1:cfg["library_filter"]=="extracted"?2:0;game_lang=find_game_lang(cfg["game_language"]);sw1_console_mode=cfg["sw1_console_mode"]=="docked"?1:cfg["sw1_console_mode"]=="handheld"?2:0;if(cfg.count("games")&&Flow::IsFolder(cfg["games"]))folder=cfg["games"];scan();}
void Menu::folders(){dirs=Flow::ListFolders(picker);dirs.erase(std::remove_if(dirs.begin(),dirs.end(),[](const std::string& s){auto tail=s.size()>=4?s.substr(s.size()-4):"";std::transform(tail.begin(),tail.end(),tail.begin(),[](unsigned char c){return std::tolower(c);});return tail==".nup"||tail==".nsp"||tail==".nsz"||tail==".xci";}),dirs.end());folder_cursor=0;}
std::vector<std::string> Menu::message_lines(){
    std::vector<std::string> lines;std::istringstream input(detail);std::string paragraph;
    while(std::getline(input,paragraph)){auto wrapped=WrapLines(font,paragraph,19,720);if(wrapped.empty())lines.emplace_back();else lines.insert(lines.end(),wrapped.begin(),wrapped.end());}
    return lines;
}
void Menu::report(std::string t,std::string d,bool b,float f){title=std::move(t);detail=std::move(d);if(!working||!b)cancel=false;working=b;progress=f;message_scroll=0;screen=Screen::Message;}
void Menu::finish_job(std::string t,std::string d){report(std::move(t),std::move(d));}
Request Menu::request(Action action){
    if(action==Action::None)return {};
    const auto upd=games[selected].format!="nup"?effective_update(games[selected]):std::string{};
    const auto dlcs=games[selected].format!="nup"?game_dlcs(games[selected]):std::vector<std::string>{};
    const bool dlc_off=games[selected].format!="nup"&&dlc_is_off(games[selected]);
    const bool upd_off=games[selected].format!="nup"&&update_is_disabled(games[selected]);
    if(action==Action::LaunchSw1||action==Action::LaunchSw1Direct||action==Action::ListDonors){return {action,games[selected].path,games[selected].id,games[selected].title,{},upd,dlcs,dlc_off,upd_off};}
    try{auto cfg=game_settings(games[selected]);return {action,games[selected].path,games[selected].id,games[selected].title,{nx2link::parse_memory(cfg["memory"],true),nx2link::parse_memory(cfg["room"],false)},upd,dlcs,dlc_off,upd_off};}
    catch(const std::exception& e){report(tr("Perfil de memória inválido","Invalid memory profile","Perfil de memoria no válido"),std::string(e.what())+tr(". Abra Memória por jogo para restaurar o automático.",". Open Per-game memory to restore Automatic.",". Abre Memoria por juego para restaurar el modo automático."));return {};}
}
void Menu::load_update_entries(){
    upd_entries.clear();
    upd_entries.push_back(std::string("[OFF] ")+tr("Desativar update (usar apenas jogo base)","Disable update (base game only)","Desactivar actualización (solo juego base)"));
    std::vector<std::string> files;
    auto subs=Flow::ListFolders(upd_picker,&files);
    for(const auto& d:subs){
        const auto ck=nx2link::detect_container_kind(d);
        if(ck==nx2link::ContainerKind::Nsp||ck==nx2link::ContainerKind::Nsz)upd_entries.push_back("[UPD] "+d);
        else if(ck==nx2link::ContainerKind::Unknown)upd_entries.push_back("[DIR] "+d);
    }
    for(const auto& f:files){
        const auto ck=nx2link::detect_container_kind(f);
        if(ck==nx2link::ContainerKind::Nsp||ck==nx2link::ContainerKind::Nsz)upd_entries.push_back("[UPD] "+f);
    }
    upd_cursor=0;
}
void Menu::open_update_picker(){
    upd_picker=Flow::IsFolder(folder)?folder:"/";
    load_update_entries();
    screen=Screen::UpdatePicker;
}
void Menu::open_memory(){
    if(games[selected].id.empty()){report(tr("Título não identificado","Unidentified title","Título no identificado"),tr("Verifique o NUP antes de configurar o perfil.","Inspect the NUP before configuring its profile.","Comprueba el NUP antes de configurar su perfil."));return;}
    try{auto cfg=game_settings(games[selected]);
        try{memory={nx2link::parse_memory(cfg["memory"],true),nx2link::parse_memory(cfg["room"],false)};}catch(...){memory={};}
        memory_cursor=0;screen=Screen::Memory;
    }catch(const std::exception& e){report(tr("Não foi possível abrir o perfil","Could not open profile","No se pudo abrir el perfil"),e.what());}
}
void Menu::offer_update(const std::string& version,uint64_t size){working=false;update_check_failed=false;update_version=version;update_size=size;screen=Screen::Update;}
void Menu::offer_restart(){working=false;screen=Screen::Restart;}
void Menu::open_mtp(const MtpView& view){working=false;cancel=false;mtp_stopping=false;mtp_view=view;screen=Screen::Mtp;}
void Menu::update_mtp(const MtpView& view){mtp_view=view;}
void Menu::close_mtp(){mtp_stopping=false;screen=Screen::Library;scan();}
void Menu::load_game_mods(const Flow::Game& g){
    mod_entries.clear();
    if(g.id.empty())return;
    std::error_code ec;
    const auto mp=std::filesystem::u8path(Flow::OnCard(g.Folder()+"/mods"));
    if(!std::filesystem::is_directory(mp,ec)||ec)return;
    auto dir_has_file=[](const std::filesystem::path& p){
        std::error_code fec;
        if(!std::filesystem::is_directory(p,fec)||fec)return false;
        for(auto it=std::filesystem::recursive_directory_iterator(p,std::filesystem::directory_options::skip_permission_denied,fec);
            !fec&&it!=std::filesystem::recursive_directory_iterator();it.increment(fec)){
            if(it->is_regular_file(fec)&&!fec)return true;
        }
        return false;
    };
    std::vector<std::string> names;
    bool has_root=false;
    for(auto it=std::filesystem::directory_iterator(mp,ec);!ec&&it!=std::filesystem::directory_iterator();it.increment(ec)){
        std::error_code tec;
        const std::string nm=it->path().filename().u8string();
        if(nm.empty()||nm[0]=='.')continue;
        if(it->is_directory(tec)&&!tec){
            if(nm=="romfs"||nm=="exefs"){
                if(dir_has_file(it->path()))has_root=true;
            }else if(dir_has_file(it->path())){
                names.push_back(nm);
            }
        }else if(it->is_regular_file(tec)&&!tec){
            has_root=true;
        }
    }
    std::sort(names.begin(),names.end());
    if(has_root)names.push_back(".");
    if(names.empty())return;
    auto gcfg=game_settings(g);
    const auto it_en=gcfg.find("mods_enabled");
    if(it_en!=gcfg.end()){
        const std::string& v=it_en->second;
        for(const auto& nm:names){
            bool on=false;
            if(v!="NONE"){
                std::size_t pos=0;
                while(pos<=v.size()){
                    const std::size_t bar=v.find('|',pos);
                    const std::string tok=v.substr(pos,bar==std::string::npos?std::string::npos:bar-pos);
                    if(tok==nm){on=true;break;}
                    if(bar==std::string::npos)break;
                    pos=bar+1;
                }
            }
            mod_entries.push_back({nm,on});
        }
    }else{
        const bool def_on=(gcfg["mods"]!="0");
        for(const auto& nm:names)mod_entries.push_back({nm,def_on});
    }
}
void Menu::save_game_mods(const Flow::Game& g){
    if(g.id.empty())return;
    std::string val;
    for(const auto& m:mod_entries){
        if(!m.enabled)continue;
        if(!val.empty())val+='|';
        val+=m.name;
    }
    if(val.empty())val="NONE";
    auto cfg=game_settings(g);
    cfg["mods_enabled"]=val;
    cfg.erase("mods");
    Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
}
void Menu::show_mods_help(const Flow::Game& g){
    const std::string base_rel=g.Folder()+"/mods";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(Flow::OnCard(base_rel)),ec);
    std::string msg=tr("Pasta de mods pronta!\n\nJogo: ","Mods folder ready!\n\nGame: ","¡Carpeta de mods lista!\n\nJuego: ");
    msg+=g.title+" ("+g.id+")\n";
    msg+=tr("Pasta: SD:","Folder: SD:","Carpeta: SD:")+base_rel+"/\n\n";
    msg+=lang==nx2link::UiLang::En
        ?("How to add mods (works the same for Switch 1 & Switch 2):\n"
          "1. Copy each mod's own folder (with romfs/ and/or exefs/*.ips) directly into:\n"
          "   SD:"+base_rel+"/\n"
          "   Example: SD:"+base_rel+"/GerudoJoueuse/romfs/...\n"
          "2. Reopen Y -> Game options -> Mods to see every mod in a checklist.\n"
          "3. Press A to enable or disable each mod individually without deleting files.")
        :lang==nx2link::UiLang::Es
        ?("Cómo añadir mods (funciona igual en Switch 1 y Switch 2):\n"
          "1. Copia la carpeta de cada mod (con romfs/ y/o exefs/*.ips) directamente dentro de:\n"
          "   SD:"+base_rel+"/\n"
          "   Ejemplo: SD:"+base_rel+"/MiMod/romfs/...\n"
          "2. Vuelve a Y -> Opciones del juego -> Mods para ver todos los mods en lista.\n"
          "3. Pulsa A para activar o desactivar cada mod individualmente sin borrar archivos.")
        :("Como adicionar mods (funciona igual no Switch 1 e Switch 2):\n"
          "1. Copie a pasta mãe de cada mod (com romfs/ e/ou exefs/*.ips) diretamente para dentro de:\n"
          "   SD:"+base_rel+"/\n"
          "   Exemplo: SD:"+base_rel+"/GerudoJoueuse/romfs/...\n"
          "2. Volte em Y -> Opções do jogo -> Mods para ver todos os mods em lista.\n"
          "3. Aperte A para ativar ou desativar cada mod individualmente sem apagar os arquivos.");
    report(tr("Mods do jogo","Game mods","Mods del juego"),msg);
}
void Menu::open_donors(std::vector<DonorEntry> list){
    working=false;donors=std::move(list);donor_cursor=0;selected_donor=0;donor_reqs.clear();
    if(!games.empty()&&!games[selected].id.empty()){
        auto cfg=game_settings(games[selected]);
        if(cfg["donor_mode"]=="chosen"&&!cfg["donor_id"].empty()){
            selected_donor=std::strtoull(cfg["donor_id"].c_str(),nullptr,16);
            for(size_t i=0;i<donors.size();++i)if(donors[i].id==selected_donor){donor_cursor=int(i)+1;break;}
        }
        nx2link::Sw1ExtractInfo ex;
        if(nx2link::read_extracted_sw1_info(std::filesystem::u8path(Flow::OnCard(games[selected].Folder()+"/game")),ex)){
            donor_reqs=nx2link::format_sw1_donor_reqs(ex,lang);
        }else{
            donor_reqs=tr("Extraia o jogo uma vez para ver os requisitos de doador (SysRes / serviços).",
                          "Extract the game once to inspect donor requirements (SysRes / services).",
                          "Extrae el juego una vez para ver los requisitos de donante (SysRes / servicios).");
        }
    }
    screen=Screen::Donor;
}
bool Menu::begin_startup_check(Action requested,bool operation_active){
    if(!automatic_updates||requested==Action::CheckUpdate)startup_check_pending=false;
    if(!startup_check_pending||operation_active||!in_library()||requested!=Action::None)return false;
    startup_check_pending=false;return true;
}
void Menu::finish_auto_check(bool failed,bool canceled){working=false;cancel=false;screen=Screen::Library;update_check_failed=failed&&!canceled;}
Request Menu::update(Keys k){
    if(working){if(k.b)cancel=true;return {};}
    if(screen==Screen::Mtp){
        if(k.b&&!mtp_stopping){
            mtp_stopping=true;
            return {Action::StopMtp,{}};
        }
        return {};
    }
    if(screen==Screen::Settings){
        if(k.b){screen=Screen::Library;return {};}
        if(k.up)settings_cursor=(settings_cursor+7)%8;
        if(k.down)settings_cursor=(settings_cursor+1)%8;
        if(k.a||k.left||k.right){
            auto cfg=Flow::ReadSettings(Flow::kMenuCfg);
            if(settings_cursor==0){
                cfg["check_updates"]=automatic_updates?"0":"1";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))automatic_updates=!automatic_updates;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==1){
                const int next=(static_cast<int>(lang)+(k.left?2:1))%3;
                const auto next_lang=static_cast<nx2link::UiLang>(next);
                cfg["language"]=nx2link::ui_lang_code(next_lang);
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg)){lang=next_lang;nx2link::set_ui_lang(lang);}
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==2){
                cfg["update_channel"]=beta_updates?"stable":"beta";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))beta_updates=!beta_updates;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==3){
                const int next=(library_filter+(k.left?2:1))%3;
                cfg["library_filter"]=next==1?"folder":next==2?"extracted":"all";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg)){library_filter=next;scan();}
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==4){
                const int next=(game_lang+(k.left?kGameLangCount-1:1))%kGameLangCount;
                cfg["game_language"]=kGameLangs[next].code;
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))game_lang=next;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==5){
                const int next=(sw1_console_mode+(k.left?2:1))%3;
                cfg["sw1_console_mode"]=next==1?"docked":next==2?"handheld":"";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))sw1_console_mode=next;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==6){
                const bool next=!allow_exploit_donors;
                cfg["allow_exploit_donors"]=next?"1":"0";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg)){
                    allow_exploit_donors=next;
                    if(next){
                        report(tr("Atenção — risco ao desbloqueio","Warning — exploit risk","Aviso — riesgo para el exploit"),
                               tr("Jogos de exploit (Civilization VII, SmileBASIC 4 e Seedsow Lullaby) agora aparecem na escolha MANUAL de doador (Y → Doador) com a marca [EXPLOIT!].\n\nEles NUNCA são escolhidos no modo automático.\n\nUse APENAS um título que você NÃO usa para ativar o desbloqueio — usar o jogo do seu exploit como doador pode afetar ou sobrescrever o save do desbloqueio!",
                                  "Exploit titles (Civilization VII, SmileBASIC 4, and Seedsow Lullaby) now appear in MANUAL donor selection (Y → Donor) marked [EXPLOIT!].\n\nThey are NEVER chosen in automatic mode.\n\nOnly pick a title you do NOT use to trigger your exploit — using your active exploit title as a donor may affect or overwrite its exploit save!",
                                  "Los títulos de exploit (Civilization VII, SmileBASIC 4 y Seedsow Lullaby) ahora aparecen en la selección MANUAL de donante (Y → Donante) con la marca [EXPLOIT!].\n\nNUNCA se eligen en modo automático.\n\nElige SOLO un título que NO uses para activar tu exploit; usar el juego de tu exploit como donante puede afectar o sobrescribir su partida guardada."));
                    }
                }else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else{
                const bool next=!auto_mtp;
                cfg["auto_mtp"]=next?"1":"0";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))auto_mtp=next;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }
        }
        return {};
    }
    if(screen==Screen::Message){
        if(k.a||k.b)screen=Screen::Library;
        if(k.up&&message_scroll>0)--message_scroll;
        auto count=message_lines().size();if(k.down&&message_scroll+9<count)++message_scroll;
        return {};
    }
    if(screen==Screen::Update){if(k.b)screen=Screen::Library;if(k.a)return {Action::InstallUpdate,{},{}};return {};}
    if(screen==Screen::Restart){if(k.a)return {Action::Restart,{},{}};if(k.b||k.plus)return {Action::Exit,{},{}};return {};}
    if(screen==Screen::UpdatePicker){
        if(k.up&&upd_cursor>0)--upd_cursor;
        if(k.down&&upd_cursor+1<int(upd_entries.size()))++upd_cursor;
        if(k.x){
            try{
                auto cfg=game_settings(games[selected]);cfg["update_path"]="";cfg["dlc_paths"]="";
                Flow::WriteSettings(games[selected].Folder()+"/game.cfg",cfg);
                report(tr("Update restaurado","Update reset","Actualización restaurada"),tr("Seleção manual de update e DLC removida (voltou para detecção automática). DLC já extraído continua no cartão até re-extrair.","Manual update and DLC selection cleared (back to automatic detection). DLC already extracted stays on the card until re-extracted.","Selección manual de actualización y DLC borrada (vuelve a detección automática). El DLC ya extraído sigue en la tarjeta hasta reextraer."));
            }catch(const std::exception& e){report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),e.what());}
            return {};
        }
        if(k.b){if(upd_picker=="/"||upd_picker==folder)screen=Screen::Options;else{upd_picker=parent(upd_picker);load_update_entries();}return {};}
        if(k.a&&!upd_entries.empty()){
            const std::string& item=upd_entries[upd_cursor];
            if(item.rfind("[OFF] ",0)==0){
                try{
                    auto cfg=game_settings(games[selected]);cfg["update_path"]="off";
                    if(!Flow::WriteSettings(games[selected].Folder()+"/game.cfg",cfg))throw std::runtime_error(tr("Não foi possível gravar game.cfg","Could not write game.cfg","No se pudo escribir game.cfg"));
                    report(tr("Update desativado","Update disabled","Actualización desactivada"),tr("Este jogo será extraído sem update (apenas jogo base). Use X aqui para voltar ao automático.","This game will extract without updates (base game only). Press X here to restore automatic.","Este juego se extraerá sin actualizaciones (solo juego base). Pulsa X aquí para volver a automático."));
                }catch(const std::exception& e){report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),e.what());}
                return {};
            }
            const bool is_dir=item.rfind("[DIR] ",0)==0;
            const std::string name=item.substr(6);
            const std::string full=(upd_picker=="/"?"":upd_picker)+"/"+name;
            if(is_dir){upd_picker=full;load_update_entries();}
            else{
                try{
                    auto cfg=game_settings(games[selected]);
                    const int role=package_role(full,games[selected].id);
                    if(role==3){report(tr("DLC de outro jogo","Another game's DLC","DLC de otro juego"),name+tr("\nEste DLC não é deste jogo.","\nThis DLC belongs to another game.","\nEste DLC pertenece a otro juego."));return {};}
                    if(role==2){
                        auto list=picked_dlcs(games[selected]);
                        if(std::find(list.begin(),list.end(),full)==list.end())list.push_back(full);
                        std::string joined;for(const auto& one:list)joined+=(joined.empty()?"":"|")+one;
                        cfg["dlc_paths"]=joined;
                        if(cfg["update_path"]==full)cfg["update_path"]="";
                    }else cfg["update_path"]=full;
                    if(!Flow::WriteSettings(games[selected].Folder()+"/game.cfg",cfg))throw std::runtime_error(tr("Não foi possível gravar game.cfg","Could not write game.cfg","No se pudo escribir game.cfg"));
                    if(role==2)report(tr("DLC adicionado","DLC added","DLC añadido"),name+tr("\nÉ extraído para o cartão (pasta aoc do jogo) ao iniciar ou em Y → Re-extrair; nada é instalado no console.","\nIt is extracted to the card (the game's aoc folder) when you launch or with Y → Re-extract; nothing is installed on the console.","\nSe extrae a la tarjeta (carpeta aoc del juego) al iniciar o con Y → Reextraer; no se instala nada en la consola."));
                    else report(tr("Update selecionado","Update selected","Actualización seleccionada"),name+tr("\nUse Y → Aplicar update / Re-extrair para instalar.","\nUse Y → Apply update / Re-extract to install.","\nUsa Y → Aplicar actualización / Reextraer para instalar."));
                }catch(const std::exception& e){report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),e.what());}
            }
        }
        return {};
    }
    if(screen==Screen::DeleteConfirm){
        if(k.b){screen=Screen::Options;return {};}
        const auto& g=games[selected];
        const bool has_orig=!g.path.empty(),has_prep=g.is_switch1&&sw1_extracted(g);
        std::vector<int> modes;
        if(has_orig&&has_prep)modes.push_back(0); // delete original only
        if(has_prep)modes.push_back(1);           // delete extracted game/ only
        if(has_orig)modes.push_back(2);           // delete original (+ extracted if any)
        if(modes.empty()){screen=Screen::Options;return {};}
        if(delete_cursor>=int(modes.size()))delete_cursor=int(modes.size())-1;
        if(k.up&&delete_cursor>0)--delete_cursor;
        if(k.down&&delete_cursor+1<int(modes.size()))++delete_cursor;
        if(k.a){
            try{
                const int mode=modes[delete_cursor];
                std::string derr;
                if(mode==0||mode==2){
                    if(!remove_tree_safe(std::filesystem::u8path(Flow::OnCard(g.path)),derr))throw std::runtime_error(derr);
                }
                if(mode==1||(mode==2&&has_prep)){
                    if(!remove_tree_safe(std::filesystem::u8path(Flow::OnCard(g.Folder()+"/game")),derr))throw std::runtime_error(derr);
                }
                scan();
                if(mode==0)report(tr("Arquivo original excluído","Original file deleted","Archivo original eliminado"),
                                  tr("Espaço liberado no cartão SD. A preparação extraída e os saves foram preservados.",
                                     "SD card space freed. The extracted game and saves were preserved.",
                                     "Espacio liberado en la tarjeta SD. El juego extraído y las partidas guardadas se conservaron."));
                else if(mode==1)report(tr("Preparação excluída","Preparation deleted","Preparación eliminada"),
                                       has_orig?tr("Dados extraídos removidos. O arquivo original e os saves foram preservados.",
                                                   "Extracted data removed. The original file and saves were preserved.",
                                                   "Datos extraídos eliminados. El archivo original y las partidas guardadas se conservaron.")
                                               :tr("Jogo removido da biblioteca. Os saves em lfs-save foram preservados.",
                                                   "Game removed from library. Saves in lfs-save were preserved.",
                                                   "Juego eliminado de la biblioteca. Las partidas en lfs-save se conservaron."));
                else report(tr("Arquivos excluídos","Files deleted","Archivos eliminados"),
                            tr("Jogo removido da biblioteca para liberar espaço no SD. Os saves foram preservados.",
                               "Game removed from library to free SD space. Saves were preserved.",
                               "Juego eliminado de la biblioteca para liberar espacio en la SD. Las partidas se conservaron."));
            }catch(const std::exception& e){report(tr("Não foi possível excluir","Could not delete","No se pudo eliminar"),e.what());}
        }
        return {};
    }
    if(screen==Screen::Donor){
        if(k.b){screen=Screen::Options;return {};}
        const int total=int(donors.size())+1; // 0 = Automatic, 1..N = installed Switch 1 titles
        if(k.up&&donor_cursor>0)--donor_cursor;
        if(k.down&&donor_cursor+1<total)++donor_cursor;
        if(k.a){
            try{
                auto cfg=game_settings(games[selected]);
                if(donor_cursor==0){cfg["donor_mode"]="auto";cfg["donor_id"]="";}
                else{
                    char hex[20];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(donors[donor_cursor-1].id));
                    cfg["donor_mode"]="chosen";cfg["donor_id"]=hex;
                }
                const auto path=games[selected].Folder()+"/game.cfg";
                if(!Flow::WriteSettings(path,cfg))throw std::runtime_error(tr("Não foi possível gravar game.cfg","Could not write game.cfg","No se pudo escribir game.cfg"));
                report(tr("Doador salvo","Donor saved","Donante guardado"),donor_cursor==0?tr("Modo automático restaurado para este jogo.","Automatic donor restored for this game.","Modo automático restaurado para este juego."):(std::string(tr("Doador definido: ","Donor set: ","Donante seleccionado: "))+donors[donor_cursor-1].name));
            }catch(const std::exception& e){report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),e.what());}
        }
        return {};
    }
    if(screen==Screen::Memory){
        if(k.b){screen=Screen::Options;return {};}
        if(k.up||k.down)memory_cursor=1-memory_cursor;
        if(k.left||k.right){auto& v=memory_cursor==0?memory.game_mb:memory.loader_mb;v=nx2link::step_memory(v,k.right?1:-1,memory_cursor==0);}
        if(k.x)memory={};
        if(k.a){try{save_memory(games[selected],memory);report(tr("Perfil salvo","Profile saved","Perfil guardado"),tr("As reservas serão usadas ao abrir este jogo. O cache existente será mantido.","These reservations will be used when launching this game. Existing cache is preserved.","Estas reservas se usarán al abrir este juego. Se conservará la caché existente."));}catch(const std::exception& e){report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),std::string(e.what())+tr(". O perfil anterior foi preservado.",". The previous profile was preserved.",". Se conservó el perfil anterior."));}}
        return {};
    }
    if(screen==Screen::Picker){
        if(k.up&&folder_cursor>0)--folder_cursor;
        if(k.down&&folder_cursor+1<int(dirs.size()))++folder_cursor;
        if(k.a&&!dirs.empty()){picker+=(picker=="/"?"":"/")+dirs[folder_cursor];folders();}
        if(k.b){if(picker=="/")screen=Screen::Library;else{picker=parent(picker);folders();}}
        if(k.y){folder=picker;save();scan();screen=Screen::Library;}
        return {};
    }
    if(screen==Screen::Mods){
        if(k.b){screen=Screen::Options;return {};}
        if(k.up&&mods_cursor>0)--mods_cursor;
        if(k.down&&mods_cursor+1<int(mod_entries.size()))++mods_cursor;
        if(k.a&&!mod_entries.empty()&&!games.empty()){
            mod_entries[mods_cursor].enabled=!mod_entries[mods_cursor].enabled;
            save_game_mods(games[selected]);
            return {};
        }
        if(k.x&&!games.empty()){show_mods_help(games[selected]);return {};}
        return {};
    }
    if(screen==Screen::Options){
        if(k.b){screen=Screen::Library;return {};}
        const int max_row=(!games.empty()&&games[selected].is_switch1)?10:8;
        if(k.up&&cursor>0)--cursor;
        if(k.down&&cursor<max_row)++cursor;
        if((k.left||k.right)&&!games.empty()&&games[selected].is_switch1&&cursor==10){
            auto& g=games[selected];
            if(!g.id.empty()){
                opt_sw1_console_mode=(opt_sw1_console_mode+(k.left?3:1))%4;
                auto cfg=game_settings(g);
                if(opt_sw1_console_mode==1)cfg["mode"]="docked";
                else if(opt_sw1_console_mode==2)cfg["mode"]="handheld";
                else if(opt_sw1_console_mode==3)cfg["mode"]="system";
                else cfg.erase("mode");
                Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
            }
            return {};
        }
        if(k.a){
            auto& g=games[selected];
            auto handle_mods=[&]()->Request{
                if(g.id.empty()){
                    report(tr("Mods","Mods","Mods"),tr("Abra ou prepare este jogo uma vez para identificar o Title ID e criar a pasta de mods.","Open or prepare this game once to identify its Title ID and create the mods folder.","Abre o prepara este juego una vez para identificar su Title ID y crear la carpeta de mods."));
                    return {};
                }
                load_game_mods(g);
                if(mod_entries.empty()){
                    show_mods_help(g);
                    return {};
                }
                mods_cursor=0;
                screen=Screen::Mods;
                return {};
            };
            if(g.is_switch1){
                if(cursor==0){screen=Screen::Library;return request(Action::ListDonors);}
                if(cursor==1){screen=Screen::Library;return request(Action::Prepare);}
                if(cursor==2){
                    if(g.format!="nup"){open_update_picker();return {};}
                    if(g.id.size()>=2&&!(g.id[0]=='0'&&g.id[1]=='1')){
                        auto cfg=game_settings(g);
                        cfg.erase("force_lfs");
                        Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                        g.is_switch1=false;
                        opt_debug_log=!g.id.empty()&&Flow::Exists(g.Folder()+"/debug");
                        cursor=0;
                    }
                    return {};
                }
                if(cursor==3){
                    if(!g.path.empty()||sw1_extracted(g)){delete_cursor=0;screen=Screen::DeleteConfirm;return {};}
                    return {};
                }
                if(cursor==4){screen=Screen::Library;return request(Action::Logs);}
                if(cursor==5&&!g.id.empty()){
                    auto cfg=game_settings(g);
                    if(opt_standin&&opt_sd_saves){opt_standin=true;opt_sd_saves=false;}
                    else if(opt_standin&&!opt_sd_saves){opt_standin=false;opt_sd_saves=false;}
                    else{opt_standin=true;opt_sd_saves=true;}
                    cfg["standin"]=opt_standin?"1":"0";
                    cfg["sd_saves"]=opt_sd_saves?"1":"0";
                    Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                    return {};
                }
                if(cursor==6&&!g.id.empty()){
                    static constexpr unsigned kGpuSteps[]={0,32,64,96,128,192,256,384,512};
                    unsigned next=0;
                    for(std::size_t idx=0;idx<sizeof(kGpuSteps)/sizeof(kGpuSteps[0]);++idx){
                        if(kGpuSteps[idx]==opt_gpu_mb){next=kGpuSteps[(idx+1)%(sizeof(kGpuSteps)/sizeof(kGpuSteps[0]))];break;}
                    }
                    opt_gpu_mb=next;
                    auto cfg=game_settings(g);
                    if(opt_gpu_mb)cfg["gpu_mb"]=std::to_string(opt_gpu_mb);
                    else cfg.erase("gpu_mb");
                    Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                    return {};
                }
                if(cursor==7)return handle_mods();
                if(cursor==8&&!g.id.empty()&&g.format!="nup"){
                    auto cfg=game_settings(g);
                    if(cfg["dlc"]=="0")cfg.erase("dlc");else cfg["dlc"]="0";
                    Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                    return {};
                }
                if(cursor==9){
                    if(!sw1_direct_eligible(g)){
                        report(tr("Switch 1 Direct (experimental)","Switch 1 Direct (experimental)","Switch 1 Direct (experimental)"),
                               g.format=="nsz"
                                   ?tr("Arquivos .nsz precisam ser extraídos e executados via LayeredFS. Converta para .nsp ou use LayeredFS.",
                                       ".nsz archives require LayeredFS extraction. Use an .nsp/.xci file or stay on LayeredFS.",
                                       "Los archivos .nsz requieren extracción para LayeredFS. Convierte a .nsp o usa LayeredFS.")
                                   :tr("Switch 1 Direct está disponível para jogos Switch 1 (01...) em .nsp, .xci ou pasta extraída.",
                                       "Switch 1 Direct is available for Switch 1 (01...) titles in .nsp, .xci, or extracted folders.",
                                       "Switch 1 Direct está disponible para títulos Switch 1 (01...) en .nsp, .xci o carpeta extraída."));
                        return {};
                    }
                    auto cfg=game_settings(g);
                    opt_sw1_direct=!opt_sw1_direct;
                    if(opt_sw1_direct)cfg["sw1_mode"]="direct";
                    else cfg.erase("sw1_mode");
                    Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                    if(opt_sw1_direct){
                        report(tr("Modo alterado para Switch 1 Direct","Switched to Switch 1 Direct","Modo cambiado a Switch 1 Direct"),
                               lang==nx2link::UiLang::En
                               ?("Experimental: runs 64-bit Switch 1 .nsp/.xci games directly without LayeredFS extraction or a donor title.\n\n"
                                 "- First setup needs Switch 1 compatibility modules (compat0..2). Hold R while launching an installed original Switch 1 game, open N Launcher and launch the game once.\n"
                                 "- Direct saves are stored in SD:/switch/n-launcher/"+g.id+"/save/, separate from LayeredFS (lfs-save/).\n"
                                 "- 32-bit games and .nsz updates require LayeredFS. Switch back anytime in Y -> Options -> Mode.")
                               :lang==nx2link::UiLang::Es
                               ?("Experimental: ejecuta juegos Switch 1 de 64 bits (.nsp/.xci) directamente sin extraer para LayeredFS ni usar título donante.\n\n"
                                 "- La primera vez necesita los módulos de compatibilidad de Switch 1 (compat0..2): mantén R al abrir un juego original de Switch 1 instalado, entra en N Launcher y lanza el juego una vez.\n"
                                 "- Las partidas de modo Direct se guardan en SD:/switch/n-launcher/"+g.id+"/save/, separadas de LayeredFS (lfs-save/).\n"
                                 "- Los juegos de 32 bits y updates .nsz requieren LayeredFS. Puedes volver cuando quieras en Y -> Opciones -> Modo.")
                               :("Experimental: executa jogos Switch 1 64-bit (.nsp/.xci) diretamente sem extrair para LayeredFS nem usar doador.\n\n"
                                 "- Na primeira vez, são necessários os módulos compat0..2 do Switch 1: segure R ao abrir um jogo original de Switch 1 instalado, entre no N Launcher e abra o jogo uma vez.\n"
                                 "- Os saves do modo Direct ficam em SD:/switch/n-launcher/"+g.id+"/save/, separados do LayeredFS (lfs-save/).\n"
                                 "- Jogos 32-bit e updates .nsz exigem LayeredFS. Você pode voltar quando quiser em Y -> Opções -> Modo."));
                    }
                    return {};
                }
                if(cursor==10){
                    if(!g.id.empty()){
                        opt_sw1_console_mode=(opt_sw1_console_mode+1)%4;
                        auto cfg=game_settings(g);
                        if(opt_sw1_console_mode==1)cfg["mode"]="docked";
                        else if(opt_sw1_console_mode==2)cfg["mode"]="handheld";
                        else if(opt_sw1_console_mode==3)cfg["mode"]="system";
                        else cfg.erase("mode");
                        Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                    }
                    return {};
                }
                if(cursor==8)return {};
                screen=Screen::Library;return {};
            }
            if(cursor==0){open_memory();return {};}
            if(cursor==5){
                if(!g.path.empty()){delete_cursor=0;screen=Screen::DeleteConfirm;return {};}
                return {};
            }
            if(cursor==6)return handle_mods();
            if(cursor==7){
                if(!g.id.empty()&&g.format=="nup"){
                    auto cfg=game_settings(g);
                    cfg["force_lfs"]="1";
                    Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
                    g.is_switch1=true;
                    opt_standin=(cfg["standin"]!="0");
                    opt_sd_saves=opt_standin&&(cfg["sd_saves"]!="0");
                    const unsigned long gm=cfg["gpu_mb"].empty()?0ul:std::strtoul(cfg["gpu_mb"].c_str(),nullptr,10);
                    opt_gpu_mb=(gm>=32&&gm<=512)?static_cast<unsigned>(gm):0u;
                    cursor=0;
                    report(tr("Modo alterado para LayeredFS","Switched to LayeredFS mode","Modo cambiado a LayeredFS"),
                           lang==nx2link::UiLang::En
                           ?("When to use: for .nup titles (e.g. Switch 2 Editions) that crash in the direct loader because they use Switch 1 graphics (nvdrv).\n\n"
                             "What happens on launch:\n"
                             "- N Launcher extracts exefs/ and romfs.bin to SD:/switch/n-launcher/"+g.id+"/game/ (requires extra free SD space equal to the game's size).\n"
                             "- The game launches via LayeredFS over a Switch 1 donor title (configurable in Y -> Options -> Donor).\n"
                             "- You can switch back anytime in Y -> Options -> Mode, and reclaim SD space via Delete files / preparation.")
                           :lang==nx2link::UiLang::Es
                           ?("Cuándo usarlo: para títulos .nup (ej.: Switch 2 Editions) que se cierran en el cargador directo porque usan gráficos de Switch 1 (nvdrv).\n\n"
                             "Qué ocurre al iniciar:\n"
                             "- N Launcher extrae exefs/ y romfs.bin a SD:/switch/n-launcher/"+g.id+"/game/ (requiere espacio libre extra en la SD igual al tamaño del juego).\n"
                             "- El juego se inicia mediante LayeredFS sobre un título donante de Switch 1 (configurable en Y -> Opciones -> Donante).\n"
                             "- Puedes volver al cargador directo cuando quieras en Y -> Opciones -> Modo y recuperar espacio en Eliminar archivos / preparación.")
                           :("Quando usar: para jogos .nup (ex.: Switch 2 Editions) que fecham no loader direto por usarem gráficos de Switch 1 (nvdrv).\n\n"
                             "O que acontece ao iniciar:\n"
                             "- O N Launcher extrai exefs/ e romfs.bin para SD:/switch/n-launcher/"+g.id+"/game/ (usa espaço extra no cartão SD equivalente ao tamanho do jogo).\n"
                             "- O jogo abre via LayeredFS sobre um doador de Switch 1 (ajustável em Y -> Opções -> Doador).\n"
                             "- Você pode voltar para o Loader direto quando quiser em Y -> Opções -> Modo, e liberar espaço em Excluir arquivos / preparação."));
                }
                return {};
            }
            if(cursor==8){
                if(g.id.empty()){
                    report(tr("Log detalhado (debug)","Detailed debug log","Registro detallado (debug)"),tr("Abra ou prepare este jogo uma vez para identificar o Title ID primeiro.","Open or prepare this game once to identify its Title ID first.","Abre o prepara este juego una vez para identificar su Title ID primero."));
                    return {};
                }
                const auto dp=std::filesystem::u8path(Flow::OnCard(g.Folder()+"/debug"));
                std::error_code dec;
                if(opt_debug_log){
                    std::filesystem::remove(dp,dec);
                    opt_debug_log=std::filesystem::exists(dp,dec);
                }else{
                    std::filesystem::create_directories(dp.parent_path(),dec);
                    {std::ofstream out(dp,std::ios::binary);}
                    opt_debug_log=std::filesystem::exists(dp,dec);
                }
                return {};
            }
            screen=Screen::Library;return request(cursor==1?Action::Prepare:cursor==2?Action::Inspect:cursor==3?Action::Probe:cursor==4?Action::Logs:Action::None);
        }
        return {};
    }
    if(k.plus)return {Action::Exit,{}};
    if(k.r){update_check_failed=false;return {Action::CheckUpdate,{},{}};}
    if(k.l){settings_cursor=0;screen=Screen::Settings;return {};}
    if(k.zl)return {Action::StartMtp,{}};
    if(k.zr){
        library_filter=(library_filter+1)%3;
        auto cfg=Flow::ReadSettings(Flow::kMenuCfg);
        cfg["library_filter"]=library_filter==1?"folder":library_filter==2?"extracted":"all";
        Flow::WriteSettings(Flow::kMenuCfg,cfg);
        scan();return {};
    }
    if(k.minus){picker=Flow::IsFolder(folder)?folder:"/";folders();screen=Screen::Picker;return {};}
    if(k.x){scan();return {};}
    if(games.empty())return {};
    if(k.right&&selected+1<int(games.size()))++selected;
    if(k.left&&selected>0)--selected;
    if(k.down)selected=std::min(selected+3,int(games.size())-1);
    if(k.up)selected=std::max(0,selected-3);
    if(k.y){
        screen=Screen::Options;cursor=0;
        const auto& g=games[selected];
        load_game_mods(g);
        if(!g.id.empty()&&g.is_switch1){
            auto gcfg=game_settings(g);
            opt_standin=(gcfg["standin"]!="0");
            opt_sd_saves=opt_standin&&(gcfg["sd_saves"]!="0");
            const unsigned long gm=gcfg["gpu_mb"].empty()?0ul:std::strtoul(gcfg["gpu_mb"].c_str(),nullptr,10);
            opt_gpu_mb=(gm>=32&&gm<=512)?static_cast<unsigned>(gm):0u;
            opt_sw1_direct=sw1_direct_eligible(g)&&gcfg["sw1_mode"]=="direct";
            const std::string& cm=gcfg["mode"];
            opt_sw1_console_mode=cm=="docked"?1:cm=="handheld"?2:(cm=="system"||cm=="auto")?3:0;
        }else{opt_standin=true;opt_sd_saves=true;opt_gpu_mb=0;opt_sw1_direct=false;opt_sw1_console_mode=0;}
        opt_debug_log=!g.id.empty()&&Flow::Exists(g.Folder()+"/debug");
    }
    if(k.a){
        const auto& g=games[selected];
        if(!g.error.empty()){report(tr("Não foi possível abrir","Could not open","No se pudo abrir"),g.error);return {};}
        if(!g.id.empty()){
            auto gcfg=game_settings(g);
            if(gcfg.find("mods_enabled")==gcfg.end()){
                load_game_mods(g);
                if(!mod_entries.empty())save_game_mods(g);
            }
        }
        if(g.is_switch1)return request(sw1_direct_enabled(g)?Action::LaunchSw1Direct:Action::LaunchSw1);
        return request(Action::Launch);
    }
    return {};
}
void Menu::draw(Canvas& c){
    ++frames;
    c.Clear(bg);
    c.FillRect(0,0,86,720,MakeColor(16,23,32));
    c.FillRoundRect(19,27,48,48,14,accent);text(c,32,61,"N",32,bg);
    c.FillRoundRect(20,132,47,47,12,MakeColor(36,72,69));
    for(int dx:{0,12})for(int dy:{0,12})c.FillRoundRect(32+dx,144+dy,9,9,2,accent);
    text(c,28,687,"SD",16,muted);
    text(c,116,53,"N Launcher",29);text(c,116,80,tr("Sua biblioteca, direto no console.","Your library, right on the console.","Tu biblioteca, directo en la consola."),16,muted);
    c.FillRoundRect(1040,31,202,34,17,panel);text(c,1058,54,"SWITCH 2  /  " NX2LINK_VERSION,14,accent);
    c.FillRect(115,101,1128,1,line);
    const char* filter_label=library_filter==1?tr("Pasta atual","Current folder","Carpeta actual"):library_filter==2?tr("Extraídos","Extracted","Extraídos"):tr("Todos","All","Todos");
    text(c,116,139,tr("BIBLIOTECA","LIBRARY","BIBLIOTECA"),13,accent);
    text(c,380,139,tr("ZL  USB (MTP)","ZL  USB (MTP)","ZL  USB (MTP)"),14,accent);
    text(c,620,139,std::string(tr("ZR  Filtro: ","ZR  Filter: ","ZR  Filtro: "))+filter_label,14,library_filter?accent:muted);
    text(c,875,139,tr("L  Ajustes","L  Settings","L  Ajustes"),14,muted);
    text(c,1050,139,std::to_string(games.size())+tr(" jogos encontrados"," games found"," juegos encontrados"),14,muted);
    if(games.empty()){
        text(c,155,260,tr("Sua biblioteca começa aqui","Your library starts here","Tu biblioteca empieza aquí"),36);
        text(c,155,305,tr("Escolha a pasta onde estão seus jogos NUP.","Choose the folder containing your NUP games.","Elige la carpeta donde están tus juegos NUP."),22,muted);
        text(c,155,344,tr("Arquivos completos e pastas com partes 00, 01… são aceitos.","Single files and split folders (00, 01…) are supported.","Se admiten archivos completos y carpetas divididas (00, 01…)."),18,muted);
        c.FillRoundRect(155,387,260,52,12,accent);text(c,174,421,tr("−  Escolher pasta","−  Choose folder","−  Elegir carpeta"),22,bg);
    }else{
        const int page=selected/6*6;
        for(int i=page;i<std::min(page+6,int(games.size()));++i){
            auto& g=games[i];const int x=116+(i-page)%3*380,y=162+(i-page)/3*220;
            const bool focus=i==selected;
            c.FillRoundRect(x-3,y-3,365,206,17,focus?accent:line);
            c.FillRoundRect(x,y,359,200,14,panel);
            const std::string ikey=!g.id.empty()?g.id:g.path;
            auto [it,added]=icons.try_emplace(ikey);
            if(added&&!g.id.empty())Images::LoadFile(Flow::OnCard(std::string(Flow::kCache)+"/"+g.id+".jpg"),it->second,256);
            c.FillRoundRect(x+14,y+14,130,130,12,MakeColor(35,48,63));
            if(!it->second.Empty())image(c,it->second,x+18,y+18,122,122);
            else{text(c,x+58,y+95,"N",49,accent);}
            const char* card_status=!g.error.empty()?tr("VERIFICAR ARQUIVO","CHECK FILE","COMPROBAR ARCHIVO"):(sw1_direct_enabled(g)?tr("DIRECT · PRONTO","DIRECT · READY","DIRECT · LISTO"):(g.is_switch1&&sw1_extracted(g)?tr("EXTRAÍDO · PRONTO","EXTRACTED · READY","EXTRAÍDO · LISTO"):tr("PRONTO PARA VERIFICAR","READY TO VERIFY","LISTO PARA VERIFICAR")));
            text(c,x+158,y+40,card_status,10,g.error.empty()?accent:MakeColor(255,171,123));
            auto lines=WrapLines(font,g.title,21,184);int ty=y+73;
            for(std::size_t j=0;j<std::min<std::size_t>(3,lines.size());++j){text(c,x+158,ty,fit(lines[j],184,21),21);ty+=25;}
            text(c,x+158,y+153,Flow::HumanSize(g.size),17,muted);
            const auto sw1_color=MakeColor(96,198,255);
            const auto plat_color=g.is_switch1?sw1_color:accent;
            std::string badge=g.format=="nup"?(g.is_switch1?"SW1 · NUP":"SW2 · NUP"):(g.format=="xci"?"SW1 · XCI":g.format=="nsz"?"SW1 · NSZ":g.format=="sw1"?tr("SW1 · PRONTO","SW1 · READY","SW1 · LISTO"):"SW1 · NSP");
            if(g.parts>1)badge+=" · "+std::to_string(g.parts)+"P";
            if(!g.update_path.empty())badge+=" · +UPD";
            if(!g.dlc_paths.empty())badge+=" · +DLC";
            text(c,x+16,y+180,badge,12,plat_color);
            text(c,x+202,y+180,g.id.empty()?tr("ID indisponível","ID unavailable","ID no disponible"):g.id,11,muted);
        }
    }
    if(update_check_failed)text(c,116,607,fit(tr("Não foi possível verificar atualizações. R permite tentar novamente.","Could not check for updates. Press R to try again.","No se pudieron comprobar las actualizaciones. Pulsa R para reintentar."),1125,16),16,muted);
    c.FillRoundRect(116,620,1125,37,9,panel);text(c,132,644,fit(folder,1080,15),15,muted);
    text(c,117,692,tr("A  Jogar","A  Play","A  Jugar"),19,accent);text(c,258,692,tr("Y  Opções","Y  Options","Y  Opciones"),18);text(c,430,692,tr("X  Recarregar","X  Refresh","X  Recargar"),18,muted);
    text(c,641,692,tr("−  Pasta","−  Folder","−  Carpeta"),18,muted);text(c,813,692,tr("R  Atualizações","R  Updates","R  Actualizaciones"),18,muted);text(c,1123,692,tr("+  Sair","+  Exit","+  Salir"),18,muted);
    if(screen!=Screen::Library){
        c.FillRect(0,0,1280,720,MakeColor(0,0,0,185));
        if(screen==Screen::Mtp){
            const u32 amber=MakeColor(255,196,102),coral=MakeColor(255,136,120),sky=MakeColor(96,198,255);
            c.FillRoundRect(180,78,920,564,22,panel);
            text(c,214,122,tr("Modo USB (MTP)","USB Mode (MTP)","Modo USB (MTP)"),28);
            text(c,214,148,tr("Transferência de arquivos via cabo USB-C (somente USB, sem rede)","USB-C cable file transfer (USB only, no network)","Transferencia de archivos por cable USB-C (solo USB, sin red)"),15,muted);
            const char* badge_text=mtp_stopping
                ?tr("Encerrando…","Stopping…","Deteniendo…")
                :mtp_view.state==MtpView::State::Error?tr("Erro USB","USB Error","Error USB")
                :mtp_view.state==MtpView::State::Transfer?tr("Transf. ativa","Transferring","Transfiriendo")
                :mtp_view.state==MtpView::State::Session?tr("Sessão MTP ativa","MTP Session Open","Sesión MTP activa")
                :mtp_view.state==MtpView::State::Connected?tr("USB conectado","USB Connected","USB conectado")
                :mtp_view.state==MtpView::State::WaitingCable?tr("Aguardando cabo","Waiting for cable","Esperando cable")
                :tr("Iniciando USB…","Starting USB…","Iniciando USB…");
            const u32 badge_col=mtp_stopping?amber
                :mtp_view.state==MtpView::State::Error?coral
                :mtp_view.state==MtpView::State::Transfer?accent
                :mtp_view.state==MtpView::State::Session?accent
                :mtp_view.state==MtpView::State::Connected?sky
                :amber;
            c.FillRoundRect(822,96,246,38,19,bg);
            c.FillRoundRect(838,110,10,10,5,badge_col);
            text(c,858,121,fit(badge_text,196,16),16,badge_col);

            // Connection link + SD capacity card
            c.FillRoundRect(212,168,856,60,12,bg);
            const char* usb_label=mtp_view.usb_mps>=1024?tr("Conexão: USB 3.0 SuperSpeed","Link: USB 3.0 SuperSpeed","Conexión: USB 3.0 SuperSpeed")
                :mtp_view.usb_mps>=512?tr("Conexão: USB 2.0 High-Speed","Link: USB 2.0 High-Speed","Conexión: USB 2.0 High-Speed")
                :mtp_view.usb_mps>=64?tr("Conexão: USB 1.1 Full-Speed","Link: USB 1.1 Full-Speed","Conexión: USB 1.1 Full-Speed")
                :tr("Conexão: Nenhum PC detectado","Link: No PC detected","Conexión: Ningún PC detectado");
            text(c,232,205,usb_label,17,mtp_view.usb_mps?white:muted);
            if(mtp_view.sd_total>0){
                const std::string sd_str=std::string(tr("SD livre: ","SD free: ","SD libre: "))+Flow::HumanSize(mtp_view.sd_free)+" / "+Flow::HumanSize(mtp_view.sd_total);
                text(c,675,205,fit(sd_str,375,16),16,muted);
            }

            // Current transfer / instructions card
            c.FillRoundRect(212,242,856,122,12,bg);
            if(mtp_view.state==MtpView::State::Error){
                text(c,232,274,tr("Não foi possível iniciar o servidor USB MTP","Could not start USB MTP server","No se pudo iniciar el servidor USB MTP"),19,coral);
                int ey=304;
                for(const auto& row:WrapLines(font,mtp_view.error.empty()?tr("Serviço usb:ds indisponível nesta sessão.","usb:ds service unavailable in this session.","Servicio usb:ds no disponible en esta sesión."):mtp_view.error,16,816)){
                    text(c,232,ey,row,16,muted);ey+=22;if(ey>354)break;
                }
            }else if(mtp_view.state==MtpView::State::Transfer){
                const char* dir_label=mtp_view.dir==MtpView::Dir::ToSwitch?tr("PC -> Switch","PC -> Switch","PC -> Switch")
                    :mtp_view.dir==MtpView::Dir::ToPc?tr("Switch -> PC","Switch -> PC","Switch -> PC")
                    :tr("SD -> SD","SD -> SD","SD -> SD");
                const u32 dir_col=mtp_view.dir==MtpView::Dir::ToSwitch?accent:sky;
                c.FillRoundRect(232,257,124,26,8,panel);
                text(c,245,275,dir_label,14,dir_col);
                text(c,370,276,fit(mtp_view.filename.empty()?tr("Transferindo…","Transferring…","Transfiriendo…"):mtp_view.filename,676,19),19,white);
                c.FillRoundRect(232,301,816,12,6,line);
                const bool known_total=mtp_view.total>0&&mtp_view.total!=UINT64_MAX;
                if(known_total){
                    const float frac=std::clamp(static_cast<float>(double(mtp_view.done)/double(mtp_view.total)),0.0f,1.0f);
                    const int bw=std::max(8,static_cast<int>(816.0f*frac));
                    c.FillRoundRect(232,301,bw,12,6,accent);
                }else{
                    const int bx=232+int((frames%90)/90.0f*616);
                    c.FillRoundRect(bx,301,200,12,6,accent);
                }
                std::string prog=Flow::HumanSize(mtp_view.done);
                if(known_total){
                    const int pct=std::min(100,static_cast<int>((double(mtp_view.done)*100.0)/double(mtp_view.total)));
                    prog+=" / "+Flow::HumanSize(mtp_view.total)+" ("+std::to_string(pct)+"%)";
                }
                text(c,232,344,prog,17,white);
                if(mtp_view.speed_mib_s>0.05){
                    char spd[48];std::snprintf(spd,sizeof spd,"%.1f MiB/s",mtp_view.speed_mib_s);
                    text(c,920,344,spd,18,accent);
                }
            }else if(mtp_view.state==MtpView::State::Connected||mtp_view.state==MtpView::State::Session){
                text(c,232,276,tr("Pronto para transferir arquivos","Ready to transfer files","Listo para transferir archivos"),20,accent);
                const char* info=tr(
                    "Abra \"Nintendo Switch 2\" no Explorador de arquivos do PC para copiar jogos ou pastas na SD. Ao sair com B, a biblioteca será recarregada automaticamente.",
                    "Open \"Nintendo Switch 2\" in your PC file explorer to copy games or folders to the SD card. Pressing B closes MTP and refreshes your library automatically.",
                    "Abre \"Nintendo Switch 2\" en el Explorador de archivos del PC para copiar juegos o carpetas a la SD. Al salir con B, la biblioteca se recargará automáticamente.");
                int iy=306;for(const auto& row:WrapLines(font,info,16,816)){text(c,232,iy,row,16,muted);iy+=23;if(iy>356)break;}
            }else{
                text(c,232,276,tr("Conecte o cabo USB-C ao PC","Connect the USB-C cable to your PC","Conecta el cable USB-C al PC"),20,white);
                const char* info=tr(
                    "Use um cabo USB-C de dados na porta inferior do console. O dispositivo aparecerá como armazenamento MTP padrão, sem instalar drivers adicionais.",
                    "Use a USB-C data cable in the bottom port of the console. It appears as a standard MTP device with no extra drivers required.",
                    "Usa un cable USB-C de datos en el puerto inferior de la consola. Aparecerá como dispositivo MTP estándar, sin instalar drivers adicionales.");
                int iy=306;for(const auto& row:WrapLines(font,info,16,816)){text(c,232,iy,row,16,muted);iy+=23;if(iy>356)break;}
            }

            // Session totals row
            c.FillRoundRect(212,378,420,58,10,bg);
            text(c,232,400,tr("RECEBIDO (PC -> SD)","RECEIVED (PC -> SD)","RECIBIDO (PC -> SD)"),12,accent);
            text(c,232,424,std::to_string(mtp_view.files_to_switch)+tr(" arquivos · "," files · "," archivos · ")+Flow::HumanSize(mtp_view.bytes_to_switch),17,white);

            c.FillRoundRect(648,378,420,58,10,bg);
            text(c,668,400,tr("ENVIADO (SD -> PC)","SENT (SD -> PC)","ENVIADO (SD -> PC)"),12,sky);
            text(c,668,424,std::to_string(mtp_view.files_to_pc)+tr(" arquivos · "," files · "," archivos · ")+Flow::HumanSize(mtp_view.bytes_to_pc),17,white);

            // Recent activity log
            c.FillRoundRect(212,450,856,120,12,bg);
            text(c,232,472,tr("ATIVIDADE RECENTE","RECENT ACTIVITY","ACTIVIDAD RECIENTE"),12,accent);
            if(mtp_view.logs.empty()){
                text(c,232,504,tr("Aguardando eventos USB/MTP…","Waiting for USB/MTP events…","Esperando eventos USB/MTP…"),15,muted);
            }else{
                const std::size_t max_show=4;
                const std::size_t start=mtp_view.logs.size()>max_show?mtp_view.logs.size()-max_show:0;
                int ly=498;
                for(std::size_t i=start;i<mtp_view.logs.size();++i){
                    const bool is_err=mtp_view.logs[i].rfind("!!",0)==0;
                    text(c,232,ly,fit(mtp_view.logs[i],816,15),15,is_err?coral:(i+1==mtp_view.logs.size()?white:muted));
                    ly+=21;
                }
            }

            // Footer instruction
            text(c,214,612,mtp_stopping
                ?tr("Encerrando transferência de arquivos com segurança…","Safely stopping file transfer…","Deteniendo la transferencia de archivos de forma segura…")
                :tr("B  Pressione B para parar a transferência de arquivos e voltar","B  Press B to stop file transfer and return","B  Pulsa B para detener la transferencia de archivos y volver"),
                18,mtp_stopping?amber:accent);
            return;
        }
        c.FillRoundRect(238,126,805,476,22,panel);
        if(screen==Screen::Settings){
            text(c,270,164,tr("Ajustes do aplicativo","App settings","Ajustes de la aplicación"),25);
            const char* s_labels[]={
                tr("Verificar atualizações ao abrir","Check for updates on startup","Comprobar actualizaciones al abrir"),
                tr("Idioma do menu / Language","Menu language / Idioma","Idioma del menú / Language"),
                tr("Canal de atualização","Update channel","Canal de actualización"),
                tr("Filtro da biblioteca","Library filter","Filtro de biblioteca"),
                tr("Idioma dos jogos (Switch 2)","Game language (Switch 2)","Idioma de los juegos (Switch 2)"),
                tr("Modo de tela Switch 1 (Direct)","Switch 1 display mode (Direct)","Modo de pantalla Switch 1 (Direct)"),
                tr("Doador manual de exploit (SW1)","Manual exploit donor (SW1)","Donante manual de exploit (SW1)"),
                tr("Auto-MTP ao conectar USB","Auto-MTP on USB connect","Auto-MTP al conectar USB")
            };
            const char* gl_val=tr(kGameLangs[game_lang].pt,kGameLangs[game_lang].en,kGameLangs[game_lang].es);
            const char* sw1_cm_val=sw1_console_mode==1?"Docked":sw1_console_mode==2?"Handheld":tr("Console (padrão)","Console (default)","Consola (por defecto)");
            const char* s_values[]={
                automatic_updates?tr("Ativada","Enabled","Activado"):tr("Desativada","Disabled","Desactivado"),
                nx2link::ui_lang_name(lang),
                beta_updates?tr("Testes (Beta)","Test (Beta)","Pruebas (Beta)"):tr("Estável","Stable","Estable"),
                filter_label,
                gl_val,
                sw1_cm_val,
                allow_exploit_donors?tr("Permitido (risco!)","Allowed (risk!)","Permitido (¡riesgo!)"):tr("Bloqueado","Blocked","Bloqueado"),
                auto_mtp?tr("Ativado","Enabled","Activado"):tr("Desativado","Disabled","Desactivado")
            };
            for(int i=0;i<8;++i){
                int y=180+i*35;
                c.FillRoundRect(265,y,750,31,9,settings_cursor==i?MakeColor(36,72,69):bg);
                text(c,283,y+21,s_labels[i],16,settings_cursor==i?accent:white);
                text(c,785,y+21,fit(s_values[i],215,15),15,accent);
            }
            const char* s_help=settings_cursor==0
                ?tr("Ao abrir o N Launcher, consulta se existe uma nova versão. Você confirma antes de baixar e instalar. A opção R continua disponível.",
                    "Checks for a new release when N Launcher starts. You confirm before anything is downloaded or installed. R remains available anytime.",
                    "Al abrir N Launcher, comprueba si hay una nueva versión. Confirmas antes de descargar e instalar. La opción R sigue disponible siempre.")
                :settings_cursor==1
                ?tr("Altera o idioma da interface do N Launcher entre Português, English e Español. A preferência é salva automaticamente.",
                    "Switches the N Launcher interface language between Português, English, and Español. Your choice is saved automatically.",
                    "Cambia el idioma de la interfaz de N Launcher entre Português, English y Español. Tu preferencia se guarda automáticamente.")
                :settings_cursor==2
                ?tr("Estável instala apenas releases públicas. Testes (Beta) permite baixar builds de teste (beta-latest) direto pelo R sem afetar usuários estáveis.",
                    "Stable installs public releases only. Test (Beta) lets you install rolling test builds (beta-latest) via R without affecting stable users.",
                    "Estable instala solo versiones públicas. Pruebas (Beta) permite descargar builds de prueba (beta-latest) con R sin afectar a usuarios estables.")
                :settings_cursor==3
                ?tr("Escolhe o que exibir na biblioteca: Todos, apenas os arquivos da Pasta atual, ou apenas jogos Switch 1 Extraídos (atalho: ZR na biblioteca).",
                    "Choose what to show in the library: All, only files in the Current folder, or only Extracted Switch 1 games (shortcut: ZR in library).",
                    "Elige qué mostrar en la biblioteca: Todos, solo archivos de la Carpeta actual o solo juegos de Switch 1 Extraídos (atajo: ZR en la biblioteca).")
                :settings_cursor==4
                ?tr("Força o idioma informado aos jogos Switch 2 (.nup) mesmo com o console em inglês (ex.: CivSwitch). Sistema mantém o idioma padrão do console.",
                    "Overrides the language reported to Switch 2 (.nup) games even when the console is in English (e.g., CivSwitch). System keeps the console default.",
                    "Fuerza el idioma informado a los juegos de Switch 2 (.nup) aunque la consola esté en inglés (ej.: CivSwitch). Sistema mantiene el idioma de la consola.")
                :settings_cursor==5
                ?tr("Padrão global para jogos Switch 1 em modo Direct: Console (real), Docked (força resolução de TV mesmo portátil) ou Handheld. O ajuste específico do jogo (Y → Opções) sempre prevalece.",
                    "Global default for Switch 1 Direct games: Console (real), Docked (forces TV mode in handheld) or Handheld. Per-game setting (Y → Options) always prevails.",
                    "Modo global para juegos Switch 1 en Direct: Consola (real), Docked (fuerza modo TV incluso portátil) o Handheld. El ajuste específico de cada juego (Y → Opciones) siempre prevalece.")
                :settings_cursor==6
                ?tr("Permite listar jogos de exploit (Civ VII, SmileBASIC 4, Seedsow) na escolha MANUAL de doador. Nunca são usados no automático. Risco de afetar o desbloqueio!",
                    "Allows exploit titles (Civ VII, SmileBASIC 4, Seedsow) in MANUAL donor selection. Never used automatically. Risk of affecting your exploit save!",
                    "Permite listar títulos de exploit (Civ VII, SmileBASIC 4, Seedsow) en la selección MANUAL de donante. Nunca se usan en automático. ¡Riesgo para tu exploit!")
                :tr("Abre o Modo USB (MTP) automaticamente ao conectar um cabo de dados ao PC fora do dock (ignora carregadores). Fecha ao desconectar o cabo ou pressionar B.",
                    "Automatically opens USB Mode (MTP) when a PC data cable is connected outside the dock (ignores chargers). Closes when unplugged or on B.",
                    "Abre el Modo USB (MTP) automáticamente al conectar un cable de datos al PC fuera del dock (ignora cargadores). Se cierra al desconectar el cable o pulsar B.");
            int y=480;for(const auto& row:WrapLines(font,s_help,15,720)){text(c,273,y,row,15,muted);y+=21;}
            text(c,273,578,tr("A / Esq / Dir  Alterar   ·   B  Voltar","A / Left / Right  Change   ·   B  Back","A / Izq / Der  Cambiar   ·   B  Volver"),18,accent);
        }else if(screen==Screen::Picker){
            text(c,270,171,tr("Onde estão seus jogos?","Where are your games?","¿Dónde están tus juegos?"),28);text(c,270,207,fit(picker,730,16),16,accent);
            if(dirs.empty())text(c,273,274,tr("Nenhuma subpasta. Y seleciona esta pasta.","No subfolders. Press Y to use this folder.","Sin subcarpetas. Pulsa Y para usar esta carpeta."),19,muted);
            int first=folder_cursor/6*6;
            for(int i=first;i<std::min(first+6,int(dirs.size()));++i){int y=229+(i-first)*47;c.FillRoundRect(265,y,750,42,8,i==folder_cursor?MakeColor(36,72,69):panel);text(c,282,y+28,fit(dirs[i],705,19),19,i==folder_cursor?accent:white);}
            text(c,274,574,tr("A  Abrir   ·   B  Voltar   ·   Y  Usar esta pasta","A  Open   ·   B  Back   ·   Y  Use this folder","A  Abrir   ·   B  Volver   ·   Y  Usar esta carpeta"),18,accent);
        }else if(screen==Screen::Options){
            const auto& g=games[selected];
            std::string sub=g.title;
            if(!g.id.empty())sub+=" · "+g.id;
            if(g.is_switch1&&sw1_extracted(g)){
                nx2link::Sw1ExtractInfo ex;
                if(nx2link::read_extracted_sw1_info(std::filesystem::u8path(Flow::OnCard(g.Folder()+"/game")),ex)&&!ex.version.empty()){
                    sub+=" · "+std::string(tr("Extraído v","Extracted v","Extraído v"))+ex.version;
                }
            }
            text(c,270,175,tr("Opções do jogo","Game options","Opciones del juego"),28);text(c,270,210,fit(sub,730,18),18,muted);
            std::string row_str[11];
            const int nrows=g.is_switch1?11:9;
            int active_mods=0;
            for(const auto& m:mod_entries)if(m.enabled)++active_mods;
            const std::string mods_row=!mod_entries.empty()
                ?(active_mods>0
                    ?(std::string("Mods: ")+std::to_string(active_mods)+" / "+std::to_string(mod_entries.size())+tr(" ativos…"," active…"," activos…"))
                    :(std::string(tr("Mods: Nenhum ativo (","Mods: None active (","Mods: Ninguno activo ("))+std::to_string(mod_entries.size())+tr(" disp.)…"," avail.)…"," disp.)…")))
                :tr("Mods: Configurar pasta / ver instruções…","Mods: Set up folder / view instructions…","Mods: Configurar carpeta / ver instrucciones…");
            if(g.is_switch1){
                const std::string upd=g.format!="nup"?effective_update(g):std::string{};
                row_str[0]=tr("Doador (LayeredFS)","Donor title (LayeredFS)","Título donante (LayeredFS)");
                row_str[1]=!upd.empty()
                    ?(std::string(tr("Aplicar update","Apply update","Aplicar actualización"))+(g.update_version.empty()?"":(" v"+g.update_version))+tr(" / Re-extrair"," / Re-extract"," / Reextraer"))
                    :tr("Extrair jogo sem iniciar","Extract game without launching","Extraer juego sin iniciar");
                const auto dlcs=g.format!="nup"?game_dlcs(g):std::vector<std::string>{};
                row_str[2]=g.format=="nup"
                    ?((g.id.size()>=2&&!(g.id[0]=='0'&&g.id[1]=='1'))
                        ?tr("Modo: LayeredFS (voltar p/ Loader direto)","Mode: LayeredFS (switch to Direct loader)","Modo: LayeredFS (volver a Cargador directo)")
                        :tr("Update: Embutido no NUP","Update: Bundled in NUP","Actualización: Incluida en el NUP"))
                    :!upd.empty()
                    ?(std::string(tr("Update: ","Update: ","Actualización: "))+basename_of(upd))
                    :(update_is_disabled(g)?std::string(tr("Update: Desativado (alterar)","Update: Disabled (change)","Actualización: Desactivada (cambiar)"))
                      :std::string(tr("Selecionar update ou DLC manualmente (.nsp/.nsz)","Select update or DLC manually (.nsp/.nsz)","Seleccionar actualización o DLC manualmente (.nsp/.nsz)")));
                row_str[3]=tr("Excluir arquivos / preparação…","Delete files / preparation…","Eliminar archivos / preparación…");
                row_str[4]=tr("Ver registros da última operação","View last operation logs","Ver registros de la última operación");
                row_str[5]=!opt_standin
                    ?tr("Stand-in + Saves no SD: Desativado","Stand-in + SD saves: Off","Stand-in + Partidas en SD: Desactivado")
                    :opt_sd_saves
                    ?tr("Stand-in + Saves no SD: Ativado","Stand-in + SD saves: On","Stand-in + Partidas en SD: Activado")
                    :tr("Stand-in: Ativado · Saves: Troca doador","Stand-in: On · Saves: Swap donor","Stand-in: Activado · Partidas: Donante");
                row_str[6]=opt_gpu_mb
                    ?(std::string(tr("Memória GPU (LayeredFS): ","GPU memory (LayeredFS): ","Memoria GPU (LayeredFS): "))+std::to_string(opt_gpu_mb)+tr(" MB (Avançado)"," MB (Advanced)"," MB (Avanzado)"))
                    :tr("Memória GPU (LayeredFS): Automático","GPU memory (LayeredFS): Automatic","Memoria GPU (LayeredFS): Automático");
                row_str[7]=mods_row;
                const std::string found=dlcs.empty()?std::string(tr(" (nenhum encontrado)"," (none found)"," (ninguno encontrado)"))
                                                    :(" ("+std::to_string(dlcs.size())+(dlcs.size()>1?tr(" encontrados"," found"," encontrados"):tr(" encontrado"," found"," encontrado"))+")");
                row_str[8]=g.format=="nup"?std::string(tr("DLC: Não disponível para NUP","DLC: Not available for NUP","DLC: No disponible para NUP"))
                          :dlc_is_off(g)?std::string(tr("DLC: Desligado (jogar sem DLC)","DLC: Off (play without DLC)","DLC: Desactivado (jugar sin DLC)"))+found
                          :std::string(tr("DLC: Ligado (extrair e usar)","DLC: On (extract and use)","DLC: Activado (extraer y usar)"))+found;
                row_str[9]=!sw1_direct_eligible(g)
                    ?(g.format=="nsz"?tr("Modo: LayeredFS (Direct não suporta .nsz)","Mode: LayeredFS (Direct does not support .nsz)","Modo: LayeredFS (Direct no admite .nsz)")
                                     :tr("Modo: LayeredFS (Direct indisponível)","Mode: LayeredFS (Direct unavailable)","Modo: LayeredFS (Direct no disponible)"))
                    :(opt_sw1_direct?tr("Modo: Direct (sem LayeredFS · trocar p/ LayeredFS)","Mode: Direct (no LayeredFS · switch to LayeredFS)","Modo: Direct (sin LayeredFS · cambiar a LayeredFS)")
                                    :tr("Modo: LayeredFS (trocar p/ Direct · experimental)","Mode: LayeredFS (switch to Direct · experimental)","Modo: LayeredFS (cambiar a Direct · experimental)"));
                const char* g_cm=sw1_console_mode==1?"Docked":sw1_console_mode==2?"Handheld":tr("Console","Console","Consola");
                row_str[10]=opt_sw1_console_mode==1
                    ?tr("Tela (Direct): Docked (este jogo)","Display (Direct): Docked (this game)","Pantalla (Direct): Docked (este juego)")
                    :opt_sw1_console_mode==2
                    ?tr("Tela (Direct): Handheld (este jogo)","Display (Direct): Handheld (this game)","Pantalla (Direct): Handheld (este juego)")
                    :opt_sw1_console_mode==3
                    ?tr("Tela (Direct): Console (este jogo)","Display (Direct): Console (this game)","Pantalla (Direct): Consola (este juego)")
                    :(std::string(tr("Tela (Direct): Global (","Display (Direct): Global (","Pantalla (Direct): Global ("))+g_cm+")");
            }else{
                row_str[0]=tr("Memória por jogo","Per-game memory","Memoria por juego");
                row_str[1]=tr("Preparar e verificar jogo","Prepare and verify game","Preparar y verificar juego");
                row_str[2]=tr("Conferir integridade do índice","Inspect index integrity","Comprobar integridad del índice");
                row_str[3]=tr("Testar carregador da sessão","Test session loader","Probar cargador de la sesión");
                row_str[4]=tr("Ver registros da última operação","View last operation logs","Ver registros de la última operación");
                row_str[5]=tr("Excluir arquivo (.nup)…","Delete file (.nup)…","Eliminar archivo (.nup)…");
                row_str[6]=mods_row;
                row_str[7]=tr("Modo: Loader direto (trocar p/ LayeredFS)","Mode: Direct loader (switch to LayeredFS)","Modo: Cargador directo (cambiar a LayeredFS)");
                row_str[8]=opt_debug_log
                    ?tr("Log detalhado (debug): Ligado","Detailed debug log: On","Registro detallado (debug): Activado")
                    :tr("Log detalhado (debug): Desligado","Detailed debug log: Off","Registro detallado (debug): Desactivado");
            }
            const int rstep=nrows>10?30:(nrows>9?33:(nrows>8?35:39));
            const int rh=nrows>10?27:(nrows>9?29:(nrows>8?31:34));
            const int rty=nrows>10?19:(nrows>9?20:(nrows>8?21:23));
            const int rtop=nrows>10?218:(nrows>9?220:(nrows>8?222:226));
            const int rfs=nrows>10?14:(nrows>9?15:(nrows>8?16:17));
            for(int i=0;i<nrows;++i){int y=rtop+i*rstep;c.FillRoundRect(265,y,750,rh,9,cursor==i?MakeColor(36,72,69):bg);text(c,284,y+rty,fit(row_str[i],710,rfs),rfs,cursor==i?accent:white);}
            text(c,272,568,tr("A  Selecionar   ·   B  Voltar","A  Select   ·   B  Back","A  Seleccionar   ·   B  Volver"),18,muted);
        }else if(screen==Screen::Mods){
            const auto& g=games[selected];
            std::string sub=g.title+(g.id.empty()?"":(" · "+g.id));
            text(c,270,175,tr("Mods do jogo","Game mods","Mods del juego"),28);text(c,270,210,fit(sub,730,17),17,muted);
            int first=mods_cursor/6*6;
            for(int i=first;i<std::min(first+6,int(mod_entries.size()));++i){
                int y=232+(i-first)*47;
                const auto& m=mod_entries[i];
                const std::string label=(m.enabled?"[X] ":"[ ] ")+(m.name=="."?std::string(tr("Mods (pasta raiz)","Mods (root folder)","Mods (carpeta raíz)")):m.name);
                c.FillRoundRect(265,y,750,41,8,i==mods_cursor?MakeColor(36,72,69):bg);
                text(c,284,y+27,fit(label,710,18),18,i==mods_cursor?accent:(m.enabled?white:muted));
            }
            text(c,272,564,tr("A  Ativar/Desativar   ·   X  Instruções   ·   B  Voltar","A  Toggle   ·   X  Instructions   ·   B  Back","A  Activar/Desactivar   ·   X  Instrucciones   ·   B  Volver"),17,muted);
        }else if(screen==Screen::UpdatePicker){
            text(c,270,171,tr("Selecionar update ou DLC (.nsp / .nsz)","Select update or DLC (.nsp / .nsz)","Seleccionar actualización o DLC (.nsp / .nsz)"),26);
            text(c,270,204,fit(upd_picker,730,15),15,accent);
            if(upd_entries.empty())text(c,273,274,tr("Nenhum .nsp/.nsz ou subpasta aqui.","No .nsp/.nsz or subfolders here.","No hay archivos .nsp/.nsz ni subcarpetas aquí."),19,muted);
            int first=upd_cursor/6*6;
            for(int i=first;i<std::min(first+6,int(upd_entries.size()));++i){
                int y=229+(i-first)*47;
                c.FillRoundRect(265,y,750,42,8,i==upd_cursor?MakeColor(36,72,69):bg);
                text(c,282,y+28,fit(upd_entries[i],705,18),18,i==upd_cursor?accent:white);
            }
            text(c,273,574,tr("A  Selecionar/Abrir  ·  X  Automático  ·  B  Voltar","A  Select/Open  ·  X  Automatic  ·  B  Back","A  Seleccionar/Abrir  ·  X  Automático  ·  B  Volver"),17,accent);
        }else if(screen==Screen::DeleteConfirm){
            const auto& g=games[selected];
            const bool is_nup=g.format=="nup"&&!g.is_switch1;
            const bool has_orig=!g.path.empty(),has_prep=g.is_switch1&&sw1_extracted(g);
            std::vector<std::pair<std::string,std::string>> opts;
            if(has_orig&&has_prep)opts.push_back({tr("Excluir arquivo original (.nsp/.xci/.nsz)","Delete original file (.nsp/.xci/.nsz)","Eliminar archivo original (.nsp/.xci/.nsz)"),
                                                  tr("Mantém a preparação extraída pronta para jogar.","Keeps the extracted game ready to play.","Conserva el juego extraído listo para jugar.")});
            if(has_prep)opts.push_back({tr("Excluir preparação (dados extraídos)","Delete preparation (extracted data)","Eliminar preparación (datos extraídos)"),
                                        has_orig?tr("Libera espaço e mantém o arquivo original.","Frees space and keeps the original file.","Libera espacio y conserva el archivo original.")
                                                :tr("Remove o jogo da biblioteca.","Removes the game from the library.","Elimina el juego de la biblioteca.")});
            if(has_orig)opts.push_back({has_prep?tr("Excluir original + preparação","Delete original + preparation","Eliminar original + preparación")
                                                :(is_nup?tr("Excluir arquivo (.nup)","Delete file (.nup)","Eliminar archivo (.nup)")
                                                        :tr("Excluir arquivo original (.nsp/.xci/.nsz)","Delete original file (.nsp/.xci/.nsz)","Eliminar archivo original (.nsp/.xci/.nsz)")),
                                        tr("Remove o jogo da biblioteca para liberar espaço.","Removes the game from the library to free space.","Elimina el juego de la biblioteca para liberar espacio.")});
            text(c,270,175,tr("Excluir arquivos do jogo","Delete game files","Eliminar archivos del juego"),28);
            text(c,270,210,fit(g.title,730,18),18,accent);
            for(int i=0;i<int(opts.size());++i){
                int y=240+i*74;
                c.FillRoundRect(265,y,750,62,10,delete_cursor==i?MakeColor(88,40,40):bg);
                text(c,284,y+28,fit(opts[i].first,710,19),19,delete_cursor==i?MakeColor(255,171,123):white);
                text(c,284,y+50,fit(opts[i].second,710,15),15,muted);
            }
            text(c,273,490,is_nup?tr("Os seus saves (save/) são sempre preservados.","Your saves (save/) are always preserved.","Tus partidas guardadas (save/) siempre se conservan.")
                                 :tr("Os seus saves (lfs-save) são sempre preservados.","Your saves (lfs-save) are always preserved.","Tus partidas guardadas (lfs-save) siempre se conservan."),17,muted);
            text(c,273,574,tr("A  Confirmar exclusão   ·   B  Cancelar","A  Confirm delete   ·   B  Cancel","A  Confirmar eliminación   ·   B  Cancelar"),18,MakeColor(255,171,123));
        }else if(screen==Screen::Donor){
            text(c,270,170,tr("Título doador (Switch 1)","Donor title (Switch 1)","Título donante (Switch 1)"),26);
            text(c,270,198,fit(games[selected].title,730,16),16,muted);
            if(!donor_reqs.empty())text(c,270,222,fit(donor_reqs,730,15),15,accent);
            const int total=int(donors.size())+1;
            const int first=donor_cursor/6*6;
            for(int i=first;i<std::min(first+6,total);++i){
                int y=242+(i-first)*46;
                std::string label=i==0?tr("Automático (recomendado)","Automatic (recommended)","Automático (recomendado)"):donors[i-1].name;
                c.FillRoundRect(265,y,750,40,8,i==donor_cursor?MakeColor(36,72,69):bg);
                text(c,284,y+27,fit(label,705,19),19,i==donor_cursor?accent:white);
            }
            text(c,273,574,tr("A  Selecionar doador   ·   B  Voltar","A  Select donor   ·   B  Back","A  Seleccionar donante   ·   B  Volver"),18,accent);
        }else if(screen==Screen::Memory){
            text(c,270,175,tr("Memória por jogo","Per-game memory","Memoria por juego"),28);text(c,270,210,fit(games[selected].title,730,18),18,muted);
            const char* labels[]={tr("Memória do jogo","Game memory","Memoria del juego"),tr("Reserva do carregador","Loader reservation","Reserva del cargador")};
            for(int i=0;i<2;++i){int y=242+i*73;auto value=i==0?memory.game_mb:memory.loader_mb;std::string shown=value?std::to_string(value)+" MiB":tr("Automático","Automatic","Automático");
                c.FillRoundRect(265,y,750,61,10,memory_cursor==i?MakeColor(36,72,69):bg);text(c,284,y+39,labels[i],22,memory_cursor==i?accent:white);text(c,782,y+39,shown,20,accent);}
            std::string help=memory_cursor==0
                ?tr("Limite informado ao jogo na abertura. Valores altos demais podem impedir o início. Automático mantém o padrão.","Memory limit reported to the game at launch. Values too high may prevent startup. Automatic keeps the default.","Límite informado al juego al iniciar. Valores demasiado altos pueden impedir el arranque. Automático mantiene el valor por defecto.")
                :tr("Reserva inicial para módulos e leituras. Reservar demais reduz o espaço disponível ao jogo. Automático inicia com 1536 MiB e devolve o excedente.","Initial reservation for modules and reads. Reserving too much reduces space available to the game. Automatic starts with 1536 MiB and returns unused memory.","Reserva inicial para módulos y lecturas. Reservar demasiado reduce el espacio disponible para el juego. Automático empieza con 1536 MiB y devuelve el sobrante.");
            int y=433;for(const auto& line:WrapLines(font,help,18,720)){text(c,273,y,line,18,muted);y+=28;}
            text(c,273,574,tr("Esq/Dir  Ajustar  ·  A  Salvar  ·  X  Auto  ·  B  Cancelar","Left/Right  Adjust  ·  A  Save  ·  X  Auto  ·  B  Cancel","Izq/Der  Ajustar  ·  A  Guardar  ·  X  Auto  ·  B  Cancelar"),16,accent);
        }else if(screen==Screen::Update){
            text(c,270,179,tr("Atualizar N Launcher","Update N Launcher","Actualizar N Launcher"),28);text(c,273,238,std::string(tr("Versão atual: ","Current version: ","Versión actual: "))+NX2LINK_VERSION,22,muted);text(c,273,278,std::string(tr("Nova versão: ","New version: ","Nueva versión: "))+update_version,24,accent);text(c,273,320,std::string(tr("Download: ","Download: ","Descarga: "))+Flow::HumanSize(update_size),20,muted);
            text(c,273,398,tr("O aplicativo será verificado antes da instalação.","The application will be verified before installation.","La aplicación se verificará antes de la instalación."),19);text(c,273,432,tr("Jogos, cache, perfis e saves serão mantidos.","Games, cache, profiles and saves will be preserved.","Los juegos, caché, perfiles y partidas se conservarán."),19,muted);text(c,273,574,tr("A  Baixar e atualizar   ·   B  Cancelar","A  Download and update   ·   B  Cancel","A  Descargar y actualizar   ·   B  Cancelar"),18,accent);
        }else if(screen==Screen::Restart){
            text(c,270,180,tr("Atualização instalada","Update installed","Actualización instalada"),28);text(c,273,252,tr("Reabra o N Launcher para usar a nova versão.","Reopen N Launcher to use the new version.","Vuelve a abrir N Launcher para usar la nueva versión."),22);text(c,273,300,tr("A versão anterior fica preservada até a confirmação.","The previous version is kept until confirmed.","La versión anterior se conserva hasta la confirmación."),18,muted);text(c,273,574,tr("A  Reabrir agora   ·   B  Voltar ao hbmenu","A  Reopen now   ·   B  Return to hbmenu","A  Reabrir ahora   ·   B  Volver a hbmenu"),18,accent);
        }else{
            text(c,270,180,fit(title,730,28),28);
            auto lines=message_lines();int y=228;auto first=working&&lines.size()>9?lines.size()-9:message_scroll;
            for(std::size_t j=first;j<std::min(first+9,lines.size());++j){text(c,272,y,lines[j],19,muted);y+=29;}
            if(working){c.FillRoundRect(272,527,732,8,4,line);
                int x=progress<0?272+int((frames%90)/90.0f*530):272;
                int width=progress<0?202:int(732*std::clamp(progress,0.0f,1.0f));
                c.FillRoundRect(x,527,width,8,4,accent);text(c,272,574,cancel?tr("Cancelando na próxima etapa segura…","Canceling at the next safe step…","Cancelando en el próximo paso seguro…"):tr("B  Cancelar ao concluir a etapa atual","B  Cancel after current step","B  Cancelar al terminar el paso actual"),17,muted);}
            else text(c,272,574,lines.size()>9?tr("A / B  Voltar   ·   Direcional  Rolar texto","A / B  Back   ·   D-pad  Scroll text","A / B  Volver   ·   Cruceta  Desplazar texto"):tr("A / B  Voltar à biblioteca","A / B  Back to library","A / B  Volver a la biblioteca"),18,accent);
        }
    }
}
}
