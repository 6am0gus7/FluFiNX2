// SPDX-License-Identifier: GPL-2.0-or-later
// FluFiNX2 frontend. Switch 2 HOME-inspired software UI over the nx2-flow/Toronja canvas; upstream notices are preserved.
#include "gui.hpp"
#include "images.h"
#include "nx2link/sw1_container.hpp"
#include "nx2link/version.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace nlauncher {
using namespace SwitchFrontend::Ui;
namespace {
constexpr int kHomeCarouselMax=12;
constexpr int kHomeVisibleSlots=5;

// Switch 2 Dark Theme palette (graphite surfaces + Switch 2 cyan-teal accent)
const u32 bg=MakeColor(33,36,42),surface=MakeColor(48,52,60),surface_hi=MakeColor(60,66,76);
const u32 panel=MakeColor(40,44,52),line=MakeColor(72,78,90),ink_dark=MakeColor(18,22,28);
const u32 white=MakeColor(242,245,250),muted=MakeColor(156,165,178),accent=MakeColor(46,226,210);
const u32 accent_dim=MakeColor(36,72,69),sw1_color=MakeColor(96,198,255);
const u32 green_col=MakeColor(74,222,128),amber_col=MakeColor(251,146,60),coral_col=MakeColor(248,113,113),sky_col=MakeColor(56,189,248);

void build_scaled_cover(const Image& i,int w,int h,int r,std::vector<u32>& out_px){
    out_px.assign(static_cast<std::size_t>(w)*static_cast<std::size_t>(h),0u);
    if(i.Empty()||w<=0||h<=0)return;
    r=std::clamp(r,0,std::min(w,h)/2);
    const u32* src=i.px.data();
    const int sw=i.w,sh=i.h;
    const float rf=float(r);
    // Precompute horizontal bilinear source indices and weights once per cover build
    std::vector<int> sx0_tab(w),sx1_tab(w);
    std::vector<u32> wx_tab(w),iwx_tab(w);
    for(int lx=0;lx<w;++lx){
        const float fx_src=(float(lx)+0.5f)*float(sw)/float(w)-0.5f;
        const int s0=std::clamp(int(std::floor(fx_src)),0,sw-1);
        const int s1=std::min(s0+1,sw-1);
        const u32 wx=static_cast<u32>(std::clamp(fx_src-float(s0),0.0f,1.0f)*256.0f+0.5f);
        sx0_tab[lx]=s0;sx1_tab[lx]=s1;wx_tab[lx]=wx;iwx_tab[lx]=256-wx;
    }
    for(int ly=0;ly<h;++ly){
        const bool in_corner_y=(r>0)&&(ly<r||ly>=h-r);
        const float fy_src=(float(ly)+0.5f)*float(sh)/float(h)-0.5f;
        const int sy0=std::clamp(int(std::floor(fy_src)),0,sh-1);
        const int sy1=std::min(sy0+1,sh-1);
        const u32 wy=static_cast<u32>(std::clamp(fy_src-float(sy0),0.0f,1.0f)*256.0f+0.5f);
        const u32 iwy=256-wy;
        const u32* row0=src+static_cast<std::size_t>(sy0)*sw;
        const u32* row1=src+static_cast<std::size_t>(sy1)*sw;
        u32* out=out_px.data()+static_cast<std::size_t>(ly)*w;
        const float cy_c=(ly<r)?rf:float(h-r);
        const float dy_c=(float(ly)+0.5f)-cy_c;
        for(int lx=0;lx<w;++lx){
            u8 cov=255;
            if(in_corner_y&&(lx<r||lx>=w-r)){
                const float cx_c=(lx<r)?rf:float(w-r);
                const float dx_c=(float(lx)+0.5f)-cx_c;
                const float d=std::sqrt(dx_c*dx_c+dy_c*dy_c);
                const float alpha=std::clamp(rf-d+0.5f,0.0f,1.0f);
                if(alpha<=0.0f){out[lx]=0u;continue;}
                cov=static_cast<u8>(alpha*255.0f+0.5f);
            }
            const int sx0=sx0_tab[lx],sx1=sx1_tab[lx];
            const u32 wx=wx_tab[lx],iwx=iwx_tab[lx];
            const u32 c00=row0[sx0],c10=row0[sx1],c01=row1[sx0],c11=row1[sx1];
            const u32 w00=(iwx*iwy)>>8,w10=(wx*iwy)>>8,w01=(iwx*wy)>>8,w11=(wx*wy)>>8;
            const u32 cr=((c00&0xFFu)*w00+(c10&0xFFu)*w10+(c01&0xFFu)*w01+(c11&0xFFu)*w11)>>8;
            const u32 cg=(((c00>>8)&0xFFu)*w00+((c10>>8)&0xFFu)*w10+((c01>>8)&0xFFu)*w01+((c11>>8)&0xFFu)*w11)>>8;
            const u32 cb=(((c00>>16)&0xFFu)*w00+((c10>>16)&0xFFu)*w10+((c01>>16)&0xFFu)*w01+((c11>>16)&0xFFu)*w11)>>8;
            out[lx]=MakeColor(static_cast<u8>(cr),static_cast<u8>(cg),static_cast<u8>(cb),cov);
        }
    }
}
void blit_scaled_cover(Canvas& c,int w,int h,int r,const std::vector<u32>& px,int x,int y,int clip_y0=0,int clip_y1=-1){
    if(px.empty()||w<=0||h<=0)return;
    const int cw=c.Width(),ch=c.Height();
    const int cy0=std::max(0,clip_y0);
    const int cy1=(clip_y1<0)?ch:std::min(ch,clip_y1);
    const int x0=std::max(0,x),y0=std::max(cy0,y),x1=std::min(cw,x+w),y1=std::min(cy1,y+h);
    if(x0>=x1||y0>=y1)return;
    u32* dst=c.Data();
    const u32* src=px.data();
    const int lx0=x0-x,lx1=x1-x;
    const int mid_l=std::max(lx0,r),mid_r=std::min(lx1,w-r);
    for(int py=y0;py<y1;++py){
        const int ly=py-y;
        const u32* srow=src+static_cast<std::size_t>(ly)*w;
        u32* drow=dst+static_cast<std::size_t>(py)*cw;
        if(r<=0||(ly>=r&&ly<h-r)){
            std::memcpy(drow+x0,srow+lx0,static_cast<std::size_t>(lx1-lx0)*sizeof(u32));
        }else{
            const int left_end=std::min(lx1,r);
            for(int lx=lx0;lx<left_end;++lx){
                const u32 v=srow[lx];const u8 a=static_cast<u8>(v>>24);
                if(a==255)drow[x+lx]=v;
                else if(a>0)c.Blend(x+lx,py,v|0xFF000000u,a);
            }
            if(mid_l<mid_r){
                std::memcpy(drow+x+mid_l,srow+mid_l,static_cast<std::size_t>(mid_r-mid_l)*sizeof(u32));
            }
            const int right_start=std::max(lx0,w-r);
            for(int lx=right_start;lx<lx1;++lx){
                const u32 v=srow[lx];const u8 a=static_cast<u8>(v>>24);
                if(a==255)drow[x+lx]=v;
                else if(a>0)c.Blend(x+lx,py,v|0xFF000000u,a);
            }
        }
    }
}
void dim_canvas(Canvas& c){
    u32* p=c.Data();
    const std::size_t n=static_cast<std::size_t>(c.Width())*static_cast<std::size_t>(c.Height());
    constexpr u32 keep=68; // ~26% brightness (Switch 2 modal backdrop)
    for(std::size_t i=0;i<n;++i){
        const u32 v=p[i];
        const u32 r=((v&0xFFu)*keep)>>8;
        const u32 g=(((v>>8)&0xFFu)*keep)>>8;
        const u32 b=(((v>>16)&0xFFu)*keep)>>8;
        p[i]=0xFF000000u|(b<<16)|(g<<8)|r;
    }
}
void fill_round_rect_clip(Canvas& c,int x,int y,int w,int h,int r,u32 color,int clip_y0,int clip_y1){
    if(w<=0||h<=0)return;
    r=std::clamp(r,0,std::min(w,h)/2);
    const int cy0=std::max(0,clip_y0);
    const int cy1=(clip_y1<0)?c.Height():std::min(c.Height(),clip_y1);
    for(int row=0;row<h;++row){
        const int py=y+row;
        if(py<cy0||py>=cy1)continue;
        int cut=0;
        if(row<r){const int t=r-1-row;cut=r-int(std::sqrt(float(r*r-t*t)));}
        else if(row>=h-r){const int t=row-(h-r);cut=r-int(std::sqrt(float(r*r-t*t)));}
        c.FillRect(x+cut,py,w-2*cut,1,color);
    }
}
void fill_round_outline(Canvas& c,int x,int y,int w,int h,int r,int thick,u32 color,int clip_y0=0,int clip_y1=-1){
    if(w<=0||h<=0||thick<=0)return;
    r=std::clamp(r,0,std::min(w,h)/2);
    const int ir=std::max(0,r-thick);
    const int cy0=std::max(0,clip_y0);
    const int cy1=(clip_y1<0)?c.Height():std::min(c.Height(),clip_y1);
    for(int row=0;row<h;++row){
        const int py=y+row;
        if(py<cy0||py>=cy1)continue;
        int ocut=0;
        if(row<r){const int t=r-1-row;ocut=r-int(std::sqrt(float(r*r-t*t)));}
        else if(row>=h-r){const int t=row-(h-r);ocut=r-int(std::sqrt(float(r*r-t*t)));}
        const int ox0=x+ocut,ox1=x+w-ocut;
        if(row<thick||row>=h-thick){
            c.FillRect(ox0,py,ox1-ox0,1,color);
        }else{
            const int irow=row-thick,ih=h-2*thick;
            int icut=0;
            if(irow<ir){const int t=ir-1-irow;icut=ir-int(std::sqrt(float(ir*ir-t*t)));}
            else if(irow>=ih-ir){const int t=irow-(ih-ir);icut=ir-int(std::sqrt(float(ir*ir-t*t)));}
            const int ix0=x+thick+icut,ix1=x+w-thick-icut;
            if(ix0>ox0)c.FillRect(ox0,py,ix0-ox0,1,color);
            if(ox1>ix1)c.FillRect(ix1,py,ox1-ix1,1,color);
        }
    }
}
void fill_triangle_px(Canvas& c,float ax,float ay,float bx,float by,float cx,float cy,u32 color){
    float area=(bx-ax)*(cy-ay)-(by-ay)*(cx-ax);
    if(std::fabs(area)<0.01f)return;
    if(area<0.0f){std::swap(bx,cx);std::swap(by,cy);}
    const int x0=std::max(0,int(std::floor(std::min({ax,bx,cx})-1.0f)));
    const int x1=std::min(c.Width(),int(std::ceil(std::max({ax,bx,cx})+1.0f)));
    const int y0=std::max(0,int(std::floor(std::min({ay,by,cy})-1.0f)));
    const int y1=std::min(c.Height(),int(std::ceil(std::max({ay,by,cy})+1.0f)));
    const float e0x=bx-ax,e0y=by-ay,l0=std::max(0.001f,std::hypot(e0x,e0y));
    const float e1x=cx-bx,e1y=cy-by,l1=std::max(0.001f,std::hypot(e1x,e1y));
    const float e2x=ax-cx,e2y=ay-cy,l2=std::max(0.001f,std::hypot(e2x,e2y));
    for(int py=y0;py<y1;++py){
        const float y=float(py)+0.5f;
        for(int px=x0;px<x1;++px){
            const float x=float(px)+0.5f;
            const float d0=(e0x*(y-ay)-e0y*(x-ax))/l0;
            const float d1=(e1x*(y-by)-e1y*(x-bx))/l1;
            const float d2=(e2x*(y-cy)-e2y*(x-cx))/l2;
            const float md=std::min({d0,d1,d2});
            const float cov=std::clamp(md+0.5f,0.0f,1.0f);
            if(cov>0.0f)c.Blend(px,py,color,static_cast<u8>(cov*255.0f+0.5f));
        }
    }
}
void fill_arc_px(Canvas& c,float cx,float cy,float r_mid,float half_w,float a0_rad,float a1_rad,u32 color){
    const float outer=r_mid+half_w+1.5f;
    const int x0=std::max(0,int(std::floor(cx-outer)));
    const int x1=std::min(c.Width(),int(std::ceil(cx+outer)));
    const int y0=std::max(0,int(std::floor(cy-outer)));
    const int y1=std::min(c.Height(),int(std::ceil(cy+outer)));
    const float two_pi=6.28318530718f;
    float span=a1_rad-a0_rad;
    while(span<0.0f)span+=two_pi;
    const float ex0=cx+std::cos(a0_rad)*r_mid,ey0=cy+std::sin(a0_rad)*r_mid;
    const float ex1=cx+std::cos(a1_rad)*r_mid,ey1=cy+std::sin(a1_rad)*r_mid;
    for(int py=y0;py<y1;++py){
        const float dy=(float(py)+0.5f)-cy;
        for(int px=x0;px<x1;++px){
            const float dx=(float(px)+0.5f)-cx;
            const float dist=std::hypot(dx,dy);
            float a=std::atan2(dy,dx)-a0_rad;
            while(a<0.0f)a+=two_pi;
            while(a>=two_pi)a-=two_pi;
            float cov=0.0f;
            if(a<=span){
                cov=std::clamp(half_w-std::fabs(dist-r_mid)+0.5f,0.0f,1.0f);
            }else{
                const float c0=std::clamp(half_w-std::hypot((float(px)+0.5f)-ex0,(float(py)+0.5f)-ey0)+0.5f,0.0f,1.0f);
                const float c1=std::clamp(half_w-std::hypot((float(px)+0.5f)-ex1,(float(py)+0.5f)-ey1)+0.5f,0.0f,1.0f);
                cov=std::max(c0,c1);
            }
            if(cov>0.0f)c.Blend(px,py,color,static_cast<u8>(cov*255.0f+0.5f));
        }
    }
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
bool is_sw2_tid(const Flow::Game& g){return g.id.size()>=2&&g.id[0]=='0'&&g.id[1]=='4';}
bool is_game_switch2(const Flow::Game& g){return is_sw2_tid(g)||(!g.is_switch1&&g.format=="nup");}
bool sw1_extracted(const Flow::Game& g){return !g.id.empty()&&Flow::Exists(g.Folder()+"/game/info.txt");}
bool sw1_direct_eligible(const Flow::Game& g){
    return g.is_switch1&&!g.id.empty()&&g.id.size()>=2&&g.id[0]=='0'&&g.id[1]=='1'&&
           (g.format=="nsp"||g.format=="xci"||g.format=="sw1");
}
bool sw1_direct_enabled(const Flow::Game& g){
    return sw1_direct_eligible(g)&&Flow::ReadSettings(g.Folder()+"/game.cfg")["sw1_mode"]=="direct";
}
bool sw2_direct_enabled(const Flow::Game& g){
    return !g.is_switch1&&g.format=="nup"&&!g.id.empty();
}
std::string recent_key_of(const Flow::Game& g){
    if(!g.id.empty()){
        std::string s=g.id;
        for(char& ch:s)ch=char(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    }
    return g.path;
}
std::vector<std::string> load_recent_keys(){
    std::vector<std::string> out;
    std::ifstream in(std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/recent.txt")),std::ios::binary);
    std::string line;
    while(std::getline(in,line)){
        while(!line.empty()&&(line.back()=='\r'||line.back()=='\n'||line.back()==' '||line.back()=='\t'))line.pop_back();
        if(!line.empty()&&std::find(out.begin(),out.end(),line)==out.end())out.push_back(line);
        if(out.size()>=256)break;
    }
    return out;
}
void save_recent_keys(const std::vector<std::string>& keys){
    Flow::MakeFolders(Flow::kHome);
    const auto path=std::filesystem::u8path(Flow::OnCard(std::string(Flow::kHome)+"/recent.txt"));
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    if(!out)return;
    const std::size_t n=std::min<std::size_t>(keys.size(),256);
    for(std::size_t i=0;i<n;++i)out<<keys[i]<<"\n";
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
std::vector<std::string> game_dlcs(const Flow::Game& g){
    auto out=picked_dlcs(g);
    for(const auto& one:g.dlc_paths)if(std::find(out.begin(),out.end(),one)==out.end())out.push_back(one);
    return out;
}
bool dlc_is_off(const Flow::Game& g){return !g.id.empty()&&game_settings(g)["dlc"]=="0";}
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

int Menu::sx(int x)const{return ui_ox+int(std::lround(float(x)*ui_scale));}
int Menu::sy(int y)const{return ui_oy+int(std::lround(float(y)*ui_scale));}
int Menu::ss(int v)const{return v<=0?0:std::max(1,int(std::lround(float(v)*ui_scale)));}
void Menu::rect(Canvas& c,int x,int y,int w,int h,u32 color)const{
    const int x0=sx(x),y0=sy(y),x1=sx(x+w),y1=sy(y+h);
    c.FillRect(x0,y0,std::max(1,x1-x0),std::max(1,y1-y0),color);
}
void Menu::round_rect(Canvas& c,int x,int y,int w,int h,int r,u32 color)const{
    const int x0=sx(x),y0=sy(y),x1=sx(x+w),y1=sy(y+h);
    c.FillRoundRect(x0,y0,std::max(1,x1-x0),std::max(1,y1-y0),ss(r),color);
}
void Menu::round_rect_clip(Canvas& c,int x,int y,int w,int h,int r,u32 color,int clip_y0,int clip_y1)const{
    const int x0=sx(x),y0=sy(y),x1=sx(x+w),y1=sy(y+h);
    fill_round_rect_clip(c,x0,y0,std::max(1,x1-x0),std::max(1,y1-y0),ss(r),color,sy(clip_y0),clip_y1<0?-1:sy(clip_y1));
}
void Menu::round_outline(Canvas& c,int x,int y,int w,int h,int r,int thick,u32 color,int clip_y0,int clip_y1)const{
    const int x0=sx(x),y0=sy(y),x1=sx(x+w),y1=sy(y+h);
    fill_round_outline(c,x0,y0,std::max(1,x1-x0),std::max(1,y1-y0),ss(r),ss(thick),color,clip_y0<=0?0:sy(clip_y0),clip_y1<0?-1:sy(clip_y1));
}
void Menu::focus_ring(Canvas& c,int x,int y,int w,int h,int r,u32 color,int clip_y0,int clip_y1)const{
    const int gap=4,thick=4;
    round_outline(c,x-gap-thick,y-gap-thick,w+2*(gap+thick),h+2*(gap+thick),r+gap+thick,thick,color?color:accent,clip_y0,clip_y1);
}
void Menu::draw_image(Canvas& c,const std::string& cache_key,const Image& i,int x,int y,int w,int h,int r,int clip_y0,int clip_y1){
    if(i.Empty())return;
    const int x0=sx(x),y0=sy(y),x1=sx(x+w),y1=sy(y+h);
    const int dw=std::max(1,x1-x0),dh=std::max(1,y1-y0),dr=std::clamp(ss(r),0,std::min(dw,dh)/2);
    auto& sc=scaled_covers[cache_key];
    if(sc.w!=dw||sc.h!=dh||sc.r!=dr||sc.px.empty()){
        sc.w=dw;sc.h=dh;sc.r=dr;
        build_scaled_cover(i,dw,dh,dr,sc.px);
    }
    blit_scaled_cover(c,sc.w,sc.h,sc.r,sc.px,x0,y0,clip_y0<=0?0:sy(clip_y0),clip_y1<0?-1:sy(clip_y1));
}
void Menu::draw_disc(Canvas& c,int cx,int cy,int r,u32 color,int r_inner)const{
    FillDisc(c,float(sx(cx)),float(sy(cy)),float(ss(r)),color,r_inner>0?float(ss(r_inner)):0.0f);
}
void Menu::draw_line(Canvas& c,float ax,float ay,float bx,float by,float width,u32 color)const{
    StrokeLine(c,float(ui_ox)+ax*ui_scale,float(ui_oy)+ay*ui_scale,float(ui_ox)+bx*ui_scale,float(ui_oy)+by*ui_scale,std::max(1.5f,width*ui_scale),color);
}
void Menu::draw_triangle(Canvas& c,float ax,float ay,float bx,float by,float cx,float cy,u32 color)const{
    fill_triangle_px(c,float(ui_ox)+ax*ui_scale,float(ui_oy)+ay*ui_scale,
                     float(ui_ox)+bx*ui_scale,float(ui_oy)+by*ui_scale,
                     float(ui_ox)+cx*ui_scale,float(ui_oy)+cy*ui_scale,color);
}
void Menu::draw_marquee_title(Canvas& c,std::string_view s,int center_x,int baseline_y,int left_bound,int right_bound,int size,u32 color){
    const int ps=ss(size);
    const int tw_px=font.Measure(s,ps);
    const int bx0=sx(left_bound),bx1=sx(right_bound);
    const int clip_w=std::max(1,bx1-bx0);
    if(tw_px<=clip_w){
        title_overflows=false;
        const int tx=std::clamp(sx(center_x)-tw_px/2,bx0,bx1-tw_px);
        font.Draw(c,tx,sy(baseline_y),s,ps,color?color:white);
        return;
    }
    title_overflows=true;
    const int ascent=ps+ss(6),descent=ss(12),strip_h=ascent+descent;
    if(marquee_strip.Width()!=clip_w||marquee_strip.Height()!=strip_h)marquee_strip.Resize(clip_w,strip_h);
    marquee_strip.Clear(bg);
    const float gap_px=float(ss(72));
    const float loop_px=float(tw_px)+gap_px;
    const float speed_px=64.0f*ui_scale;
    const float pause_s=1.1f;
    const float cycle_s=pause_s+loop_px/std::max(1.0f,speed_px);
    const float t=std::fmod(std::max(0.0f,marquee_time),cycle_s);
    const int scroll_px=(t>pause_s)?int(std::lround((t-pause_s)*speed_px)):0;
    const int base_y=ascent;
    font.Draw(marquee_strip,-scroll_px,base_y,s,ps,color?color:white);
    const int second_x=int(std::lround(loop_px))-scroll_px;
    if(second_x<clip_w)font.Draw(marquee_strip,second_x,base_y,s,ps,color?color:white);

    // Blit strip onto canvas with smooth edge fade on left (when scrolled) and right
    const int dst_y0=sy(baseline_y)-ascent;
    const int fade=std::min(ss(18),clip_w/6);
    const u32 bgr=bg&0xFFu,bgg=(bg>>8)&0xFFu,bgb=(bg>>16)&0xFFu;
    const bool fade_left=(scroll_px>0);
    for(int row=0;row<strip_h;++row){
        const int dy=dst_y0+row;
        if(dy<0||dy>=c.Height())continue;
        const u32* src_row=marquee_strip.Data()+static_cast<std::size_t>(row)*clip_w;
        u32* dst_row=c.Data()+static_cast<std::size_t>(dy)*c.Width();
        for(int col=0;col<clip_w;++col){
            const int dx=bx0+col;
            if(dx<0||dx>=c.Width())continue;
            const u32 v=src_row[col];
            if(v==bg)continue;
            u32 alpha=256;
            if(fade>0){
                if(fade_left&&col<fade)alpha=std::min<u32>(alpha,static_cast<u32>((col+1)*256/(fade+1)));
                if(col>=clip_w-fade)alpha=std::min<u32>(alpha,static_cast<u32>((clip_w-col)*256/(fade+1)));
            }
            if(alpha>=256){dst_row[dx]=v;}
            else{
                const u32 inv=256-alpha;
                const u32 rr=((v&0xFFu)*alpha+bgr*inv)>>8;
                const u32 gg=(((v>>8)&0xFFu)*alpha+bgg*inv)>>8;
                const u32 bb=(((v>>16)&0xFFu)*alpha+bgb*inv)>>8;
                dst_row[dx]=MakeColor(static_cast<u8>(rr),static_cast<u8>(gg),static_cast<u8>(bb));
            }
        }
    }
}
void Menu::tick(float dt){
    dt=std::clamp(dt,0.001f,0.05f);
    anim_time+=dt;
    if(screen==Screen::Library){
        const float target_scroll=float(carousel_scroll);
        const float target_focus=float(selected);
        const float ks=1.0f-std::exp(-22.0f*dt);
        const float kf=1.0f-std::exp(-28.0f*dt);
        if(!(touch_was_down&&touch_dragging&&touch_drag_carousel)){
            visual_scroll+=(target_scroll-visual_scroll)*ks;
            if(std::fabs(target_scroll-visual_scroll)<0.004f)visual_scroll=target_scroll;
        }
        visual_focus+=(target_focus-visual_focus)*kf;
        if(std::fabs(target_focus-visual_focus)<0.004f)visual_focus=target_focus;
        for(int i=0;i<5;++i){
            const float target=(focus_dock&&dock_cursor==i)?1.0f:0.0f;
            dock_anim[i]+=(target-dock_anim[i])*kf;
            if(std::fabs(target-dock_anim[i])<0.01f)dock_anim[i]=target;
        }
        if(selected!=last_title_sel||platform_tab!=last_title_tab||focus_dock!=last_title_dock){
            last_title_sel=selected;last_title_tab=platform_tab;last_title_dock=focus_dock;
            marquee_time=0.0f;title_overflows=false;
        }else if(!focus_dock&&title_overflows){
            marquee_time+=dt;
        }
    }else if(screen==Screen::AllGames){
        const float target_grid=float(grid_scroll);
        const float ks=1.0f-std::exp(-22.0f*dt);
        if(!(touch_was_down&&touch_dragging&&touch_drag_grid)){
            visual_grid_scroll+=(target_grid-visual_grid_scroll)*ks;
            if(std::fabs(target_grid-visual_grid_scroll)<0.004f)visual_grid_scroll=target_grid;
        }
    }
}
void Menu::snap_animations(){
    visual_scroll=float(carousel_scroll);
    visual_focus=float(selected);
    visual_grid_scroll=float(grid_scroll);
    for(int i=0;i<5;++i)dock_anim[i]=(focus_dock&&dock_cursor==i)?1.0f:0.0f;
    marquee_time=0.0f;
    last_title_sel=selected;last_title_tab=platform_tab;last_title_dock=focus_dock;
}
bool Menu::animates()const{
    if(working&&progress<0.0f)return true;
    if(screen==Screen::Mtp&&mtp_view.state==MtpView::State::Transfer&&(mtp_view.total==0||mtp_view.total==UINT64_MAX))return true;
    if(screen==Screen::Library){
        if(std::fabs(float(carousel_scroll)-visual_scroll)>0.004f)return true;
        if(std::fabs(float(selected)-visual_focus)>0.004f)return true;
        for(int i=0;i<5;++i){
            const float target=(focus_dock&&dock_cursor==i)?1.0f:0.0f;
            if(std::fabs(target-dock_anim[i])>0.01f)return true;
        }
        if(!focus_dock&&title_overflows)return true;
    }else if(screen==Screen::AllGames){
        if(std::fabs(float(grid_scroll)-visual_grid_scroll)>0.004f)return true;
    }
    return false;
}
void Menu::draw_button_glyph(Canvas& c,int cx,int cy,int r,const char* letter,u32 bg_col,u32 fg_col){
    draw_disc(c,cx,cy,r,bg_col);
    const int ps=ss(12);
    const int mw=font.Measure(letter,ps);
    font.Draw(c,sx(cx)-mw/2,sy(cy)+int(std::lround(ps*0.36f)),letter,ps,fg_col);
}
void Menu::text(Canvas& c,int x,int y,std::string_view s,int size,u32 color){font.Draw(c,sx(x),sy(y),s,ss(size),color?color:white);}
std::string Menu::fit(std::string s,int width,int size){
    const int pw=ss(width),ps=ss(size);
    if(font.Measure(s,ps)<=pw)return s;
    while(!s.empty()&&font.Measure(s+"…",ps)>pw){auto pos=s.size()-1;while(pos>0&&(static_cast<unsigned char>(s[pos])&0xc0)==0x80)--pos;s.resize(pos);}
    return s+"…";
}
std::vector<std::string> Menu::wrap(std::string_view s,int size,int width){
    return WrapLines(font,s,ss(size),ss(width));
}
void Menu::save(){auto cfg=Flow::ReadSettings(Flow::kMenuCfg);cfg["games"]=folder;Flow::WriteSettings(Flow::kMenuCfg,cfg);}
void Menu::sync_carousel_scroll(){
    const int n_games=std::min<int>(int(games.size()),kHomeCarouselMax);
    const int total=n_games+(int(games.size())>kHomeCarouselMax?1:0);
    if(total<=0){selected=0;carousel_scroll=0;return;}
    selected=std::clamp(selected,0,total-1);
    const int max_scroll=std::max(0,total-kHomeVisibleSlots);
    if(selected<carousel_scroll)carousel_scroll=selected;
    if(selected>=carousel_scroll+kHomeVisibleSlots)carousel_scroll=selected-kHomeVisibleSlots+1;
    carousel_scroll=std::clamp(carousel_scroll,0,max_scroll);
}
void Menu::sync_grid_scroll(){
    if(games.empty()){selected=0;grid_scroll=0;return;}
    selected=std::clamp(selected,0,int(games.size())-1);
    const int total_rows=(int(games.size())+4)/5;
    const int max_scroll=std::max(0,total_rows-2);
    const int row=selected/5;
    if(row<grid_scroll)grid_scroll=row;
    if(row>=grid_scroll+2)grid_scroll=row-1;
    grid_scroll=std::clamp(grid_scroll,0,max_scroll);
}
void Menu::rebuild_tab_games(){
    // Sort all_games with MRU (recent_keys) first, preserving original alphabetical order for unplayed titles.
    std::map<std::string,std::size_t> rank;
    for(std::size_t i=0;i<recent_keys.size();++i)rank.emplace(recent_keys[i],i);
    std::stable_sort(all_games.begin(),all_games.end(),[&](const Flow::Game& a,const Flow::Game& b){
        const auto ia=rank.find(recent_key_of(a)),ib=rank.find(recent_key_of(b));
        const std::size_t ra=ia==rank.end()?SIZE_MAX:ia->second;
        const std::size_t rb=ib==rank.end()?SIZE_MAX:ib->second;
        return ra<rb;
    });
    count_all=0;count_sw2=0;count_sw1=0;
    games.clear();
    for(const auto& g:all_games){
        const bool sw2=is_game_switch2(g);
        ++count_all;
        if(sw2)++count_sw2;else ++count_sw1;
        if(platform_tab==0||(platform_tab==1&&sw2)||(platform_tab==2&&!sw2))games.push_back(g);
    }
    if(games.empty()){
        selected=0;carousel_scroll=0;grid_scroll=0;
        if(screen==Screen::Library)focus_dock=true;
    }else{
        if(screen==Screen::AllGames)sync_grid_scroll();
        else sync_carousel_scroll();
    }
}
void Menu::record_recent(const Flow::Game& g){
    const std::string key=recent_key_of(g);
    if(key.empty())return;
    recent_keys.erase(std::remove(recent_keys.begin(),recent_keys.end(),key),recent_keys.end());
    recent_keys.insert(recent_keys.begin(),key);
    if(recent_keys.size()>256)recent_keys.resize(256);
    save_recent_keys(recent_keys);
    rebuild_tab_games();
    selected=0;carousel_scroll=0;
    snap_animations();
}
void Menu::scan(){
    all_games=Flow::ScanGames(folder);
    for(auto& g:all_games){
        if(!g.is_switch1&&!g.id.empty()&&
           (Flow::ReadSettings(g.Folder()+"/game.cfg")["force_lfs"]=="1"||(g.format!="nup"&&sw1_extracted(g))))
            g.is_switch1=true;
    }
    if(library_filter==1){
        all_games.erase(std::remove_if(all_games.begin(),all_games.end(),[](const Flow::Game& g){return g.path.empty();}),all_games.end());
    }else if(library_filter==2){
        all_games.erase(std::remove_if(all_games.begin(),all_games.end(),[](const Flow::Game& g){return !g.is_switch1||!sw1_extracted(g);}),all_games.end());
    }
    recent_keys=load_recent_keys();
    rebuild_tab_games();
    icons.clear();
    scaled_covers.clear();
    snap_animations();
}
std::string Menu::game_language_code()const{
    return (game_lang>=0&&game_lang<kGameLangCount)?std::string(kGameLangs[game_lang].code):std::string{};
}
std::string Menu::sw1_console_mode_code()const{
    return sw1_console_mode==1?"docked":sw1_console_mode==2?"handheld":std::string{};
}
void Menu::start(){
    auto cfg=Flow::ReadSettings(Flow::kMenuCfg);
    lang=nx2link::parse_ui_lang(cfg["language"]);nx2link::set_ui_lang(lang);
    allow_exploit_donors=cfg["allow_exploit_donors"]=="1";
    auto_mtp=cfg["auto_mtp"]!="0";
    library_filter=cfg["library_filter"]=="folder"?1:cfg["library_filter"]=="extracted"?2:0;
    platform_tab=cfg["platform_tab"]=="sw2"?1:cfg["platform_tab"]=="sw1"?2:0;
    game_lang=find_game_lang(cfg["game_language"]);
    sw1_console_mode=cfg["sw1_console_mode"]=="docked"?1:cfg["sw1_console_mode"]=="handheld"?2:0;
    if(cfg.count("games")&&Flow::IsFolder(cfg["games"]))folder=cfg["games"];
    scan();
    focus_dock=games.empty();
    snap_animations();
}
void Menu::folders(){dirs=Flow::ListFolders(picker);dirs.erase(std::remove_if(dirs.begin(),dirs.end(),[](const std::string& s){auto tail=s.size()>=4?s.substr(s.size()-4):"";std::transform(tail.begin(),tail.end(),tail.begin(),[](unsigned char c){return std::tolower(c);});return tail==".nup"||tail==".nsp"||tail==".nsz"||tail==".xci";}),dirs.end());folder_cursor=0;}
std::vector<std::string> Menu::message_lines(){
    std::vector<std::string> lines;std::istringstream input(detail);std::string paragraph;
    while(std::getline(input,paragraph)){auto wrapped=wrap(paragraph,19,720);if(wrapped.empty())lines.emplace_back();else lines.insert(lines.end(),wrapped.begin(),wrapped.end());}
    return lines;
}
void Menu::report(std::string t,std::string d,bool b,float f){
    if(screen==Screen::Library||screen==Screen::AllGames)message_return=screen;
    title=std::move(t);detail=std::move(d);if(!working||!b)cancel=false;working=b;progress=f;message_scroll=0;screen=Screen::Message;
}
void Menu::finish_job(std::string t,std::string d){report(std::move(t),std::move(d));}
Request Menu::request(Action action){
    if(action==Action::None||games.empty()||selected<0||selected>=int(games.size()))return {};
    const auto& g=games[selected];
    const auto upd=g.format!="nup"?effective_update(g):std::string{};
    const auto dlcs=g.format!="nup"?game_dlcs(g):std::vector<std::string>{};
    const bool dlc_off=g.format!="nup"&&dlc_is_off(g);
    const bool upd_off=g.format!="nup"&&update_is_disabled(g);
    if(action==Action::LaunchSw1||action==Action::LaunchSw1Direct||action==Action::ListDonors){return {action,g.path,g.id,g.title,{},upd,dlcs,dlc_off,upd_off};}
    try{auto cfg=game_settings(g);return {action,g.path,g.id,g.title,{nx2link::parse_memory(cfg["memory"],true),nx2link::parse_memory(cfg["room"],false)},upd,dlcs,dlc_off,upd_off};}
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
    if(games.empty()||selected>=int(games.size())||games[selected].id.empty()){report(tr("Título não identificado","Unidentified title","Título no identificado"),tr("Verifique o NUP antes de configurar o perfil.","Inspect the NUP before configuring its profile.","Comprueba el NUP antes de configurar su perfil."));return;}
    try{auto cfg=game_settings(games[selected]);
        try{memory={nx2link::parse_memory(cfg["memory"],true),nx2link::parse_memory(cfg["room"],false)};}catch(...){memory={};}
        memory_cursor=0;screen=Screen::Memory;
    }catch(const std::exception& e){report(tr("Não foi possível abrir o perfil","Could not open profile","No se pudo abrir el perfil"),e.what());}
}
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
          "2. Reopen Game options -> Mods to see every mod in a checklist.\n"
          "3. Press A to enable or disable each mod individually without deleting files.")
        :lang==nx2link::UiLang::Es
        ?("Cómo añadir mods (funciona igual en Switch 1 y Switch 2):\n"
          "1. Copia la carpeta de cada mod (con romfs/ y/o exefs/*.ips) directamente dentro de:\n"
          "   SD:"+base_rel+"/\n"
          "   Ejemplo: SD:"+base_rel+"/MiMod/romfs/...\n"
          "2. Vuelve a Opciones del juego -> Mods para ver todos los mods en lista.\n"
          "3. Pulsa A para activar o desactivar cada mod individualmente sin borrar archivos.")
        :("Como adicionar mods (funciona igual no Switch 1 e Switch 2):\n"
          "1. Copie a pasta mãe de cada mod (com romfs/ e/ou exefs/*.ips) diretamente para dentro de:\n"
          "   SD:"+base_rel+"/\n"
          "   Exemplo: SD:"+base_rel+"/GerudoJoueuse/romfs/...\n"
          "2. Volte em Opções do jogo -> Mods para ver todos os mods em lista.\n"
          "3. Aperte A para ativar ou desativar cada mod individualmente sem apagar os arquivos.");
    report(tr("Mods do jogo","Game mods","Mods del juego"),msg);
}
void Menu::open_donors(std::vector<DonorEntry> list){
    working=false;donors=std::move(list);donor_cursor=0;selected_donor=0;donor_reqs.clear();
    if(!games.empty()&&selected<int(games.size())&&!games[selected].id.empty()){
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
void Menu::open_options(bool from_grid){
    if(games.empty()||selected<0||selected>=int(games.size()))return;
    options_return=from_grid?Screen::AllGames:Screen::Library;
    screen=Screen::Options;cursor=0;adv_cursor=0;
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
std::vector<Menu::OptionRow> Menu::build_options(const Flow::Game& g)const{
    std::vector<OptionRow> rows;
    int active_mods=0;
    for(const auto& m:mod_entries)if(m.enabled)++active_mods;
    const std::string mods_sub=!mod_entries.empty()
        ?(active_mods>0
            ?(std::to_string(active_mods)+" / "+std::to_string(mod_entries.size())+tr(" ativos"," active"," activos"))
            :(std::string(tr("Nenhum ativo (","None active (","Ninguno activo ("))+std::to_string(mod_entries.size())+tr(" disp.)"," avail.)"," disp.)")))
        :tr("Configurar pasta / ver instruções","Set up folder / view instructions","Configurar carpeta / ver instrucciones");

    if(!g.is_switch1){
        // Switch 2 Direct (.nup)
        if(!g.id.empty()&&g.format=="nup"){
            rows.push_back({OptId::SwitchToLayered,tr("Modo de execução","Launch mode","Modo de ejecución"),
                            tr("Direct (trocar p/ LayeredFS)","Direct (switch to LayeredFS)","Direct (cambiar a LayeredFS)"),false});
        }
        rows.push_back({OptId::Mods,"Mods",mods_sub,false});
        std::string mem_sub=tr("Automático","Automatic","Automático");
        if(!g.id.empty()){
            auto cfg=game_settings(g);
            if(!cfg["memory"].empty()||!cfg["room"].empty()){
                mem_sub=(cfg["memory"].empty()?std::string(tr("Auto","Auto","Auto")):(cfg["memory"]+" MiB"))+" / "+
                        (cfg["room"].empty()?std::string(tr("Auto","Auto","Auto")):(cfg["room"]+" MiB"));
            }
        }
        rows.push_back({OptId::Memory,tr("Memória por jogo","Per-game memory","Memoria por juego"),mem_sub,false});
        rows.push_back({OptId::OpenAdvanced,tr("Avançado / Diagnóstico…","Advanced / Diagnostics…","Avanzado / Diagnóstico…"),
                        tr("Preparar, integridade, logs, debug","Prepare, integrity, logs, debug","Preparar, integridad, registros, debug"),false});
        if(!g.path.empty()){
            rows.push_back({OptId::Delete,tr("Excluir arquivo (.nup)…","Delete file (.nup)…","Eliminar archivo (.nup)…"),
                            tr("Os seus saves são preservados","Your saves are preserved","Conserva tus partidas"),true});
        }
        return rows;
    }

    // LayeredFS or Switch 1 Direct
    const bool sw2_title=is_sw2_tid(g);
    if(sw2_title&&g.format=="nup"){
        rows.push_back({OptId::SwitchToDirectSw2,tr("Modo de execução","Launch mode","Modo de ejecución"),
                        tr("LayeredFS (voltar p/ Direct)","LayeredFS (switch to Direct)","LayeredFS (volver a Direct)"),false});
    }else if(!sw2_title&&sw1_direct_eligible(g)){
        rows.push_back({OptId::ToggleSw1Direct,tr("Modo de execução","Launch mode","Modo de ejecución"),
                        opt_sw1_direct?tr("Direct (trocar p/ LayeredFS)","Direct (switch to LayeredFS)","Direct (cambiar a LayeredFS)")
                                      :tr("LayeredFS (trocar p/ Direct · experimental)","LayeredFS (switch to Direct · experimental)","LayeredFS (cambiar a Direct · experimental)"),false});
    }

    if(opt_sw1_direct){
        const char* g_cm=sw1_console_mode==1?"Docked":sw1_console_mode==2?"Handheld":tr("Console","Console","Consola");
        const std::string disp_sub=opt_sw1_console_mode==1?tr("Docked (este jogo)","Docked (this game)","Docked (este juego)")
            :opt_sw1_console_mode==2?tr("Handheld (este jogo)","Handheld (this game)","Handheld (este juego)")
            :opt_sw1_console_mode==3?tr("Console (este jogo)","Console (this game)","Consola (este juego)")
            :(std::string(tr("Global (","Global (","Global ("))+g_cm+")");
        rows.push_back({OptId::Sw1DisplayMode,tr("Tela (Direct)","Display (Direct)","Pantalla (Direct)"),disp_sub,false});
    }else{
        std::string donor_sub=tr("Automático","Automatic","Automático");
        if(!g.id.empty()){
            auto cfg=game_settings(g);
            if(cfg["donor_mode"]=="chosen"&&!cfg["donor_id"].empty())donor_sub=cfg["donor_id"];
        }
        rows.push_back({OptId::Donor,tr("Título doador (LayeredFS)","Donor title (LayeredFS)","Título donante (LayeredFS)"),donor_sub,false});
        const std::string standin_sub=!opt_standin?tr("Desativado","Off","Desactivado")
            :opt_sd_saves?tr("Ativado · Saves no SD","On · SD saves","Activado · Partidas en SD")
            :tr("Ativado · Troca doador","On · Swap donor","Activado · Donante");
        rows.push_back({OptId::Standin,tr("Stand-in + Saves","Stand-in + Saves","Stand-in + Partidas"),standin_sub,false});
    }

    if(g.format!="nup"){
        const std::string upd=effective_update(g);
        const auto dlcs=game_dlcs(g);
        const std::string upd_sub=!upd.empty()?basename_of(upd)
            :(update_is_disabled(g)?tr("Desativado (alterar)","Disabled (change)","Desactivada (cambiar)")
              :tr("Automático · selecionar manualmente","Automatic · select manually","Automático · seleccionar manualmente"));
        rows.push_back({OptId::UpdatePicker,tr("Update / DLC (.nsp / .nsz)","Update / DLC (.nsp / .nsz)","Actualización / DLC (.nsp / .nsz)"),upd_sub,false});
        const std::string found=dlcs.empty()?std::string(tr("nenhum encontrado","none found","ninguno encontrado"))
            :(std::to_string(dlcs.size())+(dlcs.size()>1?tr(" encontrados"," found"," encontrados"):tr(" encontrado"," found"," encontrado")));
        rows.push_back({OptId::ToggleDlc,"DLC",
                        (dlc_is_off(g)?std::string(tr("Desligado · ","Off · ","Desactivado · ")):std::string(tr("Ligado · ","On · ","Activado · ")))+found,false});
    }

    rows.push_back({OptId::Mods,"Mods",mods_sub,false});
    rows.push_back({OptId::OpenAdvanced,tr("Avançado / Diagnóstico…","Advanced / Diagnostics…","Avanzado / Diagnóstico…"),
                    opt_sw1_direct?tr("Ver registros da última operação","View last operation logs","Ver registros de la última operación")
                                  :tr("Extrair/reextrair, GPU MB, registros","Extract/re-extract, GPU MB, logs","Extraer/reextraer, GPU MB, registros"),false});
    if(!g.path.empty()||sw1_extracted(g)){
        rows.push_back({OptId::Delete,tr("Excluir arquivos / preparação…","Delete files / preparation…","Eliminar archivos / preparación…"),
                        tr("Os seus saves são preservados","Your saves are preserved","Conserva tus partidas"),true});
    }
    return rows;
}
std::vector<Menu::OptionRow> Menu::build_advanced(const Flow::Game& g)const{
    std::vector<OptionRow> rows;
    if(!g.is_switch1){
        rows.push_back({OptId::Prepare,tr("Preparar e verificar jogo","Prepare and verify game","Preparar y verificar juego"),
                        tr("Verifica módulos e prepara o cache RomFS","Verify modules and prepare RomFS cache","Verifica módulos y prepara la caché RomFS"),false});
        rows.push_back({OptId::Inspect,tr("Conferir integridade do índice","Inspect index integrity","Comprobar integridad del índice"),
                        tr("Valida o SHA-256 da tabela do NUP","Validate NUP TOC SHA-256","Valida el SHA-256 de la tabla del NUP"),false});
        rows.push_back({OptId::Probe,tr("Testar carregador da sessão","Test session loader","Probar cargador de la sesión"),
                        tr("Executa a prova diagnóstica ldr:ro","Run ldr:ro diagnostic probe","Ejecuta la prueba diagnóstica ldr:ro"),false});
        rows.push_back({OptId::Logs,tr("Ver registros da última operação","View last operation logs","Ver registros de la última operación"),
                        "/switch/flufinx2/logs/menu-operation.log",false});
        rows.push_back({OptId::DebugLog,tr("Log detalhado (debug)","Detailed debug log","Registro detallado (debug)"),
                        opt_debug_log?tr("Ligado","On","Activado"):tr("Desligado","Off","Desactivado"),false});
        return rows;
    }
    if(!opt_sw1_direct){
        const std::string upd=g.format!="nup"?effective_update(g):std::string{};
        rows.push_back({OptId::Prepare,
                        !upd.empty()?(std::string(tr("Aplicar update","Apply update","Aplicar actualización"))+(g.update_version.empty()?"":(" v"+g.update_version))+tr(" / Re-extrair"," / Re-extract"," / Reextraer"))
                                    :tr("Extrair / Re-extrair sem iniciar","Extract / Re-extract without launching","Extraer / Reextraer sin iniciar"),
                        tr("Grava exefs/ e romfs.bin na SD","Writes exefs/ and romfs.bin to SD","Escribe exefs/ y romfs.bin en la SD"),false});
        rows.push_back({OptId::GpuMem,tr("Memória GPU (LayeredFS)","GPU memory (LayeredFS)","Memoria GPU (LayeredFS)"),
                        opt_gpu_mb?(std::to_string(opt_gpu_mb)+tr(" MB (Avançado)"," MB (Advanced)"," MB (Avanzado)"))
                                  :tr("Automático","Automatic","Automático"),false});
    }
    rows.push_back({OptId::Logs,tr("Ver registros da última operação","View last operation logs","Ver registros de la última operación"),
                    "/switch/flufinx2/logs/menu-operation.log",false});
    return rows;
}
Request Menu::activate_option(OptId id,bool left_dir,bool right_dir){
    if(games.empty()||selected<0||selected>=int(games.size()))return {};
    auto& g=games[selected];
    switch(id){
    case OptId::SwitchToLayered:
        if(!g.id.empty()&&g.format=="nup"){
            auto cfg=game_settings(g);
            cfg["force_lfs"]="1";
            cfg.erase("sw2_mode");
            Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
            g.is_switch1=true;
            for(auto& ag:all_games)if(recent_key_of(ag)==recent_key_of(g))ag.is_switch1=true;
            opt_standin=(cfg["standin"]!="0");
            opt_sd_saves=opt_standin&&(cfg["sd_saves"]!="0");
            const unsigned long gm=cfg["gpu_mb"].empty()?0ul:std::strtoul(cfg["gpu_mb"].c_str(),nullptr,10);
            opt_gpu_mb=(gm>=32&&gm<=512)?static_cast<unsigned>(gm):0u;
            cursor=0;
            report(tr("Modo alterado para LayeredFS","Switched to LayeredFS mode","Modo cambiado a LayeredFS"),
                   lang==nx2link::UiLang::En
                   ?("When to use: for .nup titles (e.g. Switch 2 Editions) that crash in the direct loader because they use Switch 1 graphics (nvdrv).\n\n"
                     "- Extracts exefs/ and romfs.bin to SD:/switch/flufinx2/"+g.id+"/game/.\n"
                     "- Launches via LayeredFS over a Switch 1 donor title.\n"
                     "- Switch back anytime in Options -> Launch mode.")
                   :lang==nx2link::UiLang::Es
                   ?("Cuándo usarlo: para títulos .nup (ej.: Switch 2 Editions) que se cierran en el cargador directo porque usan gráficos de Switch 1 (nvdrv).\n\n"
                     "- Extrae exefs/ y romfs.bin a SD:/switch/flufinx2/"+g.id+"/game/.\n"
                     "- Se inicia mediante LayeredFS sobre un título donante de Switch 1.\n"
                     "- Puedes volver a Direct cuando quieras en Opciones -> Modo de ejecución.")
                   :("Quando usar: para jogos .nup (ex.: Switch 2 Editions) que fecham no loader direto por usarem gráficos de Switch 1 (nvdrv).\n\n"
                     "- Extrai exefs/ e romfs.bin para SD:/switch/flufinx2/"+g.id+"/game/.\n"
                     "- Abre via LayeredFS sobre um doador de Switch 1.\n"
                     "- Você pode voltar para Direct quando quiser em Opções -> Modo de execução."));
        }
        return {};
    case OptId::SwitchToDirectSw2:
        if(g.format=="nup"&&g.id.size()>=2&&!(g.id[0]=='0'&&g.id[1]=='1')){
            auto cfg=game_settings(g);
            cfg.erase("force_lfs");
            cfg["sw2_mode"]="direct";
            Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
            g.is_switch1=false;
            for(auto& ag:all_games)if(recent_key_of(ag)==recent_key_of(g))ag.is_switch1=false;
            opt_debug_log=!g.id.empty()&&Flow::Exists(g.Folder()+"/debug");
            cursor=0;
        }
        return {};
    case OptId::ToggleSw1Direct:{
        if(!sw1_direct_eligible(g))return {};
        auto cfg=game_settings(g);
        opt_sw1_direct=!opt_sw1_direct;
        if(opt_sw1_direct)cfg["sw1_mode"]="direct";
        else cfg.erase("sw1_mode");
        Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
        if(opt_sw1_direct){
            report(tr("Modo alterado para Switch 1 Direct","Switched to Switch 1 Direct","Modo cambiado a Switch 1 Direct"),
                   lang==nx2link::UiLang::En
                   ?("Experimental: runs 64-bit Switch 1 .nsp/.xci games directly without LayeredFS extraction or a donor title.\n\n"
                     "- First setup needs Switch 1 compatibility modules (compat0..2).\n"
                     "- Direct saves are stored in SD:/switch/flufinx2/"+g.id+"/save/, separate from LayeredFS (lfs-save/).\n"
                     "- Switch back anytime in Options -> Launch mode.")
                   :lang==nx2link::UiLang::Es
                   ?("Experimental: ejecuta juegos Switch 1 de 64 bits (.nsp/.xci) directamente sin extraer para LayeredFS ni usar donante.\n\n"
                     "- La primera vez necesita los módulos compat0..2 de Switch 1.\n"
                     "- Las partidas Direct se guardan en SD:/switch/flufinx2/"+g.id+"/save/, separadas de LayeredFS (lfs-save/).\n"
                     "- Puedes volver cuando quieras en Opciones -> Modo de ejecución.")
                   :("Experimental: executa jogos Switch 1 64-bit (.nsp/.xci) diretamente sem extrair para LayeredFS nem usar doador.\n\n"
                     "- Na primeira vez, são necessários os módulos compat0..2 do Switch 1.\n"
                     "- Os saves Direct ficam em SD:/switch/flufinx2/"+g.id+"/save/, separados do LayeredFS (lfs-save/).\n"
                     "- Você pode voltar quando quiser em Opções -> Modo de execução."));
        }
        return {};
    }
    case OptId::Sw1DisplayMode:
        if(!g.id.empty()){
            opt_sw1_console_mode=(opt_sw1_console_mode+(left_dir?3:1))%4;
            auto cfg=game_settings(g);
            if(opt_sw1_console_mode==1)cfg["mode"]="docked";
            else if(opt_sw1_console_mode==2)cfg["mode"]="handheld";
            else if(opt_sw1_console_mode==3)cfg["mode"]="system";
            else cfg.erase("mode");
            Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
        }
        return {};
    case OptId::Donor:
        screen=options_return;return request(Action::ListDonors);
    case OptId::Standin:
        if(!g.id.empty()){
            auto cfg=game_settings(g);
            if(opt_standin&&opt_sd_saves){opt_standin=true;opt_sd_saves=false;}
            else if(opt_standin&&!opt_sd_saves){opt_standin=false;opt_sd_saves=false;}
            else{opt_standin=true;opt_sd_saves=true;}
            cfg["standin"]=opt_standin?"1":"0";
            cfg["sd_saves"]=opt_sd_saves?"1":"0";
            Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
        }
        return {};
    case OptId::UpdatePicker:
        if(g.format!="nup")open_update_picker();
        return {};
    case OptId::ToggleDlc:
        if(!g.id.empty()&&g.format!="nup"){
            auto cfg=game_settings(g);
            if(cfg["dlc"]=="0")cfg.erase("dlc");else cfg["dlc"]="0";
            Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
        }
        return {};
    case OptId::Mods:
        if(g.id.empty()){
            report("Mods",tr("Abra ou prepare este jogo uma vez para identificar o Title ID e criar a pasta de mods.","Open or prepare this game once to identify its Title ID and create the mods folder.","Abre o prepara este juego una vez para identificar su Title ID y crear la carpeta de mods."));
            return {};
        }
        load_game_mods(g);
        if(mod_entries.empty()){show_mods_help(g);return {};}
        mods_cursor=0;screen=Screen::Mods;
        return {};
    case OptId::Memory:
        open_memory();return {};
    case OptId::OpenAdvanced:
        adv_cursor=0;screen=Screen::Advanced;return {};
    case OptId::Delete:
        if(!g.path.empty()||(g.is_switch1&&sw1_extracted(g))){delete_cursor=0;screen=Screen::DeleteConfirm;}
        return {};
    case OptId::Prepare:
        screen=options_return;return request(Action::Prepare);
    case OptId::Inspect:
        screen=options_return;return request(Action::Inspect);
    case OptId::Probe:
        screen=options_return;return request(Action::Probe);
    case OptId::GpuMem:
        if(!g.id.empty()){
            static constexpr unsigned kGpuSteps[]={0,32,64,96,128,192,256,384,512};
            unsigned next=0;
            for(std::size_t idx=0;idx<sizeof(kGpuSteps)/sizeof(kGpuSteps[0]);++idx){
                if(kGpuSteps[idx]==opt_gpu_mb){
                    const std::size_t step=left_dir?(idx+sizeof(kGpuSteps)/sizeof(kGpuSteps[0])-1):(idx+1);
                    next=kGpuSteps[step%(sizeof(kGpuSteps)/sizeof(kGpuSteps[0]))];
                    break;
                }
            }
            opt_gpu_mb=next;
            auto cfg=game_settings(g);
            if(opt_gpu_mb)cfg["gpu_mb"]=std::to_string(opt_gpu_mb);
            else cfg.erase("gpu_mb");
            Flow::WriteSettings(g.Folder()+"/game.cfg",cfg);
        }
        (void)right_dir;
        return {};
    case OptId::Logs:
        screen=options_return;return request(Action::Logs);
    case OptId::DebugLog:
        if(g.id.empty()){
            report(tr("Log detalhado (debug)","Detailed debug log","Registro detallado (debug)"),tr("Abra ou prepare este jogo uma vez para identificar o Title ID primeiro.","Open or prepare this game once to identify its Title ID first.","Abre o prepara este juego una vez para identificar su Title ID primero."));
            return {};
        }
        {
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
        }
        return {};
    }
    return {};
}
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
        if(k.up)settings_cursor=(settings_cursor+6)%7;
        if(k.down)settings_cursor=(settings_cursor+1)%7;
        if(k.a||k.left||k.right){
            if(settings_cursor==1){
                if(k.a){picker=Flow::IsFolder(folder)?folder:"/";folders();picker_return=Screen::Settings;screen=Screen::Picker;}
                return {};
            }
            auto cfg=Flow::ReadSettings(Flow::kMenuCfg);
            if(settings_cursor==0){
                const int next=(static_cast<int>(lang)+(k.left?2:1))%3;
                const auto next_lang=static_cast<nx2link::UiLang>(next);
                cfg["language"]=nx2link::ui_lang_code(next_lang);
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg)){lang=next_lang;nx2link::set_ui_lang(lang);}
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==2){
                const int next=(library_filter+(k.left?2:1))%3;
                cfg["library_filter"]=next==1?"folder":next==2?"extracted":"all";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg)){library_filter=next;scan();}
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==3){
                const int next=(game_lang+(k.left?kGameLangCount-1:1))%kGameLangCount;
                cfg["game_language"]=kGameLangs[next].code;
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))game_lang=next;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==4){
                const int next=(sw1_console_mode+(k.left?2:1))%3;
                cfg["sw1_console_mode"]=next==1?"docked":next==2?"handheld":"";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg))sw1_console_mode=next;
                else report(tr("Não foi possível salvar","Could not save","No se pudo guardar"),tr("A preferência anterior foi mantida.","The previous preference was kept.","Se mantuvo la preferencia anterior."));
            }else if(settings_cursor==5){
                const bool next=!allow_exploit_donors;
                cfg["allow_exploit_donors"]=next?"1":"0";
                if(Flow::WriteSettings(Flow::kMenuCfg,cfg)){
                    allow_exploit_donors=next;
                    if(next){
                        report(tr("Atenção — risco ao desbloqueio","Warning — exploit risk","Aviso — riesgo para el exploit"),
                               tr("Jogos de exploit (Civilization VII, SmileBASIC 4 e Seedsow Lullaby) agora aparecem na escolha MANUAL de doador com a marca [EXPLOIT!].\n\nEles NUNCA são escolhidos no modo automático.\n\nUse APENAS um título que você NÃO usa para ativar o desbloqueio!",
                                  "Exploit titles (Civilization VII, SmileBASIC 4, and Seedsow Lullaby) now appear in MANUAL donor selection marked [EXPLOIT!].\n\nThey are NEVER chosen in automatic mode.\n\nOnly pick a title you do NOT use to trigger your exploit!",
                                  "Los títulos de exploit (Civilization VII, SmileBASIC 4 y Seedsow Lullaby) ahora aparecen en la selección MANUAL de donante con la marca [EXPLOIT!].\n\nNUNCA se eligen en modo automático.\n\nElige SOLO un título que NO uses para activar tu exploit."));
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
        if(k.a||k.b)screen=message_return;
        if(k.up&&message_scroll>0)--message_scroll;
        auto count=message_lines().size();if(k.down&&message_scroll+9<count)++message_scroll;
        return {};
    }
    if(screen==Screen::UpdatePicker){
        if(k.up&&upd_cursor>0)--upd_cursor;
        if(k.down&&upd_cursor+1<int(upd_entries.size()))++upd_cursor;
        if(k.x){
            try{
                auto cfg=game_settings(games[selected]);cfg["update_path"]="";cfg["dlc_paths"]="";
                Flow::WriteSettings(games[selected].Folder()+"/game.cfg",cfg);
                report(tr("Update restaurado","Update reset","Actualización restaurada"),tr("Seleção manual de update e DLC removida (voltou para detecção automática).","Manual update and DLC selection cleared (back to automatic detection).","Selección manual de actualización y DLC borrada (vuelve a detección automática)."));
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
                    if(role==2)report(tr("DLC adicionado","DLC added","DLC añadido"),name+tr("\nÉ extraído para o cartão (pasta aoc) ao iniciar ou em Avançado → Re-extrair.","\nIt is extracted to the card (aoc folder) on launch or via Advanced -> Re-extract.","\nSe extrae a la tarjeta (carpeta aoc) al iniciar o desde Avanzado → Reextraer."));
                    else report(tr("Update selecionado","Update selected","Actualización seleccionada"),name+tr("\nUse Avançado → Aplicar update / Re-extrair para instalar.","\nUse Advanced -> Apply update / Re-extract to install.","\nUsa Avanzado → Aplicar actualización / Reextraer para instalar."));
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
        if(has_orig&&has_prep)modes.push_back(0);
        if(has_prep)modes.push_back(1);
        if(has_orig)modes.push_back(2);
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
                                  tr("Espaço liberado no cartão SD. A preparação extraída e os saves foram preservados.","SD card space freed. The extracted game and saves were preserved.","Espacio liberado en la tarjeta SD. El juego extraído y las partidas se conservaron."));
                else if(mode==1)report(tr("Preparação excluída","Preparation deleted","Preparación eliminada"),
                                       has_orig?tr("Dados extraídos removidos. O arquivo original e os saves foram preservados.","Extracted data removed. The original file and saves were preserved.","Datos extraídos eliminados. El archivo original y las partidas se conservaron.")
                                               :tr("Jogo removido da biblioteca. Os saves em lfs-save foram preservados.","Game removed from library. Saves in lfs-save were preserved.","Juego eliminado de la biblioteca. Las partidas en lfs-save se conservaron."));
                else report(tr("Arquivos excluídos","Files deleted","Archivos eliminados"),
                            tr("Jogo removido da biblioteca para liberar espaço no SD. Os saves foram preservados.","Game removed from library to free SD space. Saves were preserved.","Juego eliminado de la biblioteca para liberar espacio en la SD. Las partidas se conservaron."));
            }catch(const std::exception& e){report(tr("Não foi possível excluir","Could not delete","No se pudo eliminar"),e.what());}
        }
        return {};
    }
    if(screen==Screen::Donor){
        if(k.b){screen=Screen::Options;return {};}
        const int total=int(donors.size())+1;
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
        if(k.b){if(picker=="/")screen=picker_return;else{picker=parent(picker);folders();}}
        if(k.y){folder=picker;save();scan();screen=picker_return;if(screen==Screen::Library)focus_dock=games.empty();}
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
        if(k.b){screen=options_return;return {};}
        if(games.empty()||selected>=int(games.size())){screen=options_return;return {};}
        const auto rows=build_options(games[selected]);
        if(rows.empty()){screen=options_return;return {};}
        cursor=std::clamp(cursor,0,int(rows.size())-1);
        if(k.up&&cursor>0)--cursor;
        if(k.down&&cursor+1<int(rows.size()))++cursor;
        if((k.left||k.right)&&rows[cursor].id==OptId::Sw1DisplayMode)return activate_option(OptId::Sw1DisplayMode,k.left,k.right);
        if(k.a)return activate_option(rows[cursor].id,false,false);
        return {};
    }
    if(screen==Screen::Advanced){
        if(k.b){screen=Screen::Options;return {};}
        if(games.empty()||selected>=int(games.size())){screen=options_return;return {};}
        const auto rows=build_advanced(games[selected]);
        if(rows.empty()){screen=Screen::Options;return {};}
        adv_cursor=std::clamp(adv_cursor,0,int(rows.size())-1);
        if(k.up&&adv_cursor>0)--adv_cursor;
        if(k.down&&adv_cursor+1<int(rows.size()))++adv_cursor;
        if((k.left||k.right)&&rows[adv_cursor].id==OptId::GpuMem)return activate_option(OptId::GpuMem,k.left,k.right);
        if(k.a)return activate_option(rows[adv_cursor].id,false,false);
        return {};
    }

    // Shared shortcuts for HOME (Library) and AllGames
    if(k.plus)return {Action::Exit,{}};
    if(k.minus)return {Action::StartMtp,{}};
    if(k.l||k.r){
        platform_tab=(platform_tab+(k.l?2:1))%3;
        auto cfg=Flow::ReadSettings(Flow::kMenuCfg);
        cfg["platform_tab"]=platform_tab==1?"sw2":platform_tab==2?"sw1":"all";
        Flow::WriteSettings(Flow::kMenuCfg,cfg);
        selected=0;carousel_scroll=0;grid_scroll=0;
        rebuild_tab_games();
        if(screen==Screen::Library)focus_dock=games.empty();
        snap_animations();
        return {};
    }

    auto launch_selected=[&]()->Request{
        if(games.empty()||selected<0||selected>=int(games.size()))return {};
        const auto g=games[selected];
        if(!g.error.empty()){report(tr("Não foi possível abrir","Could not open","No se pudo abrir"),g.error);return {};}
        if(!g.id.empty()){
            auto gcfg=game_settings(g);
            if(gcfg.find("mods_enabled")==gcfg.end()){
                load_game_mods(g);
                if(!mod_entries.empty())save_game_mods(g);
            }
        }
        const Action act=g.is_switch1?(sw1_direct_enabled(g)?Action::LaunchSw1Direct:Action::LaunchSw1):Action::Launch;
        Request req=request(act);
        if(req.action!=Action::None)record_recent(g);
        return req;
    };

    if(screen==Screen::AllGames){
        if(k.b){screen=Screen::Library;selected=std::min(selected,std::max(0,std::min<int>(int(games.size()),kHomeCarouselMax)-1));sync_carousel_scroll();focus_dock=games.empty();snap_animations();return {};}
        if(games.empty())return {};
        if(k.right&&selected+1<int(games.size())){++selected;sync_grid_scroll();}
        if(k.left&&selected>0){--selected;sync_grid_scroll();}
        if(k.down){selected=std::min(selected+5,int(games.size())-1);sync_grid_scroll();}
        if(k.up){selected=std::max(0,selected-5);sync_grid_scroll();}
        if(k.x||k.y){open_options(true);return {};}
        if(k.a)return launch_selected();
        return {};
    }

    // Screen::Library (Switch 2 HOME)
    const int carousel_games=std::min<int>(int(games.size()),kHomeCarouselMax);
    const bool has_all_tile=int(games.size())>kHomeCarouselMax;
    const int carousel_total=carousel_games+(has_all_tile?1:0);
    if(games.empty())focus_dock=true;

    if(k.zr&&games.size()>static_cast<std::size_t>(kHomeVisibleSlots)){
        screen=Screen::AllGames;
        selected=std::clamp(selected,0,int(games.size())-1);
        sync_grid_scroll();
        focus_dock=false;
        snap_animations();
        return {};
    }

    if(focus_dock){
        if((k.up||k.b)&&!games.empty()){focus_dock=false;sync_carousel_scroll();return {};}
        if(k.left&&dock_cursor>0)--dock_cursor;
        if(k.right&&dock_cursor<4)++dock_cursor;
        if(k.a){
            if(dock_cursor==0)return {Action::StartMtp,{}};
            if(dock_cursor==1){picker=Flow::IsFolder(folder)?folder:"/";folders();picker_return=Screen::Library;screen=Screen::Picker;return {};}
            if(dock_cursor==2){scan();focus_dock=games.empty();return {};}
            if(dock_cursor==3){settings_cursor=0;screen=Screen::Settings;return {};}
            if(dock_cursor==4)return {Action::Exit,{}};
        }
        return {};
    }

    if(k.down){focus_dock=true;return {};}
    if(k.right&&selected+1<carousel_total){++selected;sync_carousel_scroll();}
    if(k.left&&selected>0){--selected;sync_carousel_scroll();}
    if(has_all_tile&&selected==kHomeCarouselMax){
        if(k.a){screen=Screen::AllGames;selected=0;grid_scroll=0;snap_animations();return {};}
        return {};
    }
    if(k.x||k.y){open_options(false);return {};}
    if(k.a)return launch_selected();
    return {};
}

