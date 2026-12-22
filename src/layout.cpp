// SPDX-License-Identifier: MIT
#include "nx2link/layout.hpp"
#include "nx2link/i18n.hpp"
#include <fstream>
#include <vector>
#include <stdexcept>
namespace nx2link {
namespace fs=std::filesystem;
namespace {
bool data_entry(const fs::path& p){
    auto n=p.filename().string();
    if(n==".runtime")return false;
    if(n.size()>=4&&n.substr(n.size()-4)==".nro")return false;
    return true;
}
std::string replace_prefix(std::string text){
    for(const std::string& legacy:{std::string("n-launcher"),std::string("nx2-link")}){
        for(const auto& before:{std::string("sdmc:/switch/")+legacy,std::string("/switch/")+legacy}){
            if(text==before||text.rfind(before+"/",0)==0){
                auto after=before;
                after.replace(after.find(legacy),legacy.size(),"flufinx2");
                return after+text.substr(before.size());
            }
        }
    }
    return text;
}
void rewrite_menu_path(const fs::path& root){
    auto file=root/"menu.cfg";std::ifstream in(file);if(!in)return;std::string output,line;bool changed=false;
    while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.rfind("games=",0)==0){auto fixed=replace_prefix(line.substr(6));changed|=fixed!=line.substr(6);line="games="+fixed;}output+=line+'\n';}
    in.close();if(!changed)return;
    auto temp=root/"menu.cfg.migration";std::ofstream out(temp,std::ios::trunc);out<<output;out.close();if(!out)throw std::runtime_error(tr("Não foi possível atualizar o caminho da biblioteca","Could not update the library path","No se pudo actualizar la ruta de la biblioteca"));
    auto previous=root/"menu.cfg.before-rename";unsigned index=0;while(fs::exists(previous)&&index<100)previous=root/("menu.cfg.before-rename."+std::to_string(++index));if(fs::exists(previous))throw std::runtime_error(tr("Muitas configurações anteriores da migração; dados preservados","Too many previous migration configs; data preserved","Demasiadas configuraciones previas de migración; datos preservados"));
    fs::rename(file,previous);try{fs::rename(temp,file);}catch(...){fs::rename(previous,file);throw;}
}
void migrate_one(const fs::path& sd,const std::string& legacy_name,const fs::path& now,Migration& result){
    const auto old=sd/"switch"/legacy_name;
    if(!fs::exists(old))return;
    if(!fs::exists(now)){fs::rename(old,now);result.moved=true;}
    else{
        std::vector<fs::path> entries;
        for(const auto& item:fs::directory_iterator(old))if(data_entry(item.path())){
            if(fs::exists(now/item.path().filename()))throw std::runtime_error(tr("Há dados antigos e em flufinx2 com o mesmo nome. As duas versões foram preservadas. Organize as pastas antes de continuar.","Data with the same name exists in both the legacy folder and flufinx2. Both copies were preserved. Resolve the conflict before continuing.","Hay datos con el mismo nombre en la carpeta anterior y en flufinx2. Ambas copias se conservaron. Organiza las carpetas antes de continuar."));
            entries.push_back(item.path());
        }
        for(const auto& entry:entries){fs::rename(entry,now/entry.filename());result.moved=true;}
    }
    const std::string legacy_prefix="sdmc:/switch/"+legacy_name+"/";
    if(result.executable.rfind(legacy_prefix,0)==0){
        auto relative=fs::u8path(result.executable.substr(legacy_prefix.size()));
        if(fs::exists(old/relative)){if(fs::exists(now/relative))throw std::runtime_error(tr("Existem duas cópias do aplicativo com o mesmo nome. Abra a versão de flufinx2 para continuar.","Two copies of the app exist with the same name. Launch the flufinx2 copy to continue.","Existen dos copias de la aplicación con el mismo nombre. Abre la versión de flufinx2 para continuar."));fs::rename(old/relative,now/relative);}
        result.executable=replace_prefix(result.executable);
    }
}
}
Migration migrate_layout(const fs::path& sd,const std::string& executable){
    const auto now=sd/"switch/flufinx2";Migration result{executable,false};
    migrate_one(sd,"n-launcher",now,result);
    migrate_one(sd,"nx2-link",now,result);
    if(fs::exists(now))rewrite_menu_path(now);
    return result;
}
}
