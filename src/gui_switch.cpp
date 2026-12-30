// SPDX-License-Identifier: GPL-2.0-or-later
#include <switch.h>
#include "gui.hpp"
#include "nx2link/layout.hpp"
#include "nx2link/version.hpp"
#include "launch_trace.hpp"
#include "nx2link/frame_acquire.hpp"
#include "nx2link/gob_swizzle.hpp"
extern "C" { struct CpuWindow; CpuWindow* cpuwinGet(NWindow*); Result cpuwinWaitImage(CpuWindow*,u32); Result cpuwinPresentImage(CpuWindow*,u32); }
#include "nx2link/input.hpp"
#include "nx2link/program.hpp"
#include "nx2link/loader_probe.hpp"
#include "nx2link/cache.hpp"
#include "nx2link/crypto.hpp"
#include "nx2link/sw1_container.hpp"
#include "nx2link/sw1_compat.hpp"
#include "lfs/lfs_run.h"
#include "lfs/standin_nso.h"
#include "mtp/mtp.h"
#include "mtp/status.h"
#include "mtp/transport.h"
#include <atomic>
#include <ctime>
#include <sys/statvfs.h>
#include <memory>
#include <mutex>
#include <cstring>
#include <filesystem>
#include <cstdio>
#include <fstream>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <map>
extern "C" const unsigned char nl_runtime_begin[],nl_runtime_end[];
extern "C" const unsigned char nl_runtime_sw1_begin[],nl_runtime_sw1_end[];
namespace {
void remove_tree_horizon(const std::filesystem::path& p){
    namespace fs=std::filesystem;
    std::error_code ec;
    if(!fs::exists(p,ec)||ec)return;
    if(fs::is_directory(p,ec)&&!ec){
        std::vector<fs::path> kids;
        {
            for(auto it=fs::directory_iterator(p,ec);!ec&&it!=fs::directory_iterator();it.increment(ec))
                kids.push_back(it->path());
        }
        for(const auto& k:kids)remove_tree_horizon(k);
    }
    fs::remove(p,ec);
}
bool copy_tree_horizon(const std::filesystem::path& src,const std::filesystem::path& dst){
    namespace fs=std::filesystem;
    std::error_code ec;
    if(!fs::is_directory(src,ec)||ec)return false;
    fs::create_directories(dst,ec);
    if(ec)return false;
    std::vector<std::pair<fs::path,bool>> kids;
    {
        for(auto it=fs::directory_iterator(src,ec);!ec&&it!=fs::directory_iterator();it.increment(ec)){
            std::error_code tec;
            kids.push_back({it->path(),it->is_directory(tec)&&!tec});
        }
    }
    if(ec)return false;
    std::vector<char> buf(65536);
    for(const auto& [kp,is_dir]:kids){
        const fs::path out_p=dst/kp.filename();
        if(is_dir){
            if(!copy_tree_horizon(kp,out_p))return false;
        }else{
            FILE* in=std::fopen(kp.string().c_str(),"rb");
            if(!in)return false;
            FILE* out=std::fopen(out_p.string().c_str(),"wb");
            if(!out){std::fclose(in);return false;}
            bool ok=true;
            for(;;){
                const size_t n=std::fread(buf.data(),1,buf.size(),in);
                if(n>0&&std::fwrite(buf.data(),1,n,out)!=n){ok=false;break;}
                if(n<buf.size()){if(std::ferror(in))ok=false;break;}
            }
            if(std::fclose(out)!=0)ok=false;
            std::fclose(in);
            if(!ok)return false;
        }
    }
    return true;
}
void install_embedded_nro(const char* name,const unsigned char* begin,const unsigned char* end){
    nlauncher::launch_trace("runtime.install.begin",name);
    namespace fs=std::filesystem;
    fs::create_directories("sdmc:/switch/flufinx2/.runtime");
    nlauncher::launch_trace("runtime.directory.ready");
    const std::string base=std::string("sdmc:/switch/flufinx2/.runtime/")+name;
    const fs::path final=base,temp=base+".tmp",old=base+".previous";
    auto size=static_cast<size_t>(reinterpret_cast<uintptr_t>(end)-reinterpret_cast<uintptr_t>(begin));
    nlauncher::launch_trace("runtime.embedded.ready",std::to_string(size));
    {std::error_code ec;if(fs::file_size(final,ec)==size&&!ec){std::ifstream in(final,std::ios::binary);std::vector<uint8_t> existing(size);in.read(reinterpret_cast<char*>(existing.data()),std::streamsize(size));if(in&&nx2link::digest256(existing.data(),existing.size())==nx2link::digest256(begin,size))return;}}
    {std::ofstream out(temp,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(begin),std::streamsize(size));out.close();if(!out)throw std::runtime_error(nx2link::tr("Não foi possível gravar o carregador no SD","Could not write the loader to the SD card","No se pudo escribir el cargador en la SD"));}
    nlauncher::launch_trace("runtime.file.written");
    bool previous=fs::exists(final);
    if(previous){fs::remove(old);fs::rename(final,old);}
    try{fs::rename(temp,final);}catch(...){if(previous)fs::rename(old,final);throw;}
    if(previous)fs::remove(old);
    nlauncher::launch_trace("runtime.install.ready",name);
}
void install_runtime(){install_embedded_nro("flufinx2-game.nro",nl_runtime_begin,nl_runtime_end);}
void install_sw1_runtime(){install_embedded_nro("flufinx2-sw1.nro",nl_runtime_sw1_begin,nl_runtime_sw1_end);}
struct Job {
    Thread thread{};std::mutex lock;std::atomic<bool> done{},cancel{};
    nlauncher::Request request;std::string message,result;bool success{};nx2link::UiLang lang{nx2link::UiLang::Pt};std::atomic<float> fraction{-1};
    nx2link::Sw1ExtractInfo sw1_info{};std::string sw1_home,sw1_data,sw1_saves,sw1_name,sw1_aoc;
    std::string sw1_direct_target,sw1_direct_keys,sw1_direct_compat,sw1_direct_update;
    void status(std::string s){std::lock_guard<std::mutex> guard(lock);message=std::move(s);}
    const char* tr(const char* pt,const char* en,const char* es)const{return nx2link::tr_for(lang,pt,en,es);}
};
struct MtpSession {
    Thread thread{};
    volatile int stop{};
    std::atomic<bool> done{};
    bool background{};
    bool was_connected{};
    bool auto_closing{};
    uint64_t disconnected_since_ms{};
    uint64_t sd_free{};
    uint64_t sd_total{};
    uint64_t sd_checked_ms{};
};
bool usb_vbus_present(bool psm_ok){
    if(!psm_ok)return false;
    PsmChargerType ct=PsmChargerType_Unconnected;
    if(R_FAILED(psmGetChargerType(&ct)))return false;
    return ct!=PsmChargerType_Unconnected;
}
void refresh_mtp_sd(MtpSession& sess,bool force){
    const uint64_t now=mtp_status_now_ms();
    if(!force&&sess.sd_checked_ms&&now-sess.sd_checked_ms<3000)return;
    sess.sd_checked_ms=now;
    struct statvfs v{};
    if(statvfs("sdmc:/",&v)==0){
        sess.sd_total=static_cast<uint64_t>(v.f_blocks)*static_cast<uint64_t>(v.f_frsize);
        sess.sd_free=static_cast<uint64_t>(v.f_bavail)*static_cast<uint64_t>(v.f_frsize);
    }
}
void mtp_worker(void* arg){
    auto& sess=*static_cast<MtpSession*>(arg);
    tp_set_stop_flag(&sess.stop);
    tp_set_serial("NLAUNCHER01");
    if(tp_init()!=TP_OK){
        mtp_status_set_error("usb:ds failed at %s (0x%08X)",tp_last_step(),static_cast<unsigned>(tp_last_result()));
        sess.done.store(true);
        return;
    }
    mtp_config_t cfg{};
    cfg.root_path="sdmc:";
    cfg.storage_desc="SD Card";
    cfg.manufacturer="Nintendo";
    cfg.model="Switch 2";
    cfg.friendly_name="Nintendo Switch 2";
    cfg.version=NX2LINK_VERSION;
    cfg.serial="NLAUNCHER01";
    cfg.stop=&sess.stop;
    if(!mtp_init(&cfg)){
        mtp_status_set_error("Could not allocate USB MTP buffers (out of memory)");
        tp_exit();
        sess.done.store(true);
        return;
    }
    mtp_run();
    mtp_exit();
    tp_exit();
    sess.done.store(true);
}
nlauncher::MtpView build_mtp_view(MtpSession& sess){
    mtp_status_t st{};
    mtp_status_snapshot(&st);
    if(st.state!=MTP_ST_TRANSFER)refresh_mtp_sd(sess,false);
    nlauncher::MtpView v{};
    switch(st.state){
        case MTP_ST_STARTING:      v.state=nlauncher::MtpView::State::Starting; break;
        case MTP_ST_WAITING_CABLE: v.state=nlauncher::MtpView::State::WaitingCable; break;
        case MTP_ST_CONNECTED:     v.state=nlauncher::MtpView::State::Connected; break;
        case MTP_ST_SESSION:       v.state=nlauncher::MtpView::State::Session; break;
        case MTP_ST_TRANSFER:      v.state=nlauncher::MtpView::State::Transfer; break;
        case MTP_ST_ERROR:         v.state=nlauncher::MtpView::State::Error; break;
    }
    switch(st.dir){
        case MTP_DIR_NONE:      v.dir=nlauncher::MtpView::Dir::None; break;
        case MTP_DIR_TO_PC:     v.dir=nlauncher::MtpView::Dir::ToPc; break;
        case MTP_DIR_TO_SWITCH: v.dir=nlauncher::MtpView::Dir::ToSwitch; break;
        case MTP_DIR_COPY:      v.dir=nlauncher::MtpView::Dir::Copy; break;
    }
    v.usb_mps=st.usb_speed_mps;
    v.error=st.error;
    v.filename=st.name;
    v.done=st.done;
    v.total=st.total;
    if(st.state==MTP_ST_TRANSFER&&st.done>0){
        const uint64_t now=mtp_status_now_ms();
        const uint64_t elapsed=now>st.start_ms?now-st.start_ms:0;
        if(elapsed>=200)v.speed_mib_s=(double(st.done)/(1024.0*1024.0))/(double(elapsed)/1000.0);
    }
    v.bytes_to_switch=st.bytes_to_switch;
    v.bytes_to_pc=st.bytes_to_pc;
    v.files_to_switch=st.files_to_switch;
    v.files_to_pc=st.files_to_pc;
    v.sd_free=sess.sd_free;
    v.sd_total=sess.sd_total;
    const uint32_t first=st.log_head>MTP_STATUS_LOG_LINES?st.log_head-MTP_STATUS_LOG_LINES:0;
    for(uint32_t i=first;i<st.log_head;++i){
        const char* line=st.log[i%MTP_STATUS_LOG_LINES];
        if(line[0])v.logs.emplace_back(line);
    }
    return v;
}
// The game's DLC packages extracted into <its folder>/aoc: each one's data as a folder of parts, served to the game from the
// card by the service stand-in; nothing is installed on the console. Of several packages of one DLC, the newest (its content
// meta's version; when equal, the one already extracted). One that can't be used (another game's, compressed, unreadable) is
// left out and named in the note returned; the game still starts.
std::string extract_dlcs(Job& job,const nx2link::KeySet& keys,const std::string& tid,const std::vector<std::string>& dlcs){
    const uint64_t app=std::strtoull(tid.c_str(),nullptr,16);
    job.sw1_aoc=job.sw1_data+"/aoc";
    const auto name_of=[](const std::string& p){const auto at=p.find_last_of('/');return at==std::string::npos?p:p.substr(at+1);};
    const auto canceled=[&]{
        if(job.cancel.load())throw std::runtime_error(job.tr("Extração cancelada. O arquivo original foi preservado.","Extraction canceled. The original file was preserved.","Extracción cancelada. Se conservó el archivo original."));
    };
    const auto extracted_nca=[&](uint32_t index){
        char name[8];std::snprintf(name,sizeof name,"%04x",unsigned(index));
        std::ifstream ok(std::filesystem::u8path(job.sw1_aoc+"/"+name+"/.ok"),std::ios::binary);
        std::string line;std::getline(ok,line);
        return line.rfind("nca=",0)==0?line.substr(4):std::string{};
    };
    struct Pick{std::string path;nx2link::AocIdentity id;};
    std::map<uint32_t,Pick> chosen;
    std::string notes;
    for(const auto& dlc:dlcs){
        canceled();
        job.status(std::string(job.tr("Lendo DLC","Reading DLC","Leyendo DLC"))+" ("+name_of(dlc)+")");
        nx2link::AocIdentity id;std::string err;
        try{
            const nx2link::Input in{std::filesystem::u8path(Flow::OnCard(dlc))};
            if(!nx2link::read_aoc_identity(in,keys,app,id,err)){notes+="\nDLC "+name_of(dlc)+": "+err;continue;}
        }catch(const std::exception& e){notes+="\nDLC "+name_of(dlc)+": "+e.what();continue;}
        const auto it=chosen.find(id.index);
        if(it==chosen.end()){chosen.emplace(id.index,Pick{dlc,id});continue;}
        const bool newer=id.version>it->second.id.version||
                         (id.version==it->second.id.version&&id.nca!=it->second.id.nca&&extracted_nca(id.index)==id.nca);
        if(newer)it->second=Pick{dlc,id};
    }
    for(const auto& [index,pick]:chosen){
        canceled();
        const std::string dname=name_of(pick.path);
        uint32_t got=0;std::string derr;
        const nx2link::Input din{std::filesystem::u8path(Flow::OnCard(pick.path))};
        if(!nx2link::extract_aoc_for_layered(din,keys,std::filesystem::u8path(job.sw1_aoc),app,got,
            [&](const std::string& step,double frac){canceled();job.status(step+" ("+dname+")");job.fraction.store(float(frac));},derr))
            notes+="\nDLC "+dname+": "+derr;
    }
    return notes.empty()?notes:std::string(job.tr("\n\nDLC deixado de fora:","\n\nDLC left out:","\n\nDLC omitido:"))+notes;
}
void work(void* arg){
    auto& job=*static_cast<Job*>(arg);
    FILE* log=nullptr;
    try{
        const bool launching=job.request.action==nlauncher::Action::Launch||job.request.action==nlauncher::Action::LaunchSw1Direct;
        if(launching)nlauncher::launch_trace("worker.started");
        std::filesystem::create_directories("sdmc:/switch/flufinx2/logs");
        log=std::fopen("sdmc:/switch/flufinx2/logs/menu-operation.log","wb");
        if(job.request.action==nlauncher::Action::Probe){job.status(job.tr("Testando o carregador da sessão ativa…","Testing the active session loader…","Probando el cargador de la sesión activa…"));job.result=nx2link::run_loader_probe();}
        else if(job.request.action==nlauncher::Action::LaunchSw1Direct){
            if(lfs_in_place()){
                char rmsg[384]{};
                lfs_put_back(rmsg,sizeof rmsg);
            }
            if(!envHasNextLoad())throw std::runtime_error(job.tr("O modo Direct exige uma sessão homebrew com suporte a troca de aplicativo (envSetNextLoad).","Direct mode requires a homebrew session with application handoff (envSetNextLoad).","El modo Direct requiere una sesión homebrew compatible con cambio de aplicación (envSetNextLoad)."));
            if(job.request.path.empty()){
                if(job.request.id.empty())throw std::runtime_error(job.tr("Title ID indisponível para jogo extraído.","Title ID unavailable for extracted game.","Title ID no disponible para el juego extraído."));
                job.sw1_direct_target="sdmc:/switch/flufinx2/"+job.request.id+"/game";
                nx2link::Sw1ExtractInfo ex{};
                if(!nx2link::read_extracted_sw1_info(std::filesystem::u8path(job.sw1_direct_target),ex))
                    throw std::runtime_error(job.tr("Pasta extraída do jogo não encontrada ou incompleta.","Extracted game folder missing or incomplete.","Carpeta extraída del juego no encontrada o incompleta."));
                if(ex.kind==4)throw std::runtime_error(job.tr("Jogos Switch 1 de 32 bits exigem LayeredFS.","32-bit Switch 1 games require LayeredFS.","Los juegos de Switch 1 de 32 bits requieren LayeredFS."));
            }else{
                const auto ck=nx2link::detect_container_kind(job.request.path);
                if(ck==nx2link::ContainerKind::Nsz)
                    throw std::runtime_error(job.tr("Switch 1 Direct não lê arquivos .nsz diretamente. Use LayeredFS ou um .nsp/.xci.","Switch 1 Direct cannot read .nsz archives in place. Use LayeredFS or an .nsp/.xci.","Switch 1 Direct no lee archivos .nsz directamente. Usa LayeredFS o un .nsp/.xci."));
                if(ck!=nx2link::ContainerKind::Nsp&&ck!=nx2link::ContainerKind::Xci)
                    throw std::runtime_error(job.tr("Switch 1 Direct suporta apenas .nsp, .xci ou pasta extraída.","Switch 1 Direct supports only .nsp, .xci, or extracted folders.","Switch 1 Direct solo admite .nsp, .xci o carpeta extraída."));
                job.status(job.tr("Verificando prod.keys e arquivo do jogo…","Checking prod.keys and game archive…","Verificando prod.keys y archivo del juego…"));
                nx2link::KeySet keys;std::string kpath,kerr;
                if(!nx2link::load_default_prod_keys("sdmc:",keys,kpath,kerr))throw std::runtime_error(kerr);
                job.sw1_direct_keys=kpath;
                job.sw1_direct_target=Flow::OnCard(job.request.path);
                nx2link::Input input{std::filesystem::u8path(job.sw1_direct_target)};
                nx2link::Sw1Metadata meta;std::string merr;
                if(!nx2link::read_sw1_metadata(input,keys,meta,merr))throw std::runtime_error(merr.empty()?job.tr("Não foi possível ler os metadados Switch 1","Could not read Switch 1 metadata","No se pudieron leer los metadatos de Switch 1"):merr);
                if(meta.is_update||meta.is_dlc)throw std::runtime_error(job.tr("Selecione o jogo base, não um update ou DLC.","Select the base game, not an update or DLC.","Selecciona el juego base, no una actualización o DLC."));
                if(!job.request.updates_off&&!job.request.update_path.empty()){
                    const auto uck=nx2link::detect_container_kind(job.request.update_path);
                    if(uck==nx2link::ContainerKind::Nsz)
                        throw std::runtime_error(job.tr("Update em formato .nsz exige LayeredFS. Desative o update em Y → Opções ou use LayeredFS.",".nsz updates require LayeredFS. Disable the update in Y -> Options or use LayeredFS.","Las actualizaciones .nsz requieren LayeredFS. Desactiva la actualización en Y → Opciones o usa LayeredFS."));
                    if(uck==nx2link::ContainerKind::Nsp||uck==nx2link::ContainerKind::Xci){
                        nx2link::Input uin{std::filesystem::u8path(Flow::OnCard(job.request.update_path))};
                        nx2link::Sw1Metadata um;std::string ue;
                        if(nx2link::read_sw1_metadata(uin,keys,um,ue)&&um.is_update)job.sw1_direct_update=Flow::OnCard(job.request.update_path);
                    }
                }
            }
            if(job.cancel.load())throw std::runtime_error(job.tr("Operação cancelada.","Operation canceled.","Operación cancelada."));
            job.status(job.tr("Verificando módulos de compatibilidade Switch 1 (compat0..2)…","Checking Switch 1 compatibility modules (compat0..2)…","Verificando módulos de compatibilidad Switch 1 (compat0..2)…"));
            std::string cerr;
            if(!nx2link::ensure_compat_modules("sdmc:",job.sw1_direct_compat,
                [&](const std::string& step,double frac){
                    if(job.cancel.load())throw std::runtime_error(job.tr("Operação cancelada.","Operation canceled.","Operación cancelada."));
                    job.status(step);job.fraction.store(float(frac));
                },cerr,job.lang==nx2link::UiLang::En))throw std::runtime_error(cerr);
            if(job.cancel.load())throw std::runtime_error(job.tr("Operação cancelada.","Operation canceled.","Operación cancelada."));
            job.status(job.tr("Preparando carregador Switch 1 Direct…","Preparing Switch 1 Direct loader…","Preparando cargador Switch 1 Direct…"));
            install_sw1_runtime();
            job.result=job.tr("Pronto para iniciar em Switch 1 Direct.","Ready to launch in Switch 1 Direct.","Listo para iniciar en Switch 1 Direct.");
        }
        else if(job.request.action==nlauncher::Action::LaunchSw1||
                (job.request.action==nlauncher::Action::Prepare&&(job.request.path.empty()||
                 nx2link::detect_container_kind(job.request.path)!=nx2link::ContainerKind::Nup||
                 (job.request.id.size()>=2&&job.request.id[0]=='0'&&job.request.id[1]=='1')||
                 (!job.request.id.empty()&&Flow::ReadSettings(std::string(Flow::kHome)+"/"+job.request.id+"/game.cfg")["force_lfs"]=="1")))){
            if(lfs_in_place()){
                char rmsg[384]{};
                lfs_put_back(rmsg,sizeof rmsg);
            }
            const bool launch_after=job.request.action==nlauncher::Action::LaunchSw1;
            if(launch_after){
                job.status(job.tr("Verificando LayeredFS do kaiHEN…","Checking kaiHEN LayeredFS…","Verificando LayeredFS de kaiHEN…"));
                LfsSupport lfs{};lfs_support(&lfs);
                if(!lfs.usable)throw std::runtime_error(lfs.why[0]?lfs.why:job.tr("kaiHEN LayeredFS indisponível (atualize para 20261128.1+)","kaiHEN LayeredFS unavailable (update to 20261128.1+)","kaiHEN LayeredFS no disponible (actualiza a 20261128.1+)"));
            }
            std::string tid=job.request.id;
            std::string dlc_notes;
            if(job.request.path.empty()){
                if(tid.empty())throw std::runtime_error(job.tr("Title ID indisponível para jogo extraído","Title ID unavailable for extracted game","Title ID no disponible para el juego extraído"));
                job.sw1_data="sdmc:/switch/flufinx2/"+tid;
                job.sw1_home=job.sw1_data+"/game";
                job.sw1_saves=job.sw1_data+"/lfs-save";
                job.sw1_name=job.request.title.empty()?tid:job.request.title;
                if(!nx2link::read_extracted_sw1_info(std::filesystem::u8path(job.sw1_home),job.sw1_info))
                    throw std::runtime_error(job.tr("Pasta extraída do jogo não encontrada ou incompleta.","Extracted game folder missing or incomplete.","Carpeta extraída del juego no encontrada o incompleta."));
                if(!job.request.dlc_off&&!job.request.dlc_paths.empty()){  // (its DLC packages still on the card)
                    nx2link::KeySet keys;std::string kpath,kerr;
                    if(!nx2link::load_default_prod_keys("sdmc:",keys,kpath,kerr))throw std::runtime_error(kerr);
                    dlc_notes=extract_dlcs(job,keys,tid,job.request.dlc_paths);
                }
            }else if(nx2link::detect_container_kind(job.request.path)==nx2link::ContainerKind::Nup){
                nx2link::Input input{std::filesystem::u8path(Flow::OnCard(job.request.path))};
                if(tid.empty()){
                    auto inv=nx2link::inspect(input);
                    uint64_t btid=0;
                    auto rank=[](uint64_t t){return (uint32_t((t>>56)==0x04)<<4)|(t?uint32_t(t&0xFu):0u);};
                    for(const auto& p:inv.packages)if(p.kind==0&&p.title){if(!btid||rank(p.title)>rank(btid))btid=p.title;}
                    if(!btid)for(const auto& p:inv.packages)if(p.kind==1&&p.title){if(!btid||rank(p.title)>rank(btid))btid=p.title;}
                    if(!btid)throw std::runtime_error(job.tr("Title ID indisponível no NUP","Title ID unavailable in NUP","Title ID no disponible en el NUP"));
                    char hex[20];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(btid));tid=hex;
                }
                job.sw1_data="sdmc:/switch/flufinx2/"+tid;
                job.sw1_home=job.sw1_data+"/game";
                job.sw1_saves=job.sw1_data+"/lfs-save";
                job.sw1_name=job.request.title.empty()?tid:job.request.title;
                std::string eerr;
                if(!nx2link::extract_nup_for_layered(input,std::filesystem::u8path(job.sw1_home),job.sw1_info,
                    [&](const std::string& step,double frac){
                        if(job.cancel.load())throw std::runtime_error(job.tr("Extração cancelada. O arquivo original foi preservado.","Extraction canceled. The original file was preserved.","Extracción cancelada. Se conservó el archivo original."));
                        job.status(step);job.fraction.store(float(frac));
                    },eerr,!launch_after))throw std::runtime_error(eerr);
            }else{
                nx2link::KeySet keys;std::string kpath,kerr;
                if(!nx2link::load_default_prod_keys("sdmc:",keys,kpath,kerr))throw std::runtime_error(kerr);
                nx2link::Input input{std::filesystem::u8path(Flow::OnCard(job.request.path))};
                if(tid.empty()){
                    nx2link::Sw1Metadata meta;std::string merr;
                    if(!nx2link::read_sw1_metadata(input,keys,meta,merr)||meta.base_title_id==0)throw std::runtime_error(merr.empty()?job.tr("Title ID indisponível","Title ID unavailable","Title ID no disponible"):merr);
                    char hex[20];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(meta.base_title_id));tid=hex;
                }
                job.sw1_data="sdmc:/switch/flufinx2/"+tid;
                job.sw1_home=job.sw1_data+"/game";
                job.sw1_saves=job.sw1_data+"/lfs-save";
                job.sw1_name=job.request.title.empty()?tid:job.request.title;
                std::unique_ptr<nx2link::Input> upd_in;
                std::vector<std::string> dlcs=job.request.dlc_paths;
                if(!job.request.update_path.empty()){
                    auto in=std::make_unique<nx2link::Input>(std::filesystem::u8path(Flow::OnCard(job.request.update_path)));
                    nx2link::Sw1Metadata um;std::string ue;
                    // (a DLC chosen as the update, as before the picker told them apart: extracted as DLC)
                    if(nx2link::read_sw1_metadata(*in,keys,um,ue)&&um.is_dlc){
                        if(std::find(dlcs.begin(),dlcs.end(),job.request.update_path)==dlcs.end())dlcs.push_back(job.request.update_path);
                    }else upd_in=std::move(in);
                }
                std::string eerr;
                if(!nx2link::extract_sw1_for_layered(input,keys,std::filesystem::u8path(job.sw1_home),job.sw1_info,
                    [&](const std::string& step,double frac){
                        if(job.cancel.load())throw std::runtime_error(job.tr("Extração cancelada. O arquivo original foi preservado.","Extraction canceled. The original file was preserved.","Extracción cancelada. Se conservó el archivo original."));
                        job.status(step);job.fraction.store(float(frac));
                    },eerr,upd_in.get(),!launch_after))throw std::runtime_error(eerr);
                if(!job.request.dlc_off)dlc_notes=extract_dlcs(job,keys,tid,dlcs);
            }
            job.result=std::string(launch_after
                ?job.tr("Jogo pronto para iniciar via LayeredFS.","Game ready to launch via LayeredFS.","Juego listo para iniciar con LayeredFS.")
                :job.tr("Jogo extraído e pronto! Você já pode iniciar ou excluir o arquivo original em Y → Opções.","Game extracted and ready! You can now play or delete the original file in Y → Options.","¡Juego extraído y listo! Ya puedes iniciar o eliminar el archivo original en Y → Opciones."))+dlc_notes;
        }
        else{
            nx2link::Input input{std::filesystem::u8path(Flow::OnCard(job.request.path))};
            if(job.request.action==nlauncher::Action::Prepare||job.request.action==nlauncher::Action::Launch){
                if(launching)nlauncher::launch_trace("program.begin");
                auto n=nx2link::prepare_program(input,[&](const std::string& line){
                    if(log){std::fprintf(log,"%s\n",line.c_str());std::fflush(log);}
                    if(launching)nlauncher::launch_trace("program.step",line);
                    if(job.cancel.load())throw std::runtime_error(job.tr("Operação cancelada. O NUP original foi preservado.","Operation canceled. The original NUP was preserved.","Operación cancelada. Se conservó el NUP original."));
                    if(line.rfind("Preparing ",0)==0){
                        const auto sp=line.find(' ',10);
                        const std::string mod=sp==std::string::npos?line.substr(10):line.substr(10,sp-10);
                        job.status(std::string(job.tr("Verificando módulo ","Verifying module ","Verificando módulo "))+mod+"…");
                    }else if(line.rfind("PASS ",0)==0){
                        job.status(job.tr("Módulos verificados.","Modules verified.","Módulos verificados."));
                    }else if(line.rfind("release.",0)!=0&&line.rfind("module=",0)!=0&&line.rfind("program ",0)!=0){
                        job.status(line);
                    }
                });
                if(launching)nlauncher::launch_trace("program.ready");
                if(launching)nlauncher::launch_trace("cache.begin");
                auto cached=nx2link::prepare_cache(input,"sdmc:/switch/flufinx2/content",[&](const std::string& message,double value){
                    if(job.cancel.load())throw std::runtime_error(job.tr("Preparação cancelada. O NUP original foi preservado.","Preparation canceled. The original NUP was preserved.","Preparación cancelada. Se conservó el NUP original."));
                    job.status(message);job.fraction.store(float(value));
                });
                if(launching)nlauncher::launch_trace("cache.ready",std::to_string(cached));
                if(job.cancel.load())throw std::runtime_error(job.tr("Preparação cancelada antes de iniciar o jogo. Cache verificado preservado.","Preparation canceled before launching the game. Verified cache preserved.","Preparación cancelada antes de iniciar el juego. Se conservó la caché verificada."));
                if(!job.request.id.empty()&&job.request.id.size()>=2&&job.request.id[0]=='0'&&job.request.id[1]=='4'){
                    const std::string cfg_path=std::string(Flow::kHome)+"/"+job.request.id+"/game.cfg";
                    auto gcfg=Flow::ReadSettings(cfg_path);
                    if(gcfg["sw2_mode"]!="direct"||gcfg.count("force_lfs")){
                        gcfg["sw2_mode"]="direct";
                        gcfg.erase("force_lfs");
                        Flow::WriteSettings(cfg_path,gcfg);
                    }
                }
                if(job.request.action==nlauncher::Action::Launch)install_runtime();
                job.result=std::string(job.tr("Programa preparado: ","Program prepared: ","Programa preparado: "))+std::to_string(n)+job.tr(" módulos.\nCache: "," modules.\nCache: "," módulos.\nCaché: ")+std::to_string(cached)+job.tr(" arquivos grandes verificados."," large files verified."," archivos grandes verificados.");
            }else{auto info=nx2link::inspect(input);job.result=std::string(job.tr("Índice SHA-256 válido.\n","Valid SHA-256 index.\n","Índice SHA-256 válido.\n"))+std::to_string(input.parts().size())+job.tr(" partes · "," parts · "," partes · ")+std::to_string(info.packages.size())+job.tr(" pacotes · "," packages · "," paquetes · ")+std::to_string(info.files)+job.tr(" arquivos.\nO conteúdo de cada arquivo ainda não foi verificado."," files.\nIndividual file contents have not been verified yet."," archivos.\nEl contenido de cada archivo aún no se ha verificado.");}
        }
        job.success=true;
    }catch(const std::exception& e){job.result=e.what();if(job.request.action==nlauncher::Action::Launch||job.request.action==nlauncher::Action::LaunchSw1Direct)nlauncher::launch_trace("worker.error",job.result);}
    if(log){std::fprintf(log,"%s\n",job.result.c_str());std::fclose(log);}
    if(job.request.action==nlauncher::Action::Launch||job.request.action==nlauncher::Action::LaunchSw1Direct)nlauncher::launch_trace("worker.finished",job.success?"success":"failed");
    job.done.store(true);
}
enum class PresentResult { Ok, TimedOut, Error };
struct SwizzleWorker {
    struct Lane {
        Thread thread{};
        Mutex lock{};
        CondVar cv_work{};
        CondVar cv_done{};
        bool started{};
        bool quit{};
        bool pending{};
        const u32* src{};
        u8* dst{};
        u32 w{},h{},by_begin{},by_end{};
        std::size_t flush_off{},flush_len{};

