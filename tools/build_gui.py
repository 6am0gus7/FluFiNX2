#!/usr/bin/env python3
"""N Launcher GUI build and previews, using the same frontend sources."""
import argparse, os, subprocess, sys
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from prepare_flow import prepare
from prepare_flow_sw1 import prepare as prepare_flow_sw1
from prepare_zbic import prepare as prepare_zbic
from bake_ui_font import bake
from build_standin import build as build_standin
EXE='.exe' if os.name=='nt' else ''  # (the SDK's tools: Windows builds carry the suffix)

def main():
    p=argparse.ArgumentParser();p.add_argument('--compiler',required=True);p.add_argument('--preview',action='store_true');p.add_argument('--sdk');p.add_argument('--support',default='');p.add_argument('--allocator',choices=['newlib','mimalloc'],default='newlib');a=p.parse_args()
    prepare();prepare_flow_sw1();bake(ROOT/'build/flow/menu/source/font_baked.h');os.chdir(ROOT)
    env=dict(os.environ);env['PATH']=str(Path(a.compiler).parent)+os.pathsep+a.support+os.pathsep+env.get('PATH','')
    def run(args):subprocess.run([str(s) for s in args],env=env,check=True)
    common=['src/gui.cpp','build/flow/menu/source/nup.cpp','build/flow/menu/source/library.cpp','build/flow/menu/source/images.cpp','src/input.cpp','src/profile.cpp','src/sw1_container.cpp']
    flags=['-std=gnu++20','-fno-char8_t','-O2','-Wall','-Iinclude','-Isrc','-Ibuild/flow/menu/source']
    out=ROOT/'build/gui';out.mkdir(parents=True,exist_ok=True)
    if a.preview:
        exe=out/'preview.exe'
        run([a.compiler,*flags,'-static','-static-libgcc','-static-libstdc++',*common,'src/gui_preview.cpp','-o',exe])
        card=out/'card';images=out/'preview'
        run([sys.executable,'tools/make_ui_fixtures.py',card])
        test=out/'gui-test.exe'
        run([a.compiler,*flags,'-static','-static-libgcc','-static-libstdc++',*common,'tests/gui_test.cpp','-o',test])
        run([test,card])
        run([exe,card,images])
        from PIL import Image
        for ppm in images.glob('*.ppm'):
            with Image.open(ppm) as image:image.save(ppm.with_suffix('.png'))
        print(images)
    else:
        if not a.sdk:p.error('--sdk required for Switch 2')
        sdk=Path(a.sdk).as_posix();env['DEVKITPRO']=sdk
        elf=out/'n-launcher.elf';mapfile=out/'n-launcher.map'
        flags+=['-fPIE','-ffunction-sections','-fdata-sections','-mcpu=cortex-a78c+crypto','-mtp=soft','-ftls-model=local-exec','-D__SWITCH__','-D__SWITCH2__',f'-specs={sdk}/libounce/switch.specs','-isystem',f'{sdk}/libounce/include','-Ithird_party/zstd','-Ibuild/generated']
        # The single user-facing NRO carries its own generic loader; no game-specific build. And the service stand-in
        # module, built from its vendored source, which it writes to the card for the LayeredFS backend.
        build_standin(sdk,a.support)
        blob=out/'runtime_blob.S';blob.write_text('.section .rodata.nl_runtime,"a"\n.balign 16\n.global nl_runtime_begin\n.global nl_runtime_end\nnl_runtime_begin:\n.incbin "dist/n-launcher-game.nro"\nnl_runtime_end:\n'
                                                  '.balign 16\n.global nl_runtime_sw1_begin\n.global nl_runtime_sw1_end\nnl_runtime_sw1_begin:\n.incbin "dist/n-launcher-sw1.nro"\nnl_runtime_sw1_end:\n'
                                                  '.balign 16\n.global nl_standin_begin\n.global nl_standin_end\nnl_standin_begin:\n.incbin "build/standin/subsdk"\nnl_standin_end:\n',encoding='ascii')
        obj=out/'runtime_blob.o';cc=Path(a.compiler).with_name('aarch64-none-elf-gcc'+EXE)
        run([cc,'-c',blob,'-o',obj])
        compat_obj=out/'compat_core.o'
        run([cc,'-c','-O2','-fPIE','-mcpu=cortex-a78c+crypto','-mtp=soft','-ffunction-sections','-fdata-sections','-DNL_COMPAT_NO_ZSTD_COMPRESS','-Ithird_party/zstd','-Ibuild/flow-sw1/menu/source','build/flow-sw1/menu/source/compat_core.c','-o',compat_obj])
        generated=prepare_zbic();zbic_obj=out/'zbic.o'
        run([cc,'-c','-O2','-fPIE','-mcpu=cortex-a78c+crypto','-mtp=soft','-ffunction-sections','-fdata-sections','-DNX2_LOADER',generated,'-o',zbic_obj])
        lfs_obj=out/'lfs_run.o'
        run([cc,'-c','-O2','-fPIE','-mcpu=cortex-a78c+crypto','-mtp=soft','-ffunction-sections','-fdata-sections','-D__SWITCH__','-D__SWITCH2__',f'-isystem',f'{sdk}/libounce/include','-Isrc/lfs','src/lfs/lfs_run.c','-o',lfs_obj])
        mtp_objs=[]
        for mtp_src in ('dataset','objdb','shared_file','status','usb_transport','mtp'):
            mobj=out/f'mtp_{mtp_src}.o'
            run([cc,'-c','-std=gnu11','-O2','-fPIE','-mcpu=cortex-a78c+crypto','-mtp=soft','-ffunction-sections','-fdata-sections','-Wall','-Wextra','-Wno-unused-parameter','-D__SWITCH__','-D__SWITCH2__',f'-isystem',f'{sdk}/libounce/include','-Isrc/mtp',f'src/mtp/{mtp_src}.c','-o',mobj])
            mtp_objs.append(mobj)
        run([a.compiler,*flags,'-Ibuild/flow-sw1/menu/source',*common,'src/sw1_compat.cpp','src/program.cpp','src/cache.cpp','src/loader_probe.cpp','src/gui_switch.cpp','src/launch_trace.cpp','src/update.cpp','src/http.cpp','src/https_switch.cpp','src/layout.cpp','build/switch2/zstd.o',compat_obj,zbic_obj,lfs_obj,*mtp_objs,obj,f'-L{sdk}/libounce/lib',f'-L{sdk}/portlibs/switch2/lib','-lkaihen','-lounce_core' if a.allocator=='newlib' else '-lnx','-Wl,--gc-sections',f'-Wl,-Map,{mapfile}','-o',elf])
        map_text=mapfile.read_text(errors='replace')
        if a.allocator=='newlib' and ('libounce_core.a' not in map_text or 'malloc_init.o' in map_text or '__mi_theap_default' in map_text):
            raise RuntimeError('Frontend allocator does not match requested newlib baseline')
        print('Frontend allocator:',a.allocator)
        version=(ROOT/'include/nx2link/version.hpp').read_text().split('"')[1]
        run([f'{sdk}/tools/bin/nacptool{EXE}','--create','N Launcher','David Kalil Braga',version,out/'app.nacp'])
        from PIL import Image,ImageDraw,ImageFont
        icon=Image.new('RGB',(256,256),(12,17,25));draw=ImageDraw.Draw(icon);draw.rounded_rectangle((28,28,228,228),radius=56,fill=(80,226,184))
        font=ImageFont.truetype(str(ROOT/'third_party/noto-sans/NotoSans.ttf'),164);draw.text((128,119),'N',font=font,anchor='mm',fill=(12,17,25));icon.save(out/'icon.jpg',quality=95)
        nro=ROOT/'dist/n-launcher.nro'
        run([f'{sdk}/tools/bin/elf2nro{EXE}',elf,nro,f'--nacp={out}/app.nacp',f'--icon={out}/icon.jpg'])
        run([sys.executable,'tools/verify_switch2_package.py',nro,mapfile])
        print(nro)
if __name__=='__main__':main()