Request Menu::update_touch(TouchInput t){
    if(t.down){
        if(!touch_was_down){
            touch_was_down=true;
            touch_dragging=false;
            touch_start_x=touch_last_x=t.x;
            touch_start_y=touch_last_y=t.y;
            touch_drag_carousel=(!working&&screen==Screen::Library&&!games.empty()&&t.y>=220.0f&&t.y<=490.0f);
            touch_drag_grid=(!working&&screen==Screen::AllGames&&!games.empty()&&t.y>=154.0f&&t.y<=646.0f);
            touch_drag_start_scroll=touch_drag_grid?visual_grid_scroll:visual_scroll;
            // Immediate visual focus when pressing down on a bottom dock button
            touch_pressed_dock=-1;
            if(!working&&screen==Screen::Library){
                const int spacing=96,start_x=640-2*spacing,cy=566;
                for(int i=0;i<5;++i){
                    const float cx=float(start_x+i*spacing);
                    const float ddx=t.x-cx,ddy=t.y-float(cy);
                    if(ddx*ddx+ddy*ddy<=46.0f*46.0f){
                        touch_pressed_dock=i;
                        dock_cursor=i;
                        focus_dock=true;
                        break;
                    }
                }
            }
        }else{
            touch_last_x=t.x;touch_last_y=t.y;
            const float dx=t.x-touch_start_x,dy=t.y-touch_start_y;
            if(!touch_dragging&&(std::fabs(dx)>14.0f||std::fabs(dy)>14.0f))touch_dragging=true;
            if(touch_dragging&&touch_drag_carousel&&screen==Screen::Library&&!working&&!games.empty()){
                const int cg=std::min<int>(int(games.size()),kHomeCarouselMax);
                const int ct=cg+(int(games.size())>kHomeCarouselMax?1:0);
                const float max_s=float(std::max(0,ct-kHomeVisibleSlots));
                visual_scroll=std::clamp(touch_drag_start_scroll-dx/230.0f,0.0f,max_s);
                carousel_scroll=std::clamp(int(std::lround(visual_scroll)),0,std::max(0,ct-kHomeVisibleSlots));
                if(selected<carousel_scroll)selected=carousel_scroll;
                if(selected>=carousel_scroll+kHomeVisibleSlots)selected=std::min(ct-1,carousel_scroll+kHomeVisibleSlots-1);
            }else if(touch_dragging&&touch_drag_grid&&screen==Screen::AllGames&&!working&&!games.empty()){
                const int total_rows=(int(games.size())+4)/5;
                const int max_s=std::max(0,total_rows-2);
                visual_grid_scroll=std::clamp(touch_drag_start_scroll-dy/230.0f,0.0f,float(max_s));
                grid_scroll=std::clamp(int(std::lround(visual_grid_scroll)),0,max_s);
                const int cur_row=selected/5;
                if(cur_row<grid_scroll)selected=std::min(int(games.size())-1,grid_scroll*5+(selected%5));
                if(cur_row>=grid_scroll+2)selected=std::min(int(games.size())-1,(grid_scroll+1)*5+(selected%5));
            }
        }
        return {};
    }
    if(!touch_was_down)return {};
    touch_was_down=false;
    const float x=touch_last_x,y=touch_last_y;
    const bool was_drag=touch_dragging;
    const bool was_car=touch_drag_carousel;
    const bool was_grid=touch_drag_grid;
    const int pressed_dock=touch_pressed_dock;
    touch_dragging=false;
    touch_drag_carousel=false;
    touch_drag_grid=false;
    touch_pressed_dock=-1;

    if(was_drag){
        if(was_car&&screen==Screen::Library&&!working&&!games.empty()){
            const int cg=std::min<int>(int(games.size()),kHomeCarouselMax);
            const int ct=cg+(int(games.size())>kHomeCarouselMax?1:0);
            const int max_s=std::max(0,ct-kHomeVisibleSlots);
            carousel_scroll=std::clamp(int(std::lround(visual_scroll)),0,max_s);
            if(selected<carousel_scroll)selected=carousel_scroll;
            if(selected>=carousel_scroll+kHomeVisibleSlots)selected=std::min(ct-1,carousel_scroll+kHomeVisibleSlots-1);
        }else if(was_grid&&screen==Screen::AllGames&&!working&&!games.empty()){
            const int total_rows=(int(games.size())+4)/5;
            const int max_s=std::max(0,total_rows-2);
            grid_scroll=std::clamp(int(std::lround(visual_grid_scroll)),0,max_s);
            const int cur_row=selected/5;
            if(cur_row<grid_scroll)selected=std::min(int(games.size())-1,grid_scroll*5+(selected%5));
            if(cur_row>=grid_scroll+2)selected=std::min(int(games.size())-1,(grid_scroll+1)*5+(selected%5));
        }
        return {};
    }

    // Single tap handling
    if(working){
        if(x>=240.0f&&x<=1040.0f&&y>=540.0f&&y<=608.0f)cancel=true;
        return {};
    }
    if(screen==Screen::Mtp){
        const bool outside=(x<180.0f||x>1100.0f||y<78.0f||y>642.0f);
        const bool stop_bar=(x>=200.0f&&x<=1080.0f&&y>=580.0f&&y<=642.0f);
        if((outside||stop_bar)&&!mtp_stopping){Keys k;k.b=true;return update(k);}
        return {};
    }
    if(screen==Screen::Message){
        Keys k;k.b=true;return update(k);
    }
    if(screen==Screen::Options||screen==Screen::Advanced){
        if(x<110.0f||x>1170.0f||y<78.0f||y>642.0f){Keys k;k.b=true;return update(k);}
        if(games.empty()||selected>=int(games.size()))return {};
        const auto rows=screen==Screen::Options?build_options(games[selected]):build_advanced(games[selected]);
        if(y>=586.0f){Keys k;k.b=true;return update(k);}
        if(x>=526.0f&&x<=1134.0f&&y>=178.0f&&!rows.empty()){
            int& cur=(screen==Screen::Options)?cursor:adv_cursor;
            const int max_vis=6;
            const int first=cur>=max_vis?cur-max_vis+1:0;
            for(int i=first;i<std::min(first+max_vis,int(rows.size()));++i){
                const float ry=178.0f+float(i-first)*72.0f;
                if(y>=ry&&y<=ry+60.0f){
                    cur=i;
                    Keys k;k.a=true;return update(k);
                }
            }
        }
        return {};
    }
    if(screen==Screen::Settings){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){Keys k;k.b=true;return update(k);}
        if(y>=548.0f){Keys k;k.b=true;return update(k);}
        if(x>=265.0f&&x<=1015.0f){
            for(int i=0;i<7;++i){
                const float ry=184.0f+float(i)*39.0f;
                if(y>=ry&&y<=ry+34.0f){
                    settings_cursor=i;
                    Keys k;k.a=true;return update(k);
                }
            }
        }
        return {};
    }
    if(screen==Screen::Picker){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){screen=picker_return;return {};}
        if(y>=545.0f){
            if(x>=650.0f){Keys k;k.y=true;return update(k);}
            if(x>=430.0f){Keys k;k.b=true;return update(k);}
            Keys k;k.a=true;return update(k);
        }
        if(x>=265.0f&&x<=1015.0f&&!dirs.empty()){
            const int first=folder_cursor/6*6;
            for(int i=first;i<std::min(first+6,int(dirs.size()));++i){
                const float ry=229.0f+float(i-first)*47.0f;
                if(y>=ry&&y<=ry+42.0f){
                    folder_cursor=i;
                    Keys k;k.a=true;return update(k);
                }
            }
        }
        return {};
    }
    if(screen==Screen::Mods){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){Keys k;k.b=true;return update(k);}
        if(y>=540.0f){
            if(x>=760.0f){Keys k;k.b=true;return update(k);}
            if(x>=480.0f){Keys k;k.x=true;return update(k);}
            return {};
        }
        if(x>=265.0f&&x<=1015.0f&&!mod_entries.empty()){
            const int first=mods_cursor/6*6;
            for(int i=first;i<std::min(first+6,int(mod_entries.size()));++i){
                const float ry=232.0f+float(i-first)*47.0f;
                if(y>=ry&&y<=ry+41.0f){
                    mods_cursor=i;
                    Keys k;k.a=true;return update(k);
                }
            }
        }
        return {};
    }
    if(screen==Screen::UpdatePicker){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){screen=Screen::Options;return {};}
        if(y>=545.0f){
            if(x>=770.0f){Keys k;k.b=true;return update(k);}
            if(x>=510.0f){Keys k;k.x=true;return update(k);}
            return {};
        }
        if(x>=265.0f&&x<=1015.0f&&!upd_entries.empty()){
            const int first=upd_cursor/6*6;
            for(int i=first;i<std::min(first+6,int(upd_entries.size()));++i){
                const float ry=229.0f+float(i-first)*47.0f;
                if(y>=ry&&y<=ry+42.0f){
                    upd_cursor=i;
                    Keys k;k.a=true;return update(k);
                }
            }
        }
        return {};
    }
    if(screen==Screen::DeleteConfirm){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){Keys k;k.b=true;return update(k);}
        if(y>=545.0f){
            if(x>=620.0f){Keys k;k.b=true;return update(k);}
            Keys k;k.a=true;return update(k);
        }
        if(x>=265.0f&&x<=1015.0f){
            for(int i=0;i<3;++i){
                const float ry=240.0f+float(i)*74.0f;
                if(y>=ry&&y<=ry+62.0f){
                    if(delete_cursor==i){Keys k;k.a=true;return update(k);}
                    delete_cursor=i;
                    return {};
                }
            }
        }
        return {};
    }
    if(screen==Screen::Donor){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){Keys k;k.b=true;return update(k);}
        if(y>=545.0f){Keys k;k.b=true;return update(k);}
        const int total=int(donors.size())+1;
        if(x>=265.0f&&x<=1015.0f){
            const int first=donor_cursor/6*6;
            for(int i=first;i<std::min(first+6,total);++i){
                const float ry=242.0f+float(i-first)*46.0f;
                if(y>=ry&&y<=ry+40.0f){
                    donor_cursor=i;
                    Keys k;k.a=true;return update(k);
                }
            }
        }
        return {};
    }
    if(screen==Screen::Memory){
        if(x<238.0f||x>1043.0f||y<126.0f||y>602.0f){Keys k;k.b=true;return update(k);}
        if(y>=545.0f){
            if(x>=810.0f){Keys k;k.b=true;return update(k);}
            if(x>=660.0f){Keys k;k.x=true;return update(k);}
            if(x>=500.0f){Keys k;k.a=true;return update(k);}
            return {};
        }
        if(x>=265.0f&&x<=1015.0f){
            for(int i=0;i<2;++i){
                const float ry=242.0f+float(i)*73.0f;
                if(y>=ry&&y<=ry+61.0f){
                    const bool same=(memory_cursor==i);
                    memory_cursor=i;
                    if(x>=680.0f){Keys k;k.right=true;return update(k);}
                    if(same){Keys k;k.left=true;return update(k);}
                    return {};
                }
            }
        }
        return {};
    }

    // Shared top bar platform tabs (Todos / Switch 2 / Switch 1 + L / R pills)
    if(y>=28.0f&&y<=92.0f){
        if(x>=48.0f&&x<=98.0f){Keys k;k.l=true;return update(k);}
        if(x>=float(tab_x1[2])+4.0f&&x<=float(tab_x1[2])+56.0f){Keys k;k.r=true;return update(k);}
        for(int i=0;i<3;++i){
            if(x>=float(tab_x0[i])&&x<=float(tab_x1[i])){
                if(platform_tab!=i){
                    platform_tab=i;
                    auto cfg=Flow::ReadSettings(Flow::kMenuCfg);
                    cfg["platform_tab"]=platform_tab==1?"sw2":platform_tab==2?"sw1":"all";
                    Flow::WriteSettings(Flow::kMenuCfg,cfg);
                    selected=0;carousel_scroll=0;grid_scroll=0;
                    rebuild_tab_games();
                    if(screen==Screen::Library)focus_dock=games.empty();
                    snap_animations();
                }
                return {};
            }
        }
    }

    // Shared exact footer button hits (measured directly from rendered button spans)
    if(y>=652.0f){
        for(const auto& fh:footer_hits){
            if(x>=float(fh.x0)&&x<=float(fh.x1)){
                Keys k;
                if(fh.btn=="A")k.a=true;
                else if(fh.btn=="B")k.b=true;
                else if(fh.btn=="X")k.x=true;
                else if(fh.btn=="Y")k.y=true;
                return update(k);
            }
        }
        return {};
    }

    if(screen==Screen::AllGames){
        if(games.empty()||y<154.0f||y>646.0f)return {};
        const int tile_sz=198,gap_x=38,gap_y=32,pitch_y=tile_sz+gap_y;
        const int gx=(1280-(5*tile_sz+4*gap_x))/2,gy=174;
        const int total_rows=(int(games.size())+4)/5;
        const int first_row=std::max(0,int(std::floor(visual_grid_scroll))-1);
        const int last_row=std::min(total_rows-1,int(std::ceil(visual_grid_scroll))+2);
        for(int row=first_row;row<=last_row;++row){
            const float ty=float(gy)+(float(row)-visual_grid_scroll)*float(pitch_y);
            if(y<ty||y>ty+float(tile_sz))continue;
            for(int col=0;col<5;++col){
                const int i=row*5+col;
                if(i>=int(games.size()))break;
                const float tx=float(gx+col*(tile_sz+gap_x));
                if(x>=tx&&x<=tx+float(tile_sz)){
                    if(selected==i){Keys k;k.a=true;return update(k);}
                    selected=i;
                    sync_grid_scroll();
                    return {};
                }
            }
        }
        return {};
    }

    // Screen::Library (Switch 2 HOME)
    // 1. Bottom dock circles: focuses the pressed circle and opens immediately on release!
    {
        const int spacing=96,start_x=640-2*spacing,cy=566;
        for(int i=0;i<5;++i){
            const float cx=float(start_x+i*spacing);
            const float ddx=x-cx,ddy=y-float(cy);
            if(ddx*ddx+ddy*ddy<=46.0f*46.0f&&(pressed_dock<0||pressed_dock==i)){
                dock_cursor=i;
                focus_dock=true;
                snap_animations();
                if(i==0)return {Action::StartMtp,{}};
                if(i==1){picker=Flow::IsFolder(folder)?folder:"/";folders();picker_return=Screen::Library;screen=Screen::Picker;return {};}
                if(i==2){scan();focus_dock=true;dock_cursor=2;snap_animations();return {};}
                if(i==3){settings_cursor=0;screen=Screen::Settings;return {};}
                if(i==4)return {Action::Exit,{}};
            }
        }
    }

    // 2. Game carousel tiles: tap unfocused -> select; tap focused -> launch / open AllGames
    if(!games.empty()&&y>=236.0f&&y<=472.0f){
        const int tile_sz=210,gap=20,pitch=tile_sz+gap,start_x=75;
        const int cg=std::min<int>(int(games.size()),kHomeCarouselMax);
        const bool has_all=int(games.size())>kHomeCarouselMax;
        const int ct=cg+(has_all?1:0);
        const int first_draw=std::max(0,int(std::floor(visual_scroll))-1);
        const int last_draw=std::min(ct-1,int(std::ceil(visual_scroll))+kHomeVisibleSlots);
        for(int i=first_draw;i<=last_draw;++i){
            const float tx=float(start_x)+((float(i)-visual_scroll)*float(pitch));
            if(x>=tx&&x<=tx+float(tile_sz)){
                if(!focus_dock&&selected==i){
                    Keys k;k.a=true;return update(k);
                }
                focus_dock=false;
                selected=i;
                sync_carousel_scroll();
                return {};
            }
        }
    }

    return {};
}