        static void entry(void* arg){
            auto& self=*static_cast<Lane*>(arg);
            mutexLock(&self.lock);
            while(!self.quit){
                while(!self.pending&&!self.quit)condvarWait(&self.cv_work,&self.lock);
                if(self.quit)break;
                const u32* s=self.src;u8* d=self.dst;
                const u32 w=self.w,h=self.h,b0=self.by_begin,b1=self.by_end;
                const std::size_t fo=self.flush_off,fl=self.flush_len;
                mutexUnlock(&self.lock);
                nx2link::swizzle_rgba8_to_turing_gob_band(s,d,w,h,b0,b1);
                if(fl>0)armDCacheFlush(d+fo,fl);
                mutexLock(&self.lock);
                self.pending=false;
                condvarWakeOne(&self.cv_done);
            }
            mutexUnlock(&self.lock);
        }
        void start_on(int core_id){
            if(started)return;
            mutexInit(&lock);condvarInit(&cv_work);condvarInit(&cv_done);
            if(R_SUCCEEDED(threadCreate(&thread,entry,this,nullptr,0x10000,0x2b,core_id))){
                if(R_SUCCEEDED(threadStart(&thread)))started=true;
                else threadClose(&thread);
            }
        }
        void stop(){
            if(!started)return;
            mutexLock(&lock);
            quit=true;
            condvarWakeOne(&cv_work);
            mutexUnlock(&lock);
            threadWaitForExit(&thread);
            threadClose(&thread);
            started=false;
        }
    };
    Lane lanes[2]{};
    bool tried_init{};

