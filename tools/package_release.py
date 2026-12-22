#!/usr/bin/env python3
"""Create the public updater feed and SD zip from verified build outputs only."""
from pathlib import Path
import hashlib,json,re,struct,zipfile
ROOT=Path(__file__).resolve().parents[1]

def package():
    version=re.search(r'#define NX2LINK_VERSION "([0-9]+\.[0-9]+\.[0-9]+)"',(ROOT/'include/nx2link/version.hpp').read_text(encoding='utf-8')).group(1)
    out=ROOT/'dist';nro=out/'flufinx2.nro';data=nro.read_bytes()
    if len(data)<4096 or len(data)>(128<<20):raise ValueError('NRO exceeds release size limit')
    if data[16:20]!=b'NRO0':raise ValueError('Invalid built NRO')
    image=struct.unpack_from('<I',data,24)[0];nacp,size=struct.unpack_from('<QQ',data,image+24);meta=data[image+nacp:image+nacp+size]
    if len(meta)!=0x4000 or meta[:512].split(b'\0')[0]!=b'FluFiNX2' or meta[0x3060:0x3070].split(b'\0')[0].decode()!=version:raise ValueError('Release version/title mismatch')
    sha=hashlib.sha256(data).hexdigest()
    readme=f'''FluFiNX2 {version}

Extrae la carpeta switch en la SD y abre FluFiNX2 desde hbmenu con kaiHEN activo.
Archivo: /switch/flufinx2/flufinx2.nro

Datos previos en /switch/n-launcher o /switch/nx2-link se migran automaticamente a /switch/flufinx2 mediante rename sin copiar gigabytes.
100% offline en consola (sin red ni auto-updater). ZL: USB MTP. Y: opciones por juego (Switch 1 Direct, Docked/Handheld, memoria, mods).

Codigo fuente y creditos: https://github.com/6am0gus7/FluFiNX2
Basado en N Launcher (David Kalil Braga), nx2-flow (Olmectron), kaihen-standin y kai-mtp.
'''
    archive=out/f'FluFiNX2-v{version}-Switch2.zip'
    licenses={'LICENSE':ROOT/'LICENSE','menu-GPL-2.0-or-later.txt':ROOT/'third_party/nx2-flow/menu/LICENSE','loader-MIT.txt':ROOT/'third_party/nx2-flow/loader/LICENSE','sw1-loader-MIT.txt':ROOT/'third_party/nx2-flow-sw1/loader/LICENSE','NotoSans-OFL.txt':ROOT/'third_party/noto-sans/OFL.txt','Zstandard-BSD.txt':ROOT/'third_party/zstd/LICENSE','standin-GPL-2.0-only.txt':ROOT/'third_party/kaihen-standin/LICENSE','libkaihen-ISC.txt':ROOT/'third_party/kaihen-standin/libkaihen/LICENSE','kai-mtp-ISC.txt':ROOT/'third_party/kai-mtp/LICENSE'}
    def add(z,name,body):
        info=zipfile.ZipInfo(name,(2026,1,1,0,0,0));info.compress_type=zipfile.ZIP_DEFLATED;z.writestr(info,body)
    with zipfile.ZipFile(archive,'w') as z:
        add(z,'switch/flufinx2/flufinx2.nro',data)
        add(z,'FluFiNX2-README.txt',readme.encode('utf-8'))
        for name,path in licenses.items():add(z,'FluFiNX2-LICENSES/'+name,path.read_bytes())
    names=[nro.name,archive.name]
    (out/'SHA256SUMS.txt').write_text(''.join(hashlib.sha256((out/name).read_bytes()).hexdigest()+'  '+name+'\n' for name in names),encoding='ascii',newline='\n')
    (out/'release.json').write_text(json.dumps({'version':version,'tag':'v'+version,'asset':nro.name,'bytes':len(data),'sha256':sha,'zip':archive.name},indent=2)+'\n',encoding='utf-8')
    print(json.dumps({'version':version,'nro':nro.name,'sha256':sha,'zip':archive.name}))
if __name__=='__main__':package()