void Menu::draw_top_bar(Canvas& c){
    int x=56;const int y=38,h=42;
    // Shoulder L pill
    round_rect(c,x,y+6,34,h-12,8,surface);
    round_outline(c,x,y+6,34,h-12,8,1,line);
    text(c,x+12,y+27,"L",13,muted);
    x+=46;

    const char* labels[]={tr("Todos","All","Todos"),"Switch 2","Switch 1"};
    const int counts[]={count_all,count_sw2,count_sw1};
    for(int i=0;i<3;++i){
        const std::string lbl=labels[i];
        const std::string cnt=std::to_string(counts[i]);
        const int ps_t=ss(16);
        const int w_lbl=font.Measure(lbl,ps_t),w_cnt=font.Measure(cnt,ps_t),w_gap=font.Measure("  ",ps_t);
        const int pw=std::max(84,int(std::lround(float(w_lbl+w_gap+w_cnt)/ui_scale))+34);
        const bool active=(i==platform_tab);
        tab_x0[i]=x;tab_x1[i]=x+pw;
        round_rect(c,x,y,pw,h,h/2,active?accent:surface);
        const u32 fg=active?ink_dark:muted;
        const u32 cnt_fg=active?MakeColor(28,44,48):MakeColor(118,126,140);
        text(c,x+17,y+27,lbl,16,fg);
        const int cnt_x=x+17+int(std::lround(float(w_lbl+w_gap)/ui_scale));
        text(c,cnt_x,y+27,cnt,16,cnt_fg);
        x+=pw+10;
    }

    // Shoulder R pill
    round_rect(c,x+2,y+6,34,h-12,8,surface);
    round_outline(c,x+2,y+6,34,h-12,8,1,line);
    text(c,x+14,y+27,"R",13,muted);

    // Right side: Switch 2 clock + battery
    int rx=1224;
    if(sys_status.battery>=0){
        const int pct=std::clamp(sys_status.battery,0,100);
        const int bw=38,bh=20,bx=rx-bw-4,by=y+(h-bh)/2;
        round_outline(c,bx,by,bw,bh,4,2,white);
        rect(c,bx+bw,by+5,4,bh-10,white);
        const int fw=std::max(2,(bw-6)*pct/100);
        const u32 bcol=sys_status.charging?accent:(pct<=15?coral_col:(pct<=30?amber_col:green_col));
        round_rect(c,bx+3,by+3,fw,bh-6,2,bcol);
        const std::string bstr=std::to_string(pct)+"%";
        const int bw_t=int(std::lround(float(font.Measure(bstr,ss(18)))/ui_scale));
        text(c,bx-12-bw_t,y+28,bstr,18,white);
        rx=bx-12-bw_t-26;
    }
    if(sys_status.hour>=0&&sys_status.minute>=0){
        char clk[16];
        std::snprintf(clk,sizeof clk,"%02d:%02d",sys_status.hour%24,sys_status.minute%60);
        const int cw_t=int(std::lround(float(font.Measure(clk,ss(18)))/ui_scale));
        text(c,rx-cw_t,y+28,clk,18,white);
    }
}

