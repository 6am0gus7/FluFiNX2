// SPDX-License-Identifier: MIT
#include "nx2link/cache.hpp"
#include "nx2link/i18n.hpp"
#include "nx2link/stream_hash.hpp"
#include "archive.hpp"
#include <fstream>
#include <sstream>
#include <iomanip>
#include <set>
#ifdef __SWITCH__
#include <switch.h>
#endif
namespace nx2link {
namespace {
using archive_detail::File;using archive_detail::bad;
std::string hex(const std::array<uint8_t,32>& bytes){std::ostringstream s;s<<std::hex<<std::setfill('0');for(auto b:bytes)s<<std::setw(2)<<unsigned(b);return s.str();}
std::string part_name(uint64_t i){char name[32];std::snprintf(name,sizeof name,"%04llu.bin",static_cast<unsigned long long>(i));return name;}
std::array<uint8_t,48> marker(const File& f,uint64_t chunk){
    std::array<uint8_t,48> out{};std::memcpy(out.data(),"NLC1",4);
    for(unsigned i=0;i<4;++i)out[4+i]=uint8_t(chunk>>(8*i));
    for(unsigned i=0;i<8;++i)out[8+i]=uint8_t(f.size>>(8*i));
    std::copy(f.hash.begin(),f.hash.end(),out.begin()+16);return out;
}
bool ready(const std::filesystem::path& dir,const File& f,uint64_t chunk){
    std::ifstream in(dir/"complete",std::ios::binary);std::array<uint8_t,48> bytes{};in.read(reinterpret_cast<char*>(bytes.data()),48);
    if(in.gcount()!=48||bytes!=marker(f,chunk))return false;
    for(uint64_t off=0,i=0;off<f.size;off+=chunk,++i){std::error_code ec;auto size=std::filesystem::file_size(dir/part_name(i),ec);if(ec||size!=std::min(chunk,f.size-off))return false;}
    return true;
}
void unpack(const Input& input,const File& f,const std::filesystem::path& dir,uint64_t chunk,const std::function<void(uint64_t)>& report){
    std::filesystem::create_directories(dir);std::filesystem::remove(dir/"complete");
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> z(ZSTD_createDCtx(),ZSTD_freeDCtx);if(!z)bad(tr("Sem memória para descompressão","Out of memory for decompression","Sin memoria para descomprimir"));
    if(ZSTD_isError(ZSTD_DCtx_setParameter(z.get(),ZSTD_d_windowLogMax,26)))bad(tr("Falha ao limitar memória Zstd","Failed to set Zstd memory limit","Error al limitar la memoria de Zstd"));
    std::vector<uint8_t> packed(1<<20),plain(1<<20);StreamHash sha;std::ofstream out;uint64_t total=0,written=0,part=0;size_t left=1;
    for(uint64_t pos=0;pos<f.stored;){
        auto n=std::min<uint64_t>(packed.size(),f.stored-pos);input.read(f.at+pos,packed.data(),size_t(n));pos+=n;ZSTD_inBuffer from{packed.data(),size_t(n),0};
        size_t produced=plain.size();
        while(from.pos<from.size || (produced==plain.size() && left)){
            auto previous=from.pos;ZSTD_outBuffer to{plain.data(),plain.size(),0};left=ZSTD_decompressStream(z.get(),&to,&from);
            if(ZSTD_isError(left))bad(std::string("Zstd: ")+ZSTD_getErrorName(left));
            if(to.pos>f.size-total)bad(tr("Arquivo descomprimido excede o tamanho declarado","Decompressed file exceeds declared size","El archivo descomprimido supera el tamaño declarado"));
            sha.update(plain.data(),to.pos);size_t at=0;
            while(at<to.pos){
                if(!out.is_open()){out.open(dir/part_name(part++),std::ios::binary|std::ios::trunc);if(!out)bad(tr("Não foi possível criar parte do cache","Could not create cache part","No se pudo crear la parte de caché"));written=0;}
                auto take=std::min<uint64_t>(to.pos-at,chunk-written);out.write(reinterpret_cast<const char*>(plain.data()+at),std::streamsize(take));if(!out)bad(tr("Falha ao gravar cache no SD","Failed to write cache to SD","Error al escribir la caché en la SD"));
                at+=size_t(take);written+=take;if(written==chunk){out.close();if(!out)bad(tr("Falha ao fechar parte do cache","Failed to close cache part","Error al cerrar la parte de caché"));}
            }
            total+=to.pos;produced=to.pos;report(total);
            if(!left&&(pos!=f.stored||from.pos!=from.size))bad(tr("Dados adicionais após frame Zstd","Trailing data after Zstd frame","Datos adicionales tras el frame Zstd"));
            if(!to.pos&&from.pos==previous){if(from.pos==from.size)break;bad(tr("Descompressão sem progresso","Decompression made no progress","La descompresión no avanza"));}
        }
    }
    if(left||total!=f.size)bad(tr("Arquivo Zstd incompleto","Incomplete Zstd file","Archivo Zstd incompleto"));
    if(out.is_open()){out.close();if(!out)bad(tr("Falha ao fechar cache","Failed to close cache","Error al cerrar la caché"));}
    if(sha.finish()!=f.hash)bad(tr("SHA-256 do conteúdo não confere; cache incompleto preservado para diagnóstico","Content SHA-256 mismatch; incomplete cache preserved for diagnostics","El SHA-256 del contenido no coincide; caché incompleta conservada para diagnóstico"));
    auto bytes=marker(f,chunk);std::ofstream complete(dir/"complete",std::ios::binary|std::ios::trunc);complete.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());complete.close();if(!complete)bad(tr("Falha ao confirmar cache","Failed to finalize cache","Error al confirmar la caché"));
}
}
unsigned prepare_cache(const Input& input,const std::filesystem::path& root,const std::function<void(const std::string&,double)>& report,uint64_t threshold,uint64_t chunk){
    if(!chunk||chunk>0x40000000ull)bad(tr("Tamanho de parte de cache inválido","Invalid cache part size","Tamaño de parte de caché no válido"));
    archive_detail::Archive archive(input);auto files=archive.romfs();std::vector<std::pair<std::string,File>> chosen;std::set<std::string> seen;uint64_t needed=0;
    std::filesystem::create_directories(root);
    for(auto& [name,index]:files){auto f=archive.file(index);if(f.codec!=1||f.size<=threshold||!seen.insert(hex(f.hash)).second)continue;chosen.emplace_back(name,f);
        if(!ready(root/hex(f.hash),f,chunk)){if(UINT64_MAX-needed<f.size)bad(tr("Cache excede limite de tamanho","Cache exceeds size limit","La caché supera el límite de tamaño"));needed+=f.size;}}
    // Discard only known files from our own interrupted staging directory. No recursive removal.
    for(auto& item:chosen){auto& f=item.second;auto stage=root/(hex(f.hash)+".partial");
        if(ready(root/hex(f.hash),f,chunk)||!std::filesystem::exists(stage))continue;
        std::filesystem::remove(stage/"complete");
        for(uint64_t off=0,i=0;off<f.size;off+=chunk,++i)std::filesystem::remove(stage/part_name(i));
    }
    uint64_t available;
#ifdef __SWITCH__
    s64 free_bytes=0;auto* sd=fsdevGetDeviceFileSystem("sdmc");
    if(!sd||R_FAILED(fsFsGetFreeSpace(sd,"/",&free_bytes))||free_bytes<0)bad(tr("Não foi possível consultar o espaço livre no SD","Could not query free SD card space","No se pudo consultar el espacio libre en la SD"));
    available=uint64_t(free_bytes);
#else
    available=std::filesystem::space(root).available;
#endif
    if(needed && (needed>available||available-needed<(32ull<<20)))bad(tr("Espaço insuficiente no SD para o cache descomprimido. O NUP original foi preservado.","Not enough free SD space for the decompressed cache. The original NUP was preserved.","Espacio insuficiente en la SD para la caché descomprimida. Se conservó el NUP original."));
    for(size_t i=0;i<chosen.size();++i){auto& [name,f]=chosen[i];auto final=root/hex(f.hash);
        if(ready(final,f,chunk)){report(std::string(tr("Cache disponível: ","Cache ready: ","Caché disponible: "))+name,double(i+1)/chosen.size());continue;}
        if(std::filesystem::exists(final))bad(tr("Cache existente incompleto. Preserve os registros antes de remover a pasta indicada pelo hash.","Existing cache is incomplete. Preserve logs before removing the folder named by its hash.","La caché existente está incompleta. Conserva los registros antes de eliminar la carpeta indicada por su hash."));
        auto stage=root/(hex(f.hash)+".partial");
        unpack(input,f,stage,chunk,[&](uint64_t n){report(std::string(tr("Preparando cache ","Preparing cache ","Preparando caché "))+std::to_string(i+1)+"/"+std::to_string(chosen.size())+": "+name+"\n"+std::to_string(n>>20)+" / "+std::to_string(f.size>>20)+" MiB",(double(i)+double(n)/double(f.size))/chosen.size());});
        std::filesystem::rename(stage,final);report(std::string(tr("Cache verificado: ","Cache verified: ","Caché verificada: "))+name,double(i+1)/chosen.size());
    }
    return unsigned(chosen.size());
}
}