    void ensure_started(){
        if(tried_init)return;
        tried_init=true;
        const int cur=static_cast<int>(svcGetCurrentProcessorNumber());
        lanes[0].start_on((cur+1)%3);
        lanes[1].start_on((cur+2)%3);
    }
    void stop(){
        lanes[0].stop();
        lanes[1].stop();
    }
    void dispatch_and_join(const u32* s,u8* d,u32 width,u32 height,std::size_t fb_size){
        const u32 blocks_x=width>>4;
        const u32 blocks_y=((height>>3)+15u)>>4;
        if(height>1080&&blocks_y>=3){
            ensure_started();
            Lane* active[2]{};
            int n_help=0;
            for(int i=0;i<2;++i)if(lanes[i].started)active[n_help++]=&lanes[i];
            if(n_help>0){
                const int parts=1+n_help;
                u32 cuts[4]{};
                cuts[0]=0;
                for(int p=1;p<parts;++p)cuts[p]=(blocks_y*static_cast<u32>(p))/static_cast<u32>(parts);
                cuts[parts]=blocks_y;
                const std::size_t band_stride=static_cast<std::size_t>(blocks_x)*8192u;
                for(int i=0;i<n_help;++i){
                    const u32 b0=cuts[i+1],b1=cuts[i+2];
                    const std::size_t off0=std::min(static_cast<std::size_t>(b0)*band_stride,fb_size);
                    const std::size_t off1=(i+1==n_help)?fb_size:std::min(static_cast<std::size_t>(b1)*band_stride,fb_size);
                    auto* ln=active[i];
                    mutexLock(&ln->lock);
                    ln->src=s;ln->dst=d;ln->w=width;ln->h=height;ln->by_begin=b0;ln->by_end=b1;
                    ln->flush_off=off0;ln->flush_len=off1>off0?(off1-off0):0u;
                    ln->pending=true;
                    condvarWakeOne(&ln->cv_work);
                    mutexUnlock(&ln->lock);
                }
                const std::size_t main_len=std::min(static_cast<std::size_t>(cuts[1])*band_stride,fb_size);
                nx2link::swizzle_rgba8_to_turing_gob_band(s,d,width,height,0,cuts[1]);
                if(main_len>0)armDCacheFlush(d,main_len);
                for(int i=0;i<n_help;++i){
                    auto* ln=active[i];
                    mutexLock(&ln->lock);
                    while(ln->pending)condvarWait(&ln->cv_done,&ln->lock);
                    mutexUnlock(&ln->lock);
                }
                return;
            }
        }
        nx2link::swizzle_rgba8_to_turing_gob_band(s,d,width,height,0,blocks_y);
        armDCacheFlush(d,fb_size);
    }
};
PresentResult present(Framebuffer& fb,SwitchFrontend::Ui::Canvas& c,SwizzleWorker& swizzler){
    u32 pitch=0;void* pixels=nullptr;
    CpuWindow* window=cpuwinGet(fb.win);
    const Result rc=nx2link::acquire_cpu_frame(fb,pitch,pixels,[&](u32 slot)->Result {
        return window?cpuwinWaitImage(window,slot):MAKERESULT(Module_Libnx,LibnxError_NotInitialized);
    });
    if(R_FAILED(rc)){
        static unsigned said=0;
        if(said++<8)nlauncher::launch_trace("display.acquire.failed",std::to_string(rc));
        // Keep the pending image untouched. The event/job loop gets control again,
        // so preparation, cancellation and handoff can progress despite a late frame.
        return rc==KERNELRESULT(TimedOut)?PresentResult::TimedOut:PresentResult::Error;
    }
    const u32 w=static_cast<u32>(c.Width()),h=static_cast<u32>(c.Height());
    const std::size_t need=nx2link::turing_gob_required_bytes(w,h);
    const bool fast_gob=window&&fb.buf&&fb.win&&need>0&&fb.fb_size>=need&&
                        w==fb.win->width&&h==fb.win->height;
    if(fast_gob){
        auto* slot_buf=static_cast<u8*>(fb.buf)+static_cast<std::size_t>(fb.win->cur_slot)*fb.fb_size;
        swizzler.dispatch_and_join(c.Data(),slot_buf,w,h,fb.fb_size);
        const Result prc=cpuwinPresentImage(window,static_cast<u32>(fb.win->cur_slot));
        if(R_FAILED(prc)){
            static unsigned psaid=0;
            if(psaid++<8)nlauncher::launch_trace("display.present.failed",std::to_string(prc));
            return PresentResult::Error;
        }
        return PresentResult::Ok;
    }
    auto* out=static_cast<u8*>(pixels);
    const std::size_t row_bytes=static_cast<std::size_t>(c.Width())*4;
    if(pitch==row_bytes){
        std::memcpy(out,c.Data(),row_bytes*static_cast<std::size_t>(c.Height()));
    }else{
        for(int y=0;y<c.Height();++y)
            std::memcpy(out+static_cast<std::size_t>(y)*pitch,c.Data()+static_cast<std::size_t>(y)*c.Width(),row_bytes);
    }
    framebufferEnd(&fb);return PresentResult::Ok;
}
bool open_framebuffer(Framebuffer& fb,NWindow* win,u32 want_w,u32 want_h,u32& out_w,u32& out_h){
    auto try_size=[&](u32 w,u32 h)->bool{
        fb={};
        if(R_FAILED(framebufferCreate(&fb,win,w,h,PIXEL_FORMAT_RGBA_8888,2)))return false;
        if(R_FAILED(framebufferMakeLinear(&fb))){framebufferClose(&fb);return false;}
        out_w=w;out_h=h;return true;
    };
    if(try_size(want_w,want_h))return true;
    if((want_w>1920||want_h>1080)&&try_size(1920,1080))return true;
    if((want_w!=1280||want_h!=720)&&try_size(1280,720))return true;
    return false;
}
}
int main(int argc,char** argv){
    using namespace nlauncher;
    padConfigureInput(1,HidNpadStyleSet_NpadStandard);PadState pad;padInitializeDefault(&pad);
    hidSetTouchScreenOutputRanges(1280,720);
    hidInitializeTouchScreen();
    const bool psm_ok=R_SUCCEEDED(psmInitialize());
    NWindow* win=nwindowGetDefault();
    nwindowSetModeDimensions(win,0,0,0,0);
    auto desired_size=[&](u32& w,u32& h){
        w=0;h=0;
        if(R_FAILED(nwindowGetDimensions(win,&w,&h))||w<640||h<360||w>3840||h>2160){w=1920;h=1080;}
    };
    u32 target_w=0,target_h=0,fb_w=0,fb_h=0;
    desired_size(target_w,target_h);
    Framebuffer fb{};
    if(!open_framebuffer(fb,win,target_w,target_h,fb_w,fb_h)){if(psm_ok)psmExit();return 1;}
    Flow::SetCardRoot("sdmc:");auto canvas=std::make_unique<SwitchFrontend::Ui::Canvas>();canvas->Resize(int(fb_w),int(fb_h));
    Menu menu;std::unique_ptr<Job> job;std::unique_ptr<MtpSession> mtp;SwizzleWorker swizzler;
    int redraw_frames=2;uint64_t last_bg_draw_ms=0;
    bool mtp_dismissed_until_unplug=false,mtp_bg_failed=false,prev_auto_mtp=true;
    bool keep_awake=false;
    uint64_t keep_awake_ping_ms=0;
    auto set_keep_awake=[&](bool on){
        if(on!=keep_awake){
            appletSetAutoSleepDisabled(on);
            appletSetMediaPlaybackState(on);
            keep_awake=on;
            if(on){
                appletReportUserIsActive();
                keep_awake_ping_ms=mtp_status_now_ms();
            }
        }else if(on){
            const uint64_t now=mtp_status_now_ms();
            if(now-keep_awake_ping_ms>=30000){
                appletReportUserIsActive();
                keep_awake_ping_ms=now;
            }
        }
    };
    std::string menu_path=argc>0&&argv&&argv[0]?argv[0]:Flow::OnCard(Flow::kMenuNro);
    bool startup_error=false;
    try{
        nx2link::set_ui_lang(nx2link::parse_ui_lang(Flow::ReadSettings(Flow::kMenuCfg)["language"]));
        auto migration=nx2link::migrate_layout("sdmc:/",menu_path);menu_path=migration.executable;
        if(lfs_in_place()){char rmsg[512]{};lfs_put_back(rmsg,sizeof rmsg);}
        menu.start();
        prev_auto_mtp=menu.auto_mtp_enabled();
    }
    catch(const std::exception& e){startup_error=true;menu.report(nx2link::tr("Dados preservados","Data preserved","Datos preservados"),std::string(e.what())+nx2link::tr(". Feche o aplicativo para organizar as pastas.",". Close the app to organize the folders.",". Cierra la aplicación para organizar las carpetas."));}
    bool leave=false;
    SystemStatus last_sys{};
    uint64_t last_sys_ms=0;
    auto refresh_system_status=[&](bool force)->bool{
        const uint64_t now=mtp_status_now_ms();
        if(!force&&last_sys_ms&&now-last_sys_ms<2000)return false;
        last_sys_ms=now;
        SystemStatus cur{};
        const std::time_t tt=std::time(nullptr);
        struct tm lt{};
        if(localtime_r(&tt,&lt)){cur.hour=lt.tm_hour;cur.minute=lt.tm_min;}
        if(psm_ok){
            u32 pct=0;
            if(R_SUCCEEDED(psmGetBatteryChargePercentage(&pct)))cur.battery=int(pct);
            PsmChargerType ct=PsmChargerType_Unconnected;
            if(R_SUCCEEDED(psmGetChargerType(&ct)))cur.charging=(ct!=PsmChargerType_Unconnected);
        }
        if(cur.hour!=last_sys.hour||cur.minute!=last_sys.minute||cur.battery!=last_sys.battery||cur.charging!=last_sys.charging){
            last_sys=cur;
            menu.set_system_status(cur);
            return true;
        }
        return false;
    };
    refresh_system_status(true);
    u64 prev_tick=armGetSystemTick();
    bool was_animating=false,prev_touch_down=false;
    while(appletMainLoop()){
        const u64 now_tick=armGetSystemTick();
        float dt=std::clamp(float(armTicksToNs(now_tick-prev_tick))/1e9f,0.001f,0.05f);
        prev_tick=now_tick;
        if(refresh_system_status(false))redraw_frames=std::max(redraw_frames,2);
        u32 want_w=0,want_h=0;
        desired_size(want_w,want_h);
        if(want_w!=target_w||want_h!=target_h){
            target_w=want_w;target_h=want_h;
            if(want_w!=fb_w||want_h!=fb_h){
                framebufferClose(&fb);
                if(!open_framebuffer(fb,win,want_w,want_h,fb_w,fb_h))break;
                canvas->Resize(int(fb_w),int(fb_h));
                menu.reset_font_cache();
                redraw_frames=2;
            }
        }
        padUpdate(&pad);auto bits=padGetButtonsDown(&pad);Keys k;
        k.a=bits&HidNpadButton_A;k.b=bits&HidNpadButton_B;k.x=bits&HidNpadButton_X;k.y=bits&HidNpadButton_Y;k.plus=bits&HidNpadButton_Plus;k.minus=bits&HidNpadButton_Minus;
        k.r=bits&HidNpadButton_R;k.l=bits&HidNpadButton_L;k.zl=bits&HidNpadButton_ZL;k.zr=bits&HidNpadButton_ZR;
        TouchInput touch{};
        HidTouchScreenState touch_st{};
        if(hidGetTouchScreenStates(&touch_st,1)>0&&touch_st.count>0){
            touch.down=true;
            touch.x=std::clamp(float(touch_st.touches[0].x),0.0f,1280.0f);
            touch.y=std::clamp(float(touch_st.touches[0].y),0.0f,720.0f);
        }
        const bool touch_event=touch.down||prev_touch_down;
        prev_touch_down=touch.down;
        if(startup_error){
            if(k.b||k.plus)break;
            if(redraw_frames>0||bits!=0){
                menu.draw(*canvas);
                const auto pr=present(fb,*canvas,swizzler);
                if(pr==PresentResult::Error)break;
                if(pr==PresentResult::Ok&&redraw_frames>0)--redraw_frames;
                else if(pr==PresentResult::TimedOut)redraw_frames=std::max(redraw_frames,1);
            }else{
                svcSleepThread(16'000'000LL);
            }
            continue;
        }
        k.up=bits&HidNpadButton_AnyUp;k.down=bits&HidNpadButton_AnyDown;k.left=bits&HidNpadButton_AnyLeft;k.right=bits&HidNpadButton_AnyRight;
        bool completed_job=false;
        if(job){
            if(k.b)job->cancel.store(true);
            if(job->done.load()){
                threadWaitForExit(&job->thread);threadClose(&job->thread);
                if(job->success&&job->cancel.load()&&(job->request.action==Action::Launch||job->request.action==Action::LaunchSw1Direct)){job->success=false;job->result=menu.tr("Preparação cancelada antes de iniciar o jogo. Cache verificado preservado.","Preparation canceled before launching the game. Verified cache preserved.","Preparación cancelada antes de iniciar el juego. Se conservó la caché verificada.");}
                if(job->success&&job->request.action==Action::LaunchSw1Direct){
                    const std::string loader="sdmc:/switch/flufinx2/.runtime/flufinx2-sw1.nro";
                    nx2link::Sw1DirectArgs dargs{};
                    dargs.loader=loader;
                    dargs.game_path=job->sw1_direct_target;
                    dargs.menu=menu_path;
                    dargs.keys_path=job->sw1_direct_keys;
                    dargs.update_path=job->sw1_direct_update;
                    dargs.compat_dir=job->sw1_direct_compat;
                    dargs.game_lang=menu.game_language_code();
                    std::string per_game_mode;
                    if(!job->request.id.empty()){
                        per_game_mode=Flow::ReadSettings(std::string(Flow::kHome)+"/"+job->request.id+"/game.cfg")["mode"];
                    }
                    dargs.console_mode=nx2link::resolve_sw1_console_mode(per_game_mode,menu.sw1_console_mode_code());
                    dargs.updates_off=job->request.updates_off;
                    dargs.dlc_off=job->request.dlc_off;
                    const std::string args=nx2link::format_sw1_direct_arguments(dargs);
                    launch_trace("handoff.sw1.begin",loader);
                    const auto next_rc=envSetNextLoad(loader.c_str(),args.c_str());
                    launch_trace("handoff.sw1.result",std::to_string(next_rc));
                    if(R_SUCCEEDED(next_rc))leave=true;
                    else{job->success=false;job->result=menu.tr("O hbmenu não aceitou iniciar o carregador Switch 1 Direct. Consulte os registros.","hbmenu refused to start the Switch 1 Direct loader. Check the logs.","hbmenu rechazó iniciar el cargador Switch 1 Direct. Consulta los registros.");}
                }
                if(job->success&&job->request.action==Action::Launch){
                    const auto loader=Flow::OnCard(Flow::kGameNro);
                    const std::string args=nx2link::launch_arguments(loader,Flow::OnCard(job->request.path),menu_path,job->request.memory.loader_mb,menu.game_language_code());
                    launch_trace("handoff.begin",loader);
                    const auto next_rc=envSetNextLoad(loader.c_str(),args.c_str());
                    launch_trace("handoff.result",std::to_string(next_rc));
                    if(R_SUCCEEDED(next_rc))leave=true;
                    else{job->success=false;job->result=menu.tr("O hbmenu não aceitou iniciar o carregador. Consulte os registros.","hbmenu refused to start the loader. Check the logs.","hbmenu rechazó iniciar el cargador. Consulta los registros.");}
                }
                if(job->success&&job->request.action==Action::LaunchSw1){
                    lfs_ensure_standin_nso();
                    lfs_set_allow_exploit_manual(menu.allow_exploit_manual()?1:0);
                    LfsGame lg{};
                    lg.home=job->sw1_home.c_str();
                    lg.data=job->sw1_data.c_str();
                    lg.saves=job->sw1_saves.c_str();
                    job->sw1_aoc=job->sw1_data+"/aoc";  // (the game's DLC on the card, if any: lfs_run looks)
                    lg.aoc=job->sw1_aoc.c_str();
                    lg.aoc_off=job->request.dlc_off?1:0;
                    lg.mods=nullptr;
                    lg.name=job->sw1_name.c_str();
                    lg.title=job->sw1_info.title_id;
                    lg.kind=job->sw1_info.kind;
                    lg.aspace=job->sw1_info.aspace;
                    lg.save=job->sw1_info.save_size;
                    lg.journal=job->sw1_info.journal_size;
                    lg.mode=0;lg.chosen=0;lg.self=0;lg.warned=1;lg.bits_ok=1;
                    lg.whole=1;lg.self_saves=nullptr;lg.card_save=0;lg.ngc=0;lg.standin=1;lg.sdsaves=1;lg.svc_ok=1;
                    std::string sw1_mods_base=job->sw1_data+"/mods";
                    std::string sw1_mods_arg;
                    bool mods_on=true;
                    std::string mods_enabled;
                    bool has_mods_enabled=false;
                    if(!job->request.id.empty()){
                        auto dcfg=Flow::ReadSettings(std::string(Flow::kHome)+"/"+job->request.id+"/game.cfg");
                        if(dcfg["donor_mode"]=="chosen"&&!dcfg["donor_id"].empty()){
                            lg.mode=3;
                            lg.chosen=std::strtoull(dcfg["donor_id"].c_str(),nullptr,16);
                        }
                        if(dcfg["standin"]=="0"){lg.standin=0;lg.sdsaves=0;}
                        else if(dcfg["sd_saves"]=="0")lg.sdsaves=0;
                        if(dcfg["mods"]=="0")mods_on=false;
                        if(dcfg.find("mods_enabled")!=dcfg.end()){
                            has_mods_enabled=true;
                            mods_enabled=dcfg["mods_enabled"];
                        }
                        if(!dcfg["gpu_mb"].empty()){
                            const unsigned long gm=std::strtoul(dcfg["gpu_mb"].c_str(),nullptr,10);
                            if(gm>=32&&gm<=512)lg.gpu_mb=static_cast<unsigned>(gm);
                        }
                    }
                    {
                        std::error_code mec;
                        if(has_mods_enabled){
                            if(mods_enabled!="NONE"&&!mods_enabled.empty()){
                                std::size_t pos=0;int added=0;
                                while(pos<=mods_enabled.size()&&added<8){
                                    const std::size_t bar=mods_enabled.find('|',pos);
                                    const std::string tok=mods_enabled.substr(pos,bar==std::string::npos?std::string::npos:bar-pos);
                                    if(!tok.empty()){
                                        const std::string dir=(tok==".")?sw1_mods_base:(sw1_mods_base+"/"+tok);
                                        if(std::filesystem::is_directory(std::filesystem::u8path(dir),mec)&&!mec){
                                            if(!sw1_mods_arg.empty())sw1_mods_arg+='\n';
                                            sw1_mods_arg+=dir;
                                            ++added;
                                        }
                                    }
                                    if(bar==std::string::npos)break;
                                    pos=bar+1;
                                }
                                if(!sw1_mods_arg.empty())lg.mods=sw1_mods_arg.c_str();
                            }
                        }else if(mods_on&&std::filesystem::is_directory(std::filesystem::u8path(sw1_mods_base),mec)&&!mec){
                            lg.mods=sw1_mods_base.c_str();
                        }
                    }
                    if(lg.sdsaves&&!job->sw1_saves.empty()){
                        std::error_code bec;
                        const auto src_p=std::filesystem::u8path(job->sw1_saves);
                        bool has_files=false;
                        if(std::filesystem::is_directory(src_p,bec)&&!bec){
                            has_files=(std::filesystem::directory_iterator(src_p,bec)!=std::filesystem::directory_iterator());
                        }
                        if(has_files){
                            const auto tmp_p=std::filesystem::u8path(job->sw1_saves+".bak.tmp");
                            const auto bak_p=std::filesystem::u8path(job->sw1_saves+".bak");
                            remove_tree_horizon(tmp_p);
                            if(copy_tree_horizon(src_p,tmp_p)){
                                remove_tree_horizon(bak_p);
                                std::filesystem::rename(tmp_p,bak_p,bec);
                            }else{
                                remove_tree_horizon(tmp_p);
                            }
                        }
                    }
                    char lmsg[512]{};
                    const int lrc=lfs_launch(&lg,lmsg,sizeof lmsg);
                    if(lrc==0){swizzler.stop();set_keep_awake(false);if(psm_ok)psmExit();framebufferClose(&fb);svcExitProcess();}
                    job->success=false;
                    job->result=lmsg[0]?std::string(lmsg):std::string(menu.tr("Não foi possível iniciar via LayeredFS.","Could not launch via LayeredFS.","No se pudo iniciar con LayeredFS."));
                }
                menu.finish_job(job->success?menu.tr("Operação concluída","Operation complete","Operación completada"):menu.tr("Operação interrompida","Operation interrupted","Operación interrumpida"),job->result+menu.tr("\nRegistro: /switch/flufinx2/logs/","\nLog: /switch/flufinx2/logs/","\nRegistro: /switch/flufinx2/logs/"));
                job.reset();completed_job=true;
            }else{std::lock_guard<std::mutex> guard(job->lock);menu.report(menu.tr("Preparando e verificando","Preparing and verifying","Preparando y verificando"),job->message,true,job->fraction.load());}
        }
        auto stop_mtp_sync=[&]{
            if(!mtp)return;
            mtp->stop=1;
            threadWaitForExit(&mtp->thread);threadClose(&mtp->thread);
            const bool was_fg=!mtp->background;
            mtp.reset();
            if(was_fg&&menu.in_mtp())menu.close_mtp();
        };
        auto start_mtp=[&](bool background)->bool{
            if(job||mtp)return false;
            mtp=std::make_unique<MtpSession>();
            mtp->background=background;
            mtp_status_init();
            if(!background)refresh_mtp_sd(*mtp,true);
            auto rc=threadCreate(&mtp->thread,mtp_worker,mtp.get(),nullptr,0x40000,0x2c,-2);
            if(R_SUCCEEDED(rc)){rc=threadStart(&mtp->thread);if(R_FAILED(rc))threadClose(&mtp->thread);}
            if(R_FAILED(rc)){
                mtp.reset();
                if(!background)menu.report(menu.tr("Não foi possível iniciar MTP","Could not start MTP","No se pudo iniciar MTP"),menu.tr("Não foi possível criar a thread USB MTP.","Could not create the USB MTP thread.","No se pudo crear el hilo USB MTP."));
                return false;
            }
            if(!background)menu.open_mtp(build_mtp_view(*mtp));
            return true;
        };
        const bool docked=appletGetOperationMode()==AppletOperationMode_Console;
        if(docked){
            mtp_dismissed_until_unplug=false;
            mtp_bg_failed=false;
        }else if(mtp_dismissed_until_unplug&&psm_ok&&!usb_vbus_present(psm_ok)){
            mtp_dismissed_until_unplug=false;
        }
        if(menu.auto_mtp_enabled()!=prev_auto_mtp){
            prev_auto_mtp=menu.auto_mtp_enabled();
            if(prev_auto_mtp){mtp_dismissed_until_unplug=false;mtp_bg_failed=false;}
        }
        if(mtp){
            if(mtp->background){
                mtp_status_t st{};
                mtp_status_snapshot(&st);
                const bool connected=st.state==MTP_ST_CONNECTED||st.state==MTP_ST_SESSION||st.state==MTP_ST_TRANSFER;
                if(connected&&!mtp->auto_closing&&!docked&&menu.in_library()&&!job){
                    mtp->background=false;
                    mtp->was_connected=true;
                    mtp->disconnected_since_ms=0;
                    refresh_mtp_sd(*mtp,true);
                    menu.open_mtp(build_mtp_view(*mtp));
                    completed_job=true;
                }else{
                    if(docked||!menu.auto_mtp_enabled()||!menu.in_library()||job)mtp->stop=1;
                    if(mtp->done.load()){
                        if(st.state==MTP_ST_ERROR&&!mtp->stop)mtp_bg_failed=true;
                        threadWaitForExit(&mtp->thread);threadClose(&mtp->thread);
                        mtp.reset();
                    }
                }
            }else{
                auto view=build_mtp_view(*mtp);
                menu.update_mtp(view);
                const bool connected=view.state==MtpView::State::Connected||view.state==MtpView::State::Session||view.state==MtpView::State::Transfer;
                if(connected){
                    mtp->was_connected=true;
                    mtp->disconnected_since_ms=0;
                }else if(mtp->was_connected&&view.state==MtpView::State::WaitingCable&&!mtp->auto_closing&&!menu.mtp_stopping_requested()){
                    if(psm_ok&&!usb_vbus_present(psm_ok)){
                        mtp->stop=1;
                        mtp->auto_closing=true;
                    }else{
                        const uint64_t now=mtp_status_now_ms();
                        if(mtp->disconnected_since_ms==0)mtp->disconnected_since_ms=now;
                        else if(now-mtp->disconnected_since_ms>=1200){
                            mtp->stop=1;
                            mtp->auto_closing=true;
                        }
                    }
                }else{
                    mtp->disconnected_since_ms=0;
                }
                if((menu.mtp_stopping_requested()||mtp->auto_closing)&&mtp->done.load()){
                    threadWaitForExit(&mtp->thread);threadClose(&mtp->thread);
                    mtp.reset();
                    menu.close_mtp();
                    completed_job=true;
                }
            }
        }
        if(leave)break;
        if(completed_job){k={};touch={};}
        auto req=menu.update(k);
        if(req.action==Action::None&&(touch.down||touch_event))req=menu.update_touch(touch);
        if(req.action==Action::Exit)break;
        if(req.action==Action::StartMtp){
            if(!job){
                mtp_dismissed_until_unplug=false;
                mtp_bg_failed=false;
                if(mtp&&mtp->background&&!mtp->stop){
                    mtp->background=false;
                    mtp->auto_closing=false;
                    refresh_mtp_sd(*mtp,true);
                    menu.open_mtp(build_mtp_view(*mtp));
                }else{
                    if(mtp)stop_mtp_sync();
                    start_mtp(false);
                }
            }
        }else if(req.action==Action::StopMtp){
            if(mtp){
                if(mtp->was_connected||usb_vbus_present(psm_ok))mtp_dismissed_until_unplug=true;
                mtp->stop=1;
                if(mtp->done.load()){
                    threadWaitForExit(&mtp->thread);threadClose(&mtp->thread);
                    mtp.reset();
                    menu.close_mtp();
                }
            }else{
                menu.close_mtp();
            }
        }else if(req.action==Action::ListDonors){
            lfs_set_allow_exploit_manual(menu.allow_exploit_manual()?1:0);
            uint64_t ids[64]{};char names[64][80]{};
            const uint64_t gtid=req.id.empty()?0:std::strtoull(req.id.c_str(),nullptr,16);
            const bool is_sw2_title=(gtid>>56)==0x04;
            int dkind=is_sw2_title?2:1,daspace=-1;
            if(!req.id.empty()){
                nx2link::Sw1ExtractInfo ex{};
                if(nx2link::read_extracted_sw1_info(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/"+req.id+"/game")),ex)){
                    if(ex.kind>0)dkind=(is_sw2_title&&ex.kind==1)?2:ex.kind;
                    daspace=ex.aspace;
                }
            }
            const int n=lfs_titles(dkind,daspace,gtid,0,ids,names,64);
            std::vector<DonorEntry> list;
            for(int i=0;i<n;++i)list.push_back({ids[i],names[i]});
            menu.open_donors(std::move(list));
        }else if(req.action==Action::Logs){
            std::ifstream in("sdmc:/switch/flufinx2/logs/menu-operation.log",std::ios::binary);std::string tail;
            if(in){in.seekg(0,std::ios::end);std::streamoff bytes=in.tellg();in.seekg(bytes>8192?bytes-8192:0);tail.assign(std::istreambuf_iterator<char>(in),{});}
            menu.report(menu.tr("Última operação","Last operation","Última operación"),tail.empty()?menu.tr("Nenhum registro disponível ainda.","No logs available yet.","Aún no hay registros disponibles."):tail);
        }else if((req.action==Action::Launch||req.action==Action::LaunchSw1Direct)&&(!envHasNextLoad()||smGetServiceOverride(smEncodeName("ldr:ro"))==INVALID_HANDLE)){
            menu.report(menu.tr("Sessão necessária","Session required","Sesión requerida"),menu.tr("Abra pelo hbmenu com kaiHEN ativo. Esta homebrew utiliza a sessão existente; ela não instala ou reativa o kaiHEN.","Launch through hbmenu with kaiHEN active. This homebrew uses the existing session; it does not install or reactivate kaiHEN.","Abre desde hbmenu con kaiHEN activo. Esta aplicación usa la sesión existente; no instala ni reactiva kaiHEN."));
        }else if((req.action==Action::Launch||req.action==Action::LaunchSw1Direct)&&!begin_launch_trace(req.path.empty()?("sdmc:/switch/flufinx2/"+req.id+"/game"):Flow::OnCard(req.path))){
            menu.report(menu.tr("Não foi possível iniciar","Could not start","No se pudo iniciar"),menu.tr("Não foi possível preservar o registro de abertura no SD. Confira o espaço livre e os arquivos de logs.","Could not write the launch trace to the SD card. Check free space and log files.","No se pudo guardar el registro de inicio en la SD. Comprueba el espacio libre y los archivos de registro."));
        }else if(req.action!=Action::None){
            stop_mtp_sync();
            job=std::make_unique<Job>();job->request=req;job->lang=menu.language();
            auto rc=threadCreate(&job->thread,work,job.get(),nullptr,0x40000,0x2c,-2);
            if(R_SUCCEEDED(rc)){rc=threadStart(&job->thread);if(R_FAILED(rc))threadClose(&job->thread);}
            if(R_FAILED(rc)){job.reset();menu.report(menu.tr("Não foi possível iniciar","Could not start","No se pudo iniciar"),menu.tr("A operação não começou. Seus arquivos não foram alterados.","The operation did not start. Your files were not modified.","La operación no comenzó. Tus archivos no se modificaron."));}
            else menu.report(menu.tr("Iniciando verificação","Starting verification","Iniciando verificación"),menu.tr("Aguarde…","Please wait…","Espera…"),true);
        }
        if(!job&&!mtp&&!leave&&!docked&&!mtp_bg_failed&&!mtp_dismissed_until_unplug&&menu.auto_mtp_enabled()&&menu.in_library()){
            start_mtp(true);
        }
        // When waking from idle sleep on a fresh keypress/touch, step the first animation frame by 1/60s instead of a big jump
        if(!was_animating&&(bits!=0||touch_event))dt=1.0f/60.0f;
        menu.tick(dt);
        was_animating=menu.animates();
        // Keep console awake while foreground MTP or any background operation is active (never while idle).
        set_keep_awake(bool(job)||(mtp&&!mtp->background));
        bool need_draw=(redraw_frames>0)||(bits!=0)||touch_event||completed_job||was_animating;
        if(!need_draw&&(bool(job)||(mtp&&!mtp->background))){
            const uint64_t now_ms=mtp_status_now_ms();
            const uint64_t min_ms=(fb_w>1920)?50ull:33ull;
            if(now_ms-last_bg_draw_ms>=min_ms){need_draw=true;last_bg_draw_ms=now_ms;}
        }
        if(need_draw){
            menu.draw(*canvas);
            const auto pr=present(fb,*canvas,swizzler);
            if(pr==PresentResult::Error)break;
            if(pr==PresentResult::Ok){
                if(redraw_frames>0)--redraw_frames;
                if(bits!=0||completed_job)redraw_frames=std::max(redraw_frames,1);
            }else{
                redraw_frames=std::max(redraw_frames,1);
            }
        }else{
            svcSleepThread(16'000'000LL);
        }
    }
    // Do not release shared buffers while a native worker still owns them.
    swizzler.stop();
    if(mtp){mtp->stop=1;threadWaitForExit(&mtp->thread);threadClose(&mtp->thread);mtp.reset();}
    if(job){job->cancel.store(true);threadWaitForExit(&job->thread);threadClose(&job->thread);}
    set_keep_awake(false);
    if(leave)launch_trace("frontend.exit.for.next_app");
    if(psm_ok)psmExit();
    framebufferClose(&fb);return 0;
}