void Menu::draw_dock(Canvas& c,int focused_idx){
    const char* labels[]={
        "USB (MTP)",
        tr("Pasta","Folder","Carpeta"),
        tr("Recarregar","Refresh","Recargar"),
        tr("Ajustes","Settings","Ajustes"),
        tr("Sair","Exit","Salir")
    };
    const u32 cols[]={sky_col,amber_col,green_col,MakeColor(224,232,240),coral_col};
    const int base_r=34,spacing=96;
    const int start_x=640-2*spacing,cy=566;

    // Always keep the static unfocused dock strip cached so both idle browsing AND dock focus only redraw changed circles
    const int bx0=std::max(0,sx(start_x-base_r-12));
    const int by0=std::max(0,sy(cy-base_r-12));
    const int bx1=std::min(c.Width(),sx(start_x+4*spacing+base_r+12));
    const int by1=std::min(c.Height(),sy(cy+base_r+12));
    const int bw=std::max(1,bx1-bx0),bh=std::max(1,by1-by0);
    if(dock_cache_w!=c.Width()||dock_cache_h!=c.Height()||dock_cache.Width()!=bw||dock_cache.Height()!=bh){
        dock_cache.Resize(bw,bh);
        dock_cache.Clear(bg);
        const int saved_ox=ui_ox,saved_oy=ui_oy;
        ui_ox-=bx0;ui_oy-=by0;
        for(int i=0;i<5;++i){
            const int cx=start_x+i*spacing;
            draw_disc(dock_cache,cx,cy,base_r,surface);
            const u32 col=cols[i];
            if(i==0){
                const float w=3.0f;
                draw_line(dock_cache,float(cx),float(cy+11),float(cx),float(cy-10),w,col);
                draw_triangle(dock_cache,float(cx),float(cy-17.5f),float(cx-5.0f),float(cy-9.5f),float(cx+5.0f),float(cy-9.5f),col);
                draw_disc(dock_cache,cx,cy+12,4,col);
                draw_line(dock_cache,float(cx),float(cy+6.0f),float(cx-10.0f),float(cy-0.5f),w,col);
                draw_line(dock_cache,float(cx-10.0f),float(cy-0.5f),float(cx-10.0f),float(cy-6.0f),w,col);
                FillDisc(dock_cache,float(ui_ox)+(float(cx)-10.0f)*ui_scale,float(ui_oy)+(float(cy)-7.5f)*ui_scale,3.5f*ui_scale,col);
                draw_line(dock_cache,float(cx),float(cy+2.0f),float(cx+10.0f),float(cy-4.5f),w,col);
                draw_line(dock_cache,float(cx+10.0f),float(cy-4.5f),float(cx+10.0f),float(cy-9.0f),w,col);
                round_rect(dock_cache,cx+7,cy-14,7,7,1,col);
            }else if(i==1){
                round_rect(dock_cache,cx-15,cy-12,13,7,2,col);
                round_rect(dock_cache,cx-15,cy-8,30,20,4,col);
                rect(dock_cache,cx-12,cy-5,24,2,surface);
            }else if(i==2){
                const float fcx=float(ui_ox)+float(cx)*ui_scale;
                const float fcy=float(ui_oy)+float(cy)*ui_scale;
                const float rad_m=12.0f*ui_scale,half_t=2.1f*ui_scale;
                const float a0=0.48f,a1=5.45f;
                fill_arc_px(dock_cache,fcx,fcy,rad_m,half_t,a0,a1,col);
                const float rx=std::cos(a1),ry=std::sin(a1),tx=-ry,ty=rx;
                const float px=float(cx)+12.0f*rx,py=float(cy)+12.0f*ry;
                draw_triangle(dock_cache,px+5.2f*tx,py+5.2f*ty,px-1.8f*tx+5.4f*rx,py-1.8f*ty+5.4f*ry,px-1.8f*tx-5.4f*rx,py-1.8f*ty-5.4f*ry,col);
            }else if(i==3){
                DrawIcon(dock_cache,Icon::Gear,float(sx(cx)),float(sy(cy)),float(ss(30)),col);
            }else{
                DrawIcon(dock_cache,Icon::Power,float(sx(cx)),float(sy(cy)),float(ss(28)),col);
            }
        }
        ui_ox=saved_ox;ui_oy=saved_oy;
        dock_cache_w=c.Width();dock_cache_h=c.Height();dock_cache_x0=bx0;dock_cache_y0=by0;
    }
    {
        const u32* src=dock_cache.Data();
        u32* dst=c.Data();
        const int cw=c.Width();
        for(int row=0;row<bh;++row){
            std::memcpy(dst+static_cast<std::size_t>(dock_cache_y0+row)*cw+dock_cache_x0,
                        src+static_cast<std::size_t>(row)*bw,
                        static_cast<std::size_t>(bw)*sizeof(u32));
        }
    }

    // Only redraw individual circles that are focused or currently animating
    for(int i=0;i<5;++i){
        const bool is_f=(i==focused_idx);
        const float boost=dock_anim[i];
        if(!is_f&&boost<=0.005f)continue;
        const int cx=start_x+i*spacing;
        const int r=base_r+int(std::lround(3.0f*boost));
        const u32 circle_bg=is_f?surface_hi:surface;
        rect(c,cx-base_r-12,cy-base_r-12,(base_r+12)*2,(base_r+12)*2,bg);
        if(is_f)draw_disc(c,cx,cy,r+8,accent,r+4);
        draw_disc(c,cx,cy,r,circle_bg);
        const u32 col=cols[i];
        if(i==0){
            const float w=3.0f;
            draw_line(c,float(cx),float(cy+11),float(cx),float(cy-10),w,col);
            draw_triangle(c,float(cx),float(cy-17.5f),float(cx-5.0f),float(cy-9.5f),float(cx+5.0f),float(cy-9.5f),col);
            draw_disc(c,cx,cy+12,4,col);
            draw_line(c,float(cx),float(cy+6.0f),float(cx-10.0f),float(cy-0.5f),w,col);
            draw_line(c,float(cx-10.0f),float(cy-0.5f),float(cx-10.0f),float(cy-6.0f),w,col);
            FillDisc(c,float(ui_ox)+(float(cx)-10.0f)*ui_scale,float(ui_oy)+(float(cy)-7.5f)*ui_scale,3.5f*ui_scale,col);
            draw_line(c,float(cx),float(cy+2.0f),float(cx+10.0f),float(cy-4.5f),w,col);
            draw_line(c,float(cx+10.0f),float(cy-4.5f),float(cx+10.0f),float(cy-9.0f),w,col);
            round_rect(c,cx+7,cy-14,7,7,1,col);
        }else if(i==1){
            round_rect(c,cx-15,cy-12,13,7,2,col);
            round_rect(c,cx-15,cy-8,30,20,4,col);
            rect(c,cx-12,cy-5,24,2,circle_bg);
        }else if(i==2){
            const float fcx=float(ui_ox)+float(cx)*ui_scale;
            const float fcy=float(ui_oy)+float(cy)*ui_scale;
            const float rad_m=12.0f*ui_scale,half_t=2.1f*ui_scale;
            const float a0=0.48f,a1=5.45f;
            fill_arc_px(c,fcx,fcy,rad_m,half_t,a0,a1,col);
            const float rx=std::cos(a1),ry=std::sin(a1),tx=-ry,ty=rx;
            const float px=float(cx)+12.0f*rx,py=float(cy)+12.0f*ry;
            draw_triangle(c,px+5.2f*tx,py+5.2f*ty,px-1.8f*tx+5.4f*rx,py-1.8f*ty+5.4f*ry,px-1.8f*tx-5.4f*rx,py-1.8f*ty-5.4f*ry,col);
        }else if(i==3){
            DrawIcon(c,Icon::Gear,float(sx(cx)),float(sy(cy)),float(ss(30)),col);
        }else{
            DrawIcon(c,Icon::Power,float(sx(cx)),float(sy(cy)),float(ss(28)),col);
        }
        if(is_f){
            const int tw=int(std::lround(float(font.Measure(labels[i],ss(16)))/ui_scale));
            text(c,cx-tw/2,cy+base_r+28,labels[i],16,accent);
        }
    }
}

void Menu::draw_footer(Canvas& c,const std::vector<std::pair<std::string,std::string>>& hints,const std::string& left_text){
    footer_hits.clear();
    rect(c,56,652,1168,1,line);
    text(c,62,688,left_text,15,muted);
    int rx=1218;
    for(auto it=hints.rbegin();it!=hints.rend();++it){
        const int btn_x1=rx+8;
        const int tw=int(std::lround(float(font.Measure(it->second,ss(16)))/ui_scale));
        rx-=tw;
        text(c,rx,688,it->second,16,white);
        rx-=10+12;
        draw_button_glyph(c,rx,682,12,it->first.c_str(),white,ink_dark);
        const int btn_x0=rx-12-8;
        footer_hits.push_back({it->first,btn_x0,btn_x1});
        rx-=12+28;
    }
}

void Menu::draw(Canvas& c){
    ++frames;
    ui_scale=std::min(float(c.Width())/1280.0f,float(c.Height())/720.0f);
    if(ui_scale<=0.0f)ui_scale=1.0f;
    ui_ox=(c.Width()-int(std::lround(1280.0f*ui_scale)))/2;
    ui_oy=(c.Height()-int(std::lround(720.0f*ui_scale)))/2;
    c.Clear(bg);

    const bool in_grid=(screen==Screen::AllGames)||(screen!=Screen::Library&&options_return==Screen::AllGames&&screen!=Screen::Mtp&&screen!=Screen::Settings&&screen!=Screen::Picker);
    draw_top_bar(c);

    auto load_cover=[&](const Flow::Game& g)->const Image&{
        const std::string ikey=!g.id.empty()?g.id:g.path;
        auto [it,added]=icons.try_emplace(ikey);
        if(added&&!g.id.empty())Images::LoadFile(Flow::OnCard(std::string(Flow::kCache)+"/"+g.id+".jpg"),it->second,256);
        return it->second;
    };

    if(in_grid){
        // Clean 5-column vertically scrollable Switch 2 "All Software" grid
        if(games.empty()){
            text(c,68,260,tr("Nenhum jogo nesta categoria.","No games in this category.","No hay juegos en esta categoría."),28);
            draw_footer(c,{{"B",tr("Voltar","Back","Volver")}},"0");
        }else{
            const int sel=std::clamp(selected,0,int(games.size())-1);
            text(c,68,136,fit(games[sel].title,820,23),23,accent);
            const std::string right_cnt=std::string(tr("Todos os jogos  ·  ","All software  ·  ","Todos los juegos  ·  "))+std::to_string(games.size());
            const int rw=int(std::lround(float(font.Measure(right_cnt,ss(15)))/ui_scale));
            text(c,1212-rw,136,right_cnt,15,muted);

            const int tile_sz=198,gap_x=38,gap_y=32,pitch_y=tile_sz+gap_y,rad=16;
            const int gx=(1280-(5*tile_sz+4*gap_x))/2,gy=174;
            const int clip_top=154,clip_bot=646;
            const int total_rows=(int(games.size())+4)/5;
            const int first_row=std::max(0,int(std::floor(visual_grid_scroll))-1);
            const int last_row=std::min(total_rows-1,int(std::ceil(visual_grid_scroll))+2);
            for(int row=first_row;row<=last_row;++row){
                const int y=gy+int(std::lround((float(row)-visual_grid_scroll)*float(pitch_y)));
                if(y+tile_sz<=clip_top||y>=clip_bot)continue;
                for(int col=0;col<5;++col){
                    const int i=row*5+col;
                    if(i>=int(games.size()))break;
                    const int x=gx+col*(tile_sz+gap_x);
                    const auto& g=games[i];
                    const auto& img=load_cover(g);
                    if(!img.Empty()){
                        const std::string ckey="g:"+(!g.id.empty()?g.id:g.path);
                        draw_image(c,ckey,img,x,y,tile_sz,tile_sz,rad,clip_top,clip_bot);
                    }else{
                        round_rect_clip(c,x,y,tile_sz,tile_sz,rad,surface,clip_top,clip_bot);
                        if(y+118>=clip_top+40&&y+118<=clip_bot-12)text(c,x+78,y+118,"F",56,is_game_switch2(g)?accent:sw1_color);
                        if(y+tile_sz-20>=clip_top+16&&y+tile_sz-20<=clip_bot-8)text(c,x+14,y+tile_sz-20,fit(g.title,tile_sz-28,14),14,white);
                    }
                    if(i==sel)focus_ring(c,x,y,tile_sz,tile_sz,rad,accent,clip_top,clip_bot);
                }
            }
            // Subtle vertical scrollbar when there are more than 2 rows
            if(total_rows>2){
                const int sb_x=1234,sb_y=174,sb_h=428,sb_w=6;
                round_rect(c,sb_x,sb_y,sb_w,sb_h,3,surface);
                const float frac_vis=std::min(1.0f,2.0f/float(total_rows));
                const int thumb_h=std::max(44,int(std::lround(float(sb_h)*frac_vis)));
                const float frac_pos=std::clamp(visual_grid_scroll/float(total_rows-2),0.0f,1.0f);
                const int thumb_y=sb_y+int(std::lround(float(sb_h-thumb_h)*frac_pos));
                round_rect(c,sb_x,thumb_y,sb_w,thumb_h,3,muted);
            }
            const std::string pos_txt=std::to_string(sel+1)+" / "+std::to_string(games.size());
            draw_footer(c,{{"B",tr("Voltar","Back","Volver")},{"X",tr("Opções","Options","Opciones")},{"A",tr("Jogar","Play","Jugar")}},pos_txt);
        }
    }else{
        // Switch 2 HOME: horizontal 12-game MRU carousel with 1/4 peeking prev/next covers + "All software" tile at slot 13
        const int tile_sz=210,gap=20,pitch=tile_sz+gap,rad=18,start_x=75,tile_y=248;
        const int carousel_games=std::min<int>(int(games.size()),kHomeCarouselMax);
        const bool has_all_tile=int(games.size())>kHomeCarouselMax;
        const int carousel_total=carousel_games+(has_all_tile?1:0);

        if(games.empty()){
            title_overflows=false;
            text(c,120,250,tr("Nenhum jogo encontrado","No games found","No se encontraron juegos"),32);
            text(c,120,295,platform_tab==0
                ?tr("Escolha a pasta onde estão seus jogos na SD ou conecte via USB (MTP).","Choose your games folder on the SD card or connect via USB (MTP).","Elige la carpeta de tus juegos en la SD o conéctate por USB (MTP).")
                :tr("Use L / R para trocar de categoria ou recarregue a biblioteca.","Use L / R to switch categories or refresh the library.","Usa L / R para cambiar de pestaña o recarga la biblioteca."),19,muted);
            text(c,120,334,fit(folder,1000,16),16,accent);
        }else{
            const int first_draw=std::max(0,int(std::floor(visual_scroll))-1);
            const int last_draw=std::min(carousel_total-1,int(std::ceil(visual_scroll))+kHomeVisibleSlots);

            // Centered title above selected tile, bounded from previous tile's last quarter to next tile's first quarter (with smooth marquee if wider)
            if(!focus_dock&&selected>=0&&selected<carousel_total){
                const std::string title_str=(has_all_tile&&selected==kHomeCarouselMax)
                    ?std::string(tr("Todos os jogos","All software","Todos los juegos"))
                    :games[selected].title;
                const int sel_x=start_x+int(std::lround((visual_focus-visual_scroll)*float(pitch)));
                const int sel_cx=sel_x+tile_sz/2;
                const int left_bound=std::max(24,sel_x-gap-tile_sz/4);
                const int right_bound=std::min(1280-24,sel_x+tile_sz+gap+tile_sz/4);
                draw_marquee_title(c,title_str,sel_cx,tile_y-28,left_bound,right_bound,25,accent);
            }else{
                title_overflows=false;
            }

            for(int i=first_draw;i<=last_draw;++i){
                const int x=start_x+int(std::lround((float(i)-visual_scroll)*float(pitch)));
                if(x+tile_sz<=0||x>=1280)continue;
                const int y=tile_y;
                if(has_all_tile&&i==kHomeCarouselMax){
                    round_rect(c,x,y,tile_sz,tile_sz,rad,surface);
                    const int sq=34,sg=14;
                    const int gx0=x+(tile_sz-(2*sq+sg))/2,gy0=y+(tile_sz-(2*sq+sg))/2-10;
                    for(int rr=0;rr<2;++rr)for(int cc=0;cc<2;++cc)
                        round_rect(c,gx0+cc*(sq+sg),gy0+rr*(sq+sg),sq,sq,7,muted);
                    const char* albl=tr("Todos os jogos","All software","Todos los juegos");
                    const int aw=int(std::lround(float(font.Measure(albl,ss(15)))/ui_scale));
                    text(c,x+(tile_sz-aw)/2,y+tile_sz-26,albl,15,muted);
                }else{
                    const auto& g=games[i];
                    const auto& img=load_cover(g);
                    if(!img.Empty()){
                        const std::string ckey="h:"+(!g.id.empty()?g.id:g.path);
                        draw_image(c,ckey,img,x,y,tile_sz,tile_sz,rad);
                    }else{
                        round_rect(c,x,y,tile_sz,tile_sz,rad,surface);
                        text(c,x+84,y+122,"F",58,is_game_switch2(g)?accent:sw1_color);
                        text(c,x+14,y+tile_sz-20,fit(g.title,tile_sz-28,14),14,white);
                    }
                }
            }
            // Smoothly gliding Switch 2 focus ring drawn on top of covers
            if(!focus_dock&&selected>=0&&selected<carousel_total){
                const int fx=start_x+int(std::lround((visual_focus-visual_scroll)*float(pitch)));
                focus_ring(c,fx,tile_y,tile_sz,tile_sz,rad,accent);
            }
        }

        draw_dock(c,focus_dock?dock_cursor:-1);
        const std::string brand="FluFiNX2  ·  " NX2LINK_VERSION;
        if(focus_dock){
            draw_footer(c,{{"B",tr("Voltar","Back","Volver")},{"A",tr("Abrir","Open","Abrir")}},brand);
        }else if(has_all_tile&&selected==kHomeCarouselMax){
            draw_footer(c,{{"A",tr("Abrir","Open","Abrir")}},brand);
        }else{
            draw_footer(c,{{"X",tr("Opções","Options","Opciones")},{"A",tr("Jogar","Play","Jugar")}},brand);
        }
    }

    if(screen==Screen::Library||screen==Screen::AllGames)return;

    // Modal overlay
    dim_canvas(c);
    if(screen==Screen::Mtp){
        round_rect(c,180,78,920,564,22,panel);
        round_outline(c,180,78,920,564,22,1,line);
        text(c,214,122,tr("Modo USB (MTP)","USB Mode (MTP)","Modo USB (MTP)"),28);
        text(c,214,148,tr("Transferência de arquivos via cabo USB-C (somente USB, sem rede)","USB-C cable file transfer (USB only, no network)","Transferencia de archivos por cable USB-C (solo USB, sin red)"),15,muted);
        const char* badge_text=mtp_stopping?tr("Encerrando…","Stopping…","Deteniendo…")
            :mtp_view.state==MtpView::State::Error?tr("Erro USB","USB Error","Error USB")
            :mtp_view.state==MtpView::State::Transfer?tr("Transf. ativa","Transferring","Transfiriendo")
            :mtp_view.state==MtpView::State::Session?tr("Sessão MTP ativa","MTP Session Open","Sesión MTP activa")
            :mtp_view.state==MtpView::State::Connected?tr("USB conectado","USB Connected","USB conectado")
            :mtp_view.state==MtpView::State::WaitingCable?tr("Aguardando cabo","Waiting for cable","Esperando cable")
            :tr("Iniciando USB…","Starting USB…","Iniciando USB…");
        const u32 badge_col=mtp_stopping?amber_col
            :mtp_view.state==MtpView::State::Error?coral_col
            :mtp_view.state==MtpView::State::Transfer?accent
            :mtp_view.state==MtpView::State::Session?accent
            :mtp_view.state==MtpView::State::Connected?sky_col
            :amber_col;
        round_rect(c,822,96,246,38,19,bg);
        round_rect(c,838,110,10,10,5,badge_col);
        text(c,858,121,fit(badge_text,196,16),16,badge_col);

        round_rect(c,212,168,856,60,12,bg);
        const char* usb_label=mtp_view.usb_mps>=1024?tr("Conexão: USB 3.0 SuperSpeed","Link: USB 3.0 SuperSpeed","Conexión: USB 3.0 SuperSpeed")
            :mtp_view.usb_mps>=512?tr("Conexão: USB 2.0 High-Speed","Link: USB 2.0 High-Speed","Conexión: USB 2.0 High-Speed")
            :mtp_view.usb_mps>=64?tr("Conexão: USB 1.1 Full-Speed","Link: USB 1.1 Full-Speed","Conexión: USB 1.1 Full-Speed")
            :tr("Conexão: Nenhum PC detectado","Link: No PC detected","Conexión: Ningún PC detectado");
        text(c,232,205,usb_label,17,mtp_view.usb_mps?white:muted);
        if(mtp_view.sd_total>0){
            const std::string sd_str=std::string(tr("SD livre: ","SD free: ","SD libre: "))+Flow::HumanSize(mtp_view.sd_free)+" / "+Flow::HumanSize(mtp_view.sd_total);
            text(c,675,205,fit(sd_str,375,16),16,muted);
        }

        round_rect(c,212,242,856,122,12,bg);
        if(mtp_view.state==MtpView::State::Error){
            text(c,232,274,tr("Não foi possível iniciar o servidor USB MTP","Could not start USB MTP server","No se pudo iniciar el servidor USB MTP"),19,coral_col);
            int ey=304;
            for(const auto& row:wrap(mtp_view.error.empty()?tr("Serviço usb:ds indisponível nesta sessão.","usb:ds service unavailable in this session.","Servicio usb:ds no disponible en esta sesión."):mtp_view.error,16,816)){
                text(c,232,ey,row,16,muted);ey+=22;if(ey>354)break;
            }
        }else if(mtp_view.state==MtpView::State::Transfer){
            const char* dir_label=mtp_view.dir==MtpView::Dir::ToSwitch?"PC -> Switch":mtp_view.dir==MtpView::Dir::ToPc?"Switch -> PC":"SD -> SD";
            const u32 dir_col=mtp_view.dir==MtpView::Dir::ToSwitch?accent:sky_col;
            round_rect(c,232,257,124,26,8,surface);
            text(c,245,275,dir_label,14,dir_col);
            text(c,370,276,fit(mtp_view.filename.empty()?tr("Transferindo…","Transferring…","Transfiriendo…"):mtp_view.filename,676,19),19,white);
            round_rect(c,232,301,816,12,6,line);
            const bool known_total=mtp_view.total>0&&mtp_view.total!=UINT64_MAX;
            if(known_total){
                const float frac=std::clamp(static_cast<float>(double(mtp_view.done)/double(mtp_view.total)),0.0f,1.0f);
                round_rect(c,232,301,std::max(8,int(816.0f*frac)),12,6,accent);
            }else{
                round_rect(c,232+int((frames%90)/90.0f*616),301,200,12,6,accent);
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
            const char* info=tr("Abra \"Nintendo Switch 2\" no Explorador de arquivos do PC para copiar jogos ou pastas na SD. Ao sair com B, a biblioteca será recarregada automaticamente.",
                                "Open \"Nintendo Switch 2\" in your PC file explorer to copy games or folders to the SD card. Pressing B closes MTP and refreshes your library automatically.",
                                "Abre \"Nintendo Switch 2\" en el Explorador de archivos del PC para copiar juegos o carpetas a la SD. Al salir con B, la biblioteca se recargará automáticamente.");
            int iy=306;for(const auto& row:wrap(info,16,816)){text(c,232,iy,row,16,muted);iy+=23;if(iy>356)break;}
        }else{
            text(c,232,276,tr("Conecte o cabo USB-C ao PC","Connect the USB-C cable to your PC","Conecta el cable USB-C al PC"),20,white);
            const char* info=tr("Use um cabo USB-C de dados na porta inferior do console. O dispositivo aparecerá como armazenamento MTP padrão, sem instalar drivers adicionais.",
                                "Use a USB-C data cable in the bottom port of the console. It appears as a standard MTP device with no extra drivers required.",
                                "Usa un cable USB-C de datos en el puerto inferior de la consola. Aparecerá como dispositivo MTP estándar, sin instalar drivers adicionales.");
            int iy=306;for(const auto& row:wrap(info,16,816)){text(c,232,iy,row,16,muted);iy+=23;if(iy>356)break;}
        }

        round_rect(c,212,378,420,58,10,bg);
        text(c,232,400,tr("RECEBIDO (PC -> SD)","RECEIVED (PC -> SD)","RECIBIDO (PC -> SD)"),12,accent);
        text(c,232,424,std::to_string(mtp_view.files_to_switch)+tr(" arquivos · "," files · "," archivos · ")+Flow::HumanSize(mtp_view.bytes_to_switch),17,white);
        round_rect(c,648,378,420,58,10,bg);
        text(c,668,400,tr("ENVIADO (SD -> PC)","SENT (SD -> PC)","ENVIADO (SD -> PC)"),12,sky_col);
        text(c,668,424,std::to_string(mtp_view.files_to_pc)+tr(" arquivos · "," files · "," archivos · ")+Flow::HumanSize(mtp_view.bytes_to_pc),17,white);

        round_rect(c,212,450,856,120,12,bg);
        text(c,232,472,tr("ATIVIDADE RECENTE","RECENT ACTIVITY","ACTIVIDAD RECIENTE"),12,accent);
        if(mtp_view.logs.empty()){
            text(c,232,504,tr("Aguardando eventos USB/MTP…","Waiting for USB/MTP events…","Esperando eventos USB/MTP…"),15,muted);
        }else{
            const std::size_t max_show=4;
            const std::size_t start=mtp_view.logs.size()>max_show?mtp_view.logs.size()-max_show:0;
            int ly=498;
            for(std::size_t i=start;i<mtp_view.logs.size();++i){
                const bool is_err=mtp_view.logs[i].rfind("!!",0)==0;
                text(c,232,ly,fit(mtp_view.logs[i],816,15),15,is_err?coral_col:(i+1==mtp_view.logs.size()?white:muted));
                ly+=21;
            }
        }
        text(c,214,612,mtp_stopping
            ?tr("Encerrando transferência de arquivos com segurança…","Safely stopping file transfer…","Deteniendo la transferencia de archivos de forma segura…")
            :tr("B  Pressione B para parar a transferência de arquivos e voltar","B  Press B to stop file transfer and return","B  Pulsa B para detener la transferencia de archivos y volver"),
            18,mtp_stopping?amber_col:accent);
        return;
    }

    if(screen==Screen::Options||screen==Screen::Advanced){
        // Two-column Switch 2 Software Options sheet
        const int mx=110,my=78,mw=1060,mh=564;
        round_rect(c,mx,my,mw,mh,22,panel);
        round_outline(c,mx,my,mw,mh,22,1,line);
        text(c,mx+36,my+50,screen==Screen::Options?tr("Opções do jogo","Game options","Opciones del juego"):tr("Avançado / Diagnóstico","Advanced / Diagnostics","Avanzado / Diagnóstico"),22);
        rect(c,mx+32,my+72,mw-64,1,line);

        const auto& g=games[selected];
        // LEFT COLUMN: Game Cover + Title + Platform & Mode Pills + Technical Details
        const int lx=mx+36,ly=my+92,lw=354,cov_sz=164;
        const auto& img=load_cover(g);
        const int cov_x=lx+(lw-cov_sz)/2;
        if(!img.Empty()){
            const std::string ckey="o:"+(!g.id.empty()?g.id:g.path);
            draw_image(c,ckey,img,cov_x,ly,cov_sz,cov_sz,15);
        }else{
            round_rect(c,cov_x,ly,cov_sz,cov_sz,15,surface);
            text(c,cov_x+64,ly+100,"F",52,is_game_switch2(g)?accent:sw1_color);
        }

        const int ty=ly+cov_sz+28;
        const std::string gt=fit(g.title,lw-8,19);
        const int gtw=int(std::lround(float(font.Measure(gt,ss(19)))/ui_scale));
        text(c,lx+(lw-gtw)/2,ty,gt,19,white);

        // Platform + Mode pills (ONLY shown here in Options, keeping HOME pure!)
        const bool sw2=is_game_switch2(g);
        const char* p1=sw2?"SWITCH 2":"SWITCH 1";
        const char* p2=!g.error.empty()?tr("COMPROBAR","CHECK FILE","COMPROBAR")
            :(sw1_direct_enabled(g)||sw2_direct_enabled(g))?tr("DIRECT · PRONTO","DIRECT · READY","DIRECT · LISTO")
            :(g.is_switch1&&sw1_extracted(g))?tr("LAYEREDFS · PRONTO","LAYEREDFS · READY","LAYEREDFS · LISTO")
            :tr("SIN EXTRAER","NOT EXTRACTED","SIN EXTRAER");
        const int w1=int(std::lround(float(font.Measure(p1,ss(12)))/ui_scale))+22;
        const int w2=int(std::lround(float(font.Measure(p2,ss(12)))/ui_scale))+22;
        const int py=ty+14,px0=lx+(lw-(w1+w2+10))/2;
        round_rect(c,px0,py,w1,26,13,sw2?accent_dim:MakeColor(32,58,82));
        text(c,px0+11,py+17,p1,12,sw2?accent:sw1_color);
        const u32 p2_bg=!g.error.empty()?coral_col:((sw1_direct_enabled(g)||sw2_direct_enabled(g)||(g.is_switch1&&sw1_extracted(g)))?accent:surface_hi);
        const u32 p2_fg=(p2_bg==surface_hi)?white:ink_dark;
        round_rect(c,px0+w1+10,py,w2,26,13,p2_bg);
        text(c,px0+w1+21,py+17,p2,12,p2_fg);

        // Technical details box
        std::string ver=g.version;
        if(ver.empty()&&g.is_switch1&&sw1_extracted(g)){
            nx2link::Sw1ExtractInfo ex;
            if(nx2link::read_extracted_sw1_info(std::filesystem::u8path(Flow::OnCard(g.Folder()+"/game")),ex))ver=ex.version;
        }
        if(ver.empty())ver="—";
        std::string fmt_u=g.format;
        for(char& ch:fmt_u)ch=char(std::toupper(static_cast<unsigned char>(ch)));
        std::string sz_val=Flow::HumanSize(g.size)+" ("+fmt_u;
        if(g.parts>1)sz_val+=" · "+std::to_string(g.parts)+"P";
        if(!g.update_path.empty())sz_val+=" · +UPD";
        if(!g.dlc_paths.empty())sz_val+=" · +DLC";
        sz_val+=")";
        const std::string tid_val=g.id.empty()?"—":g.id;
        const bool uses_direct_save=(!g.is_switch1)||sw1_direct_enabled(g);
        const std::string save_val=uses_direct_save?"SD:/.../save/":"SD:/.../lfs-save/";

        const int dy=py+38;
        round_rect(c,lx,dy,lw,124,12,bg);
        const std::pair<const char*,std::string> details[]={
            {tr("Versão","Version","Versión"),ver},
            {tr("Tamanho","Size","Tamaño"),sz_val},
            {"Title ID",tid_val},
            {tr("Saves","Saves","Partidas"),save_val}
        };
        for(int i=0;i<4;++i){
            const int ry=dy+25+i*27;
            text(c,lx+16,ry,details[i].first,13,muted);
            const std::string vfit=fit(details[i].second,lw-108,13);
            const int vw=int(std::lround(float(font.Measure(vfit,ss(13)))/ui_scale));
            text(c,lx+lw-16-vw,ry,vfit,13,white);
        }

        // Vertical divider
        const int vx=lx+lw+28;
        rect(c,vx,my+88,1,mh-158,line);

        // RIGHT COLUMN: Clean contextual option rows
        const auto rows=screen==Screen::Options?build_options(g):build_advanced(g);
        const int active_cur=std::clamp(screen==Screen::Options?cursor:adv_cursor,0,std::max(0,int(rows.size())-1));
        const int rx=vx+28,rw=mx+mw-36-rx,ry=my+96;
        const int max_vis=5;
        int first=0;
        if(int(rows.size())>max_vis){
            first=std::clamp(active_cur-max_vis/2,0,int(rows.size())-max_vis);
        }
        for(int i=first;i<std::min(first+max_vis,int(rows.size()));++i){
            const int y=ry+(i-first)*72,rh=60;
            const bool is_sel=(i==active_cur);
            round_rect(c,rx,y,rw,rh,12,is_sel?surface_hi:bg);
            if(is_sel){
                round_outline(c,rx,y,rw,rh,12,3,accent);
                round_rect(c,rx+8,y+12,5,rh-24,3,accent);
            }
            const u32 main_col=rows[i].danger?coral_col:(is_sel?accent:white);
            text(c,rx+26,y+26,fit(rows[i].label,rw-40,18),18,main_col);
            text(c,rx+26,y+48,fit(rows[i].sub,rw-40,14),14,muted);
        }

        // Modal footer
        rect(c,mx+32,my+mh-56,mw-64,1,line);
        text(c,mx+36,my+mh-22,tr("A  Selecionar     ·     B  Voltar","A  Select     ·     B  Back","A  Seleccionar     ·     B  Volver"),15,muted);
        if(int(rows.size())>max_vis){
            const std::string sc=std::to_string(active_cur+1)+" / "+std::to_string(rows.size());
            const int scw=int(std::lround(float(font.Measure(sc,ss(14)))/ui_scale));
            text(c,mx+mw-36-scw,my+mh-22,sc,14,muted);
        }
        return;
    }

    // Standard centered dialog sheets (Settings, Picker, Mods, UpdatePicker, DeleteConfirm, Donor, Memory, Message)
    round_rect(c,238,126,805,476,22,panel);
    round_outline(c,238,126,805,476,22,1,line);
    if(screen==Screen::Settings){
        const char* filter_label=library_filter==1?tr("Pasta atual","Current folder","Carpeta actual"):library_filter==2?tr("Extraídos","Extracted","Extraídos"):tr("Todos","All","Todos");
        text(c,270,166,tr("Ajustes do aplicativo","App settings","Ajustes de la aplicación"),25);
        const char* s_labels[]={
            tr("Idioma do menu / Language","Menu language / Idioma","Idioma del menú / Language"),
            tr("Pasta de jogos","Games folder","Carpeta de juegos"),
            tr("Filtro de origem","Source filter","Filtro de origen"),
            tr("Idioma dos jogos (Switch 2)","Game language (Switch 2)","Idioma de los juegos (Switch 2)"),
            tr("Modo de tela Switch 1 (Direct)","Switch 1 display mode (Direct)","Modo de pantalla Switch 1 (Direct)"),
            tr("Doador manual de exploit (SW1)","Manual exploit donor (SW1)","Donante manual de exploit (SW1)"),
            tr("Auto-MTP ao conectar USB","Auto-MTP on USB connect","Auto-MTP al conectar USB")
        };
        const char* gl_val=tr(kGameLangs[game_lang].pt,kGameLangs[game_lang].en,kGameLangs[game_lang].es);
        const char* sw1_cm_val=sw1_console_mode==1?"Docked":sw1_console_mode==2?"Handheld":tr("Console (padrão)","Console (default)","Consola (por defecto)");
        const std::string s_values[]={
            nx2link::ui_lang_name(lang),
            folder,
            filter_label,
            gl_val,
            sw1_cm_val,
            allow_exploit_donors?tr("Permitido (risco!)","Allowed (risk!)","Permitido (¡riesgo!)"):tr("Bloqueado","Blocked","Bloqueado"),
            auto_mtp?tr("Ativado","Enabled","Activado"):tr("Desativado","Disabled","Desactivado")
        };
        for(int i=0;i<7;++i){
            int y=184+i*39;
            round_rect(c,265,y,750,34,8,settings_cursor==i?surface_hi:bg);
            if(settings_cursor==i)round_outline(c,265,y,750,34,8,2,accent);
            text(c,283,y+23,s_labels[i],17,settings_cursor==i?accent:white);
            text(c,765,y+23,fit(s_values[i],235,15),15,accent);
        }
        const char* s_help=settings_cursor==0
            ?tr("Altera o idioma da interface do FluFiNX2 entre Português, English e Español.","Switches the FluFiNX2 interface language between Português, English, and Español.","Cambia el idioma de la interfaz de FluFiNX2 entre Português, English y Español.")
            :settings_cursor==1
            ?tr("Escolhe a pasta do cartão SD onde ficam seus arquivos .nup, .nsp, .nsz ou .xci.","Choose the SD card folder containing your .nup, .nsp, .nsz, or .xci files.","Elige la carpeta de la tarjeta SD donde guardas tus archivos .nup, .nsp, .nsz o .xci.")
            :settings_cursor==2
            ?tr("Filtra a origem dos jogos: Todos, apenas arquivos da Pasta atual, ou apenas jogos Extraídos.","Filters game sources: All, only files in the Current folder, or only Extracted games.","Filtra el origen de los juegos: Todos, solo archivos de la Carpeta actual o solo juegos Extraídos.")
            :settings_cursor==3
            ?tr("Força o idioma informado aos jogos Switch 2 (.nup) e Switch 1 Direct. Sistema mantém o idioma padrão do console.","Overrides the language reported to Switch 2 (.nup) and Switch 1 Direct games. System keeps the console default.","Fuerza el idioma informado a los juegos de Switch 2 (.nup) y Switch 1 Direct. Sistema mantiene el idioma de la consola.")
            :settings_cursor==4
            ?tr("Padrão global para Switch 1 Direct: Console (real), Docked ou Handheld. O ajuste por jogo sempre prevalece.","Global default for Switch 1 Direct: Console (real), Docked or Handheld. Per-game override always prevails.","Modo global para Switch 1 Direct: Consola (real), Docked o Handheld. El ajuste por juego siempre prevalece.")
            :settings_cursor==5
            ?tr("Permite listar jogos de exploit na escolha MANUAL de doador. Nunca são usados no automático.","Allows exploit titles in MANUAL donor selection. Never used automatically.","Permite listar títulos de exploit en la selección MANUAL de donante. Nunca se usan en automático.")
            :tr("Abre o Modo USB (MTP) automaticamente ao conectar um cabo de dados ao PC fora do dock.","Automatically opens USB Mode (MTP) when a PC data cable is connected outside the dock.","Abre el Modo USB (MTP) automáticamente al conectar un cable de datos al PC fuera del dock.");
        int y=476;for(const auto& row:wrap(s_help,16,720)){text(c,273,y,row,16,muted);y+=23;}
        text(c,273,578,settings_cursor==1
            ?tr("A  Escolher pasta   ·   B  Voltar","A  Choose folder   ·   B  Back","A  Elegir carpeta   ·   B  Volver")
            :tr("A / Esq / Dir  Alterar   ·   B  Voltar","A / Left / Right  Change   ·   B  Back","A / Izq / Der  Cambiar   ·   B  Volver"),18,accent);
    }else if(screen==Screen::Picker){
        text(c,270,171,tr("Onde estão seus jogos?","Where are your games?","¿Dónde están tus juegos?"),28);text(c,270,207,fit(picker,730,16),16,accent);
        if(dirs.empty())text(c,273,274,tr("Nenhuma subpasta. Y seleciona esta pasta.","No subfolders. Press Y to use this folder.","Sin subcarpetas. Pulsa Y para usar esta carpeta."),19,muted);
        int first=folder_cursor/6*6;
        for(int i=first;i<std::min(first+6,int(dirs.size()));++i){int y=229+(i-first)*47;round_rect(c,265,y,750,42,8,i==folder_cursor?surface_hi:bg);if(i==folder_cursor)round_outline(c,265,y,750,42,8,2,accent);text(c,282,y+28,fit(dirs[i],705,19),19,i==folder_cursor?accent:white);}
        text(c,274,574,tr("A  Abrir   ·   B  Voltar   ·   Y  Usar esta pasta","A  Open   ·   B  Back   ·   Y  Use this folder","A  Abrir   ·   B  Volver   ·   Y  Usar esta carpeta"),18,accent);
    }else if(screen==Screen::Mods){
        const auto& g=games[selected];
        std::string sub=g.title+(g.id.empty()?"":(" · "+g.id));
        text(c,270,175,tr("Mods do jogo","Game mods","Mods del juego"),28);text(c,270,210,fit(sub,730,17),17,muted);
        int first=mods_cursor/6*6;
        for(int i=first;i<std::min(first+6,int(mod_entries.size()));++i){
            int y=232+(i-first)*47;
            const auto& m=mod_entries[i];
            const std::string label=(m.enabled?"[X] ":"[ ] ")+(m.name=="."?std::string(tr("Mods (pasta raiz)","Mods (root folder)","Mods (carpeta raíz)")):m.name);
            round_rect(c,265,y,750,41,8,i==mods_cursor?surface_hi:bg);
            if(i==mods_cursor)round_outline(c,265,y,750,41,8,2,accent);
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
            round_rect(c,265,y,750,42,8,i==upd_cursor?surface_hi:bg);
            if(i==upd_cursor)round_outline(c,265,y,750,42,8,2,accent);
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
            round_rect(c,265,y,750,62,10,delete_cursor==i?MakeColor(88,40,40):bg);
            if(delete_cursor==i)round_outline(c,265,y,750,62,10,2,coral_col);
            text(c,284,y+28,fit(opts[i].first,710,19),19,delete_cursor==i?coral_col:white);
            text(c,284,y+50,fit(opts[i].second,710,15),15,muted);
        }
        text(c,273,490,is_nup?tr("Os seus saves (save/) são sempre preservados.","Your saves (save/) are always preserved.","Tus partidas guardadas (save/) siempre se conservan.")
                             :tr("Os seus saves (lfs-save) são sempre preservados.","Your saves (lfs-save) are always preserved.","Tus partidas guardadas (lfs-save) siempre se conservan."),17,muted);
        text(c,273,574,tr("A  Confirmar exclusão   ·   B  Cancelar","A  Confirm delete   ·   B  Cancel","A  Confirmar eliminación   ·   B  Cancelar"),18,coral_col);
    }else if(screen==Screen::Donor){
        text(c,270,170,tr("Título doador (Switch 1)","Donor title (Switch 1)","Título donante (Switch 1)"),26);
        text(c,270,198,fit(games[selected].title,730,16),16,muted);
        if(!donor_reqs.empty())text(c,270,222,fit(donor_reqs,730,15),15,accent);
        const int total=int(donors.size())+1;
        const int first=donor_cursor/6*6;
        for(int i=first;i<std::min(first+6,total);++i){
            int y=242+(i-first)*46;
            std::string label=i==0?tr("Automático (recomendado)","Automatic (recommended)","Automático (recomendado)"):donors[i-1].name;
            round_rect(c,265,y,750,40,8,i==donor_cursor?surface_hi:bg);
            if(i==donor_cursor)round_outline(c,265,y,750,40,8,2,accent);
            text(c,284,y+27,fit(label,705,19),19,i==donor_cursor?accent:white);
        }
        text(c,273,574,tr("A  Selecionar doador   ·   B  Voltar","A  Select donor   ·   B  Back","A  Seleccionar donante   ·   B  Volver"),18,accent);
    }else if(screen==Screen::Memory){
        text(c,270,175,tr("Memória por jogo","Per-game memory","Memoria por juego"),28);text(c,270,210,fit(games[selected].title,730,18),18,muted);
        const char* labels[]={tr("Memória do jogo","Game memory","Memoria del juego"),tr("Reserva do carregador","Loader reservation","Reserva del cargador")};
        for(int i=0;i<2;++i){int y=242+i*73;auto value=i==0?memory.game_mb:memory.loader_mb;std::string shown=value?std::to_string(value)+" MiB":tr("Automático","Automatic","Automático");
            round_rect(c,265,y,750,61,10,memory_cursor==i?surface_hi:bg);if(memory_cursor==i)round_outline(c,265,y,750,61,10,2,accent);text(c,284,y+39,labels[i],22,memory_cursor==i?accent:white);text(c,782,y+39,shown,20,accent);}
        std::string help=memory_cursor==0
            ?tr("Limite informado ao jogo na abertura. Valores altos demais podem impedir o início. Automático mantém o padrão.","Memory limit reported to the game at launch. Values too high may prevent startup. Automatic keeps the default.","Límite informado al juego al iniciar. Valores demasiado altos pueden impedir el arranque. Automático mantiene el valor por defecto.")
            :tr("Reserva inicial para módulos e leituras. Reservar demais reduz o espaço disponível ao jogo. Automático inicia com 1536 MiB e devolve o excedente.","Initial reservation for modules and reads. Reserving too much reduces space available to the game. Automatic starts with 1536 MiB and returns unused memory.","Reserva inicial para módulos y lecturas. Reservar demasiado reduce el espacio disponible para el juego. Automático empieza con 1536 MiB y devuelve el sobrante.");
        int y=433;for(const auto& line:wrap(help,18,720)){text(c,273,y,line,18,muted);y+=28;}
        text(c,273,574,tr("Esq/Dir  Ajustar  ·  A  Salvar  ·  X  Auto  ·  B  Cancelar","Left/Right  Adjust  ·  A  Save  ·  X  Auto  ·  B  Cancel","Izq/Der  Ajustar  ·  A  Guardar  ·  X  Auto  ·  B  Cancelar"),16,accent);
    }else{
        text(c,270,180,fit(title,730,28),28);
        auto lines=message_lines();int y=228;auto first=working&&lines.size()>9?lines.size()-9:message_scroll;
        for(std::size_t j=first;j<std::min(first+9,lines.size());++j){text(c,272,y,lines[j],19,muted);y+=29;}
        if(working){round_rect(c,272,527,732,8,4,line);
            int x=progress<0?272+int((frames%90)/90.0f*530):272;
            int width=progress<0?202:int(732*std::clamp(progress,0.0f,1.0f));
            round_rect(c,x,527,width,8,4,accent);text(c,272,574,cancel?tr("Cancelando na próxima etapa segura…","Canceling at the next safe step…","Cancelando en el próximo paso seguro…"):tr("B  Cancelar ao concluir a etapa atual","B  Cancel after current step","B  Cancelar al terminar el paso actual"),17,muted);}
        else text(c,272,574,lines.size()>9?tr("A / B  Voltar   ·   Direcional  Rolar texto","A / B  Back   ·   D-pad  Scroll text","A / B  Volver   ·   Cruceta  Desplazar texto"):tr("A / B  Voltar à biblioteca","A / B  Back to library","A / B  Volver a la biblioteca"),18,accent);
    }
}
}
