"""Cross build for XP SP2/SP3 x86. Runs on the host. No installation."""
from pathlib import Path
import os, sys
import subprocess
import pefile
from compat.kernel import audit
from artifacts import VERSION

if not __debug__:
    sys.exit("Use Python without -O so PE validation runs.")
os.chdir(Path(__file__).resolve().parent)
out = Path("build")
out.mkdir(exist_ok=True)
root = Path(os.environ.get("LLVM_MINGW", "../toolchain")).resolve()
tools = root/"bin"
libs = root/"i686-w64-mingw32/lib"
cc = tools/"i686-w64-mingw32-clang"
os.environ["PATH"] = str(tools)+os.pathsep+os.environ["PATH"]

def run(*args):
    subprocess.run(list(map(str, args)), check=True)

def finish(file, native):
    image = pefile.PE(str(file))
    if native:
        if file.suffix == ".sys":
            image.FILE_HEADER.Characteristics &= ~0x2000
        for sec in image.sections:
            if sec.Name.rstrip(b'\0') in (b'.text', b'.rdata', b'.data', b'.idata'):
                sec.Characteristics |= 0x08000000
    image.OPTIONAL_HEADER.CheckSum = image.generate_checksum()
    data = image.write()
    image.close()
    file.write_bytes(data)
    p = pefile.PE(data=data)
    opt = p.OPTIONAL_HEADER
    assert p.FILE_HEADER.Machine == 0x14c and opt.Magic == 0x10b
    assert opt.CheckSum == p.generate_checksum()
    assert (opt.MajorSubsystemVersion,opt.MinorSubsystemVersion) == (5,1)
    assert (opt.MajorOperatingSystemVersion,opt.MinorOperatingSystemVersion) <= (5,1)
    assert opt.AddressOfEntryPoint and (opt.Subsystem==1)==native
    if native:
        assert p.DIRECTORY_ENTRY_BASERELOC and p.VS_FIXEDFILEINFO
        fixed = p.VS_FIXEDFILEINFO[0]
        ms,ls=VERSION[0]<<16|VERSION[1],VERSION[2]<<16|VERSION[3]
        assert fixed.FileVersionMS==fixed.ProductVersionMS==ms
        assert fixed.FileVersionLS==fixed.ProductVersionLS==ls
        assert fixed.FileFlags&2  # VS_FF_PRERELEASE
    if file.name == 'j19disp.dll':
        exports = {sym.name: sym.address for sym in p.DIRECTORY_ENTRY_EXPORT.symbols}
        assert exports.get(b'DrvEnableDriver') == opt.AddressOfEntryPoint
    imports = {d.dll.decode().lower() for d in p.DIRECTORY_ENTRY_IMPORT}
    permitted = {'j19mp.sys':{'videoprt.sys'},'j19disp.dll':{'win32k.sys'},
        'j19probe.exe':{'kernel32.dll','user32.dll','advapi32.dll','ole32.dll','oleaut32.dll','setupapi.dll'},
        'j19dd7.exe':{'kernel32.dll','user32.dll'},
        'j19scene.exe':{'kernel32.dll','user32.dll'},
        'j19shader.exe':{'kernel32.dll','user32.dll'},
        'j19tex.exe':{'kernel32.dll','user32.dll'},
        'j19depth.exe':{'kernel32.dll','user32.dll'},
        'j19d3d.exe':{'kernel32.dll','user32.dll'}}
    assert imports == permitted[file.name], imports
    print(file, 'x86 XP 5.1', 'checksum OK', ', '.join(sorted(imports)),flush=True)

sp = os.environ.get('XP_SP', '2')
if sp not in ('2','3'):
    sys.exit("XP_SP must be 2 or 3")
print('Target XP SP'+sp+' x86, NTDDI_VERSION=0x05010'+sp+'00',flush=True)
common = '-std=c11 -Os -D_WIN32_WINNT=0x0501 -march=i686 -ffreestanding -fno-stack-protector -Wall -Wextra -Werror'.split()
common += ['-DWINVER=0x0501', '-DNTDDI_VERSION=0x05010'+sp+'00']
kernel = common + '-DJ19_KERNEL=1 -Idriver/inc -D_X86_=1 -mno-sse -mno-mmx -mno-80387 -Wframe-larger-than=1536 -fstack-usage -mno-stack-arg-probe -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables'.split()
for src in ['dp2/j19_dp2.c','dp2/j19_ps.c','dp2/j19_vs.c','gen7/j19_blt.c','gen7draw/j19_draw.c',
            'gtt/j19_gtt.c','submit/j19_submit.c','gen7draw/j19_target.c','ddraw/j19_dd.c','gen7pipe/j19_pipe.c']:
    obj = out/(Path(src).stem+'.o')
    run(cc,*kernel,'-c',src,'-o',obj)
    refs=subprocess.check_output([tools/'llvm-nm','--undefined-only',obj],text=True)
    expected={'_j19_blt_copy','_j19_blt_fill','_j19_blt_transfer','_j19_blt_key'} if src.startswith('submit/') else set()
    if src.endswith('/j19_dp2.c'): expected={'_j19_ps_compile','_j19_vs_compile'}
    if src.endswith('/j19_target.c'): expected={'_j19_gtt_describe'}
    if src.startswith('gen7pipe/'): expected={'_j19_draw_encode','_j19_draw_textured','_j19_draw_screen','_j19_draw_more','_j19_gtt_describe','_j19_target_color'}
    if src.startswith('ddraw/'):
        expected={'_j19_gtt_describe','_j19_blt_fill','_j19_blt_copy','_j19_blt_transfer','_j19_blt_key'}
    assert {line.split()[-1] for line in refs.splitlines()} == expected, refs
    print(obj, 'checked references')

run(cc,*kernel,'-fsyntax-only','hal/vertex_abi.c')

hal_objects=[out/(n+'.o') for n in ('j19_gtt','j19_blt','j19_dd','j19_dp2','j19_ps','j19_vs','j19_draw','j19_target','j19_pipe')]
for src in ['hal/abi.c','hal/j19_hal.c','hal/j19_d3d.c','hal/j19_owner.c',
            'hal/j19_exchange.c','engine/j19_engine.c',
            'engine/j19_flow.c','engine/j19_port.c','engine/j19_gt.c','engine/j19_window.c','gtt/j19_resident.c','gtt/j19_pool.c']:
    obj=out/(Path(src).stem+'.o')
    run(cc,*kernel,'-c',src,'-o',obj)
    hal_objects.append(obj)
for unit, name, entry, lib in [('mini','j19mp.sys','DriverEntry@8','videoprt'),
                                ('display','j19disp.dll','DrvEnableDriver@12','win32k')]:
    mp = unit == 'mini'
    obj, res = out/(unit+'.o'), out/(unit+'.res')
    run(cc,*kernel,*([] if mp else ['-Wno-cast-function-type-mismatch']),
        '-c','driver/'+unit+'.c','-o',obj)
    run(tools/'i686-w64-mingw32-windres', *(['-DMINIPORT'] if mp else []),
        '-O','res','driver/version.rc','-o',res)
    run(tools/'lld-link','/dll',*(['/driver'] if mp else ['/export:DrvEnableDriver=_DrvEnableDriver@12']),'/subsystem:native,5.01',
        '/osversion:5.1','/machine:x86','/nodefaultlib','/entry:'+entry,'/release',
        '/base:0x10000' if mp else '/base:0x100000','/timestamp:0','/out:'+str(out/name),
        obj,res,*([] if mp else hal_objects),libs/('lib'+lib+'.a'))
    finish(out/name,True)
    audit(out/name,[obj]+([] if mp else hal_objects),tools)
(out/'j19.inf').write_bytes(Path('driver/j19.inf').read_text().replace('\n','\r\n').encode('ascii'))
for unit, sub, dlls in [('probe/j19probe','windows',['setupapi','advapi32','ole32','oleaut32','wbemuuid']),
                         ('d3dtest/j19d3d','console',[]), ('d3dtest/j19scene','console',[]),
                         ('d3dtest/j19depth','console',[]), ('d3dtest/j19shader','console',[]),
                         ('d3dtest/j19tex','console',[]),
                          ('ddrawtest/j19dd7','console',[])]:
    target = out/(Path(unit).name+'.exe')
    run(cc,*common,'-s','-nostdlib','-Wl,--no-insert-timestamp,--entry,_start,--subsystem,'+sub+':5.01',
        '-Wl,--major-os-version,5,--minor-os-version,1',unit+'.c','-o',target,
        '-lkernel32','-luser32',*['-l'+lib for lib in dlls])
    finish(target,False)
os.environ['LLVM_BIN']=str(tools)
run('sh','vbecheck/build.sh')
(out/'j19vbe.com').write_bytes(Path('vbecheck/j19vbe.com').read_bytes())
print('build/j19vbe.com DOS real-mode inquiry utility')
# Test-only PE has no Win32 or kernel imports. Its entry is a regular stdcall
# function for tests/test_trace.py, not a Windows application or driver.
run(cc,*kernel,'-c','tests/trace.c','-o',out/'trace.o')
run(tools/'lld-link','/dll','/subsystem:native,5.01','/machine:x86','/nodefaultlib',
    '/entry:trace@24','/release','/base:0x180000','/timestamp:0','/out:build/trace.pe',
    *[out/(name+'.o') for name in ('trace','j19_draw','j19_dp2','j19_ps','j19_vs','j19_blt','j19_gtt','j19_submit','j19_target')])
with pefile.PE(str(out/'trace.pe')) as test:
    assert not hasattr(test,'DIRECTORY_ENTRY_IMPORT')

run(cc,*kernel,'-c','tests/trace_dd.c','-o',out/'trace_dd.o')
run(tools/'lld-link','/dll','/subsystem:native,5.01','/machine:x86','/nodefaultlib',
    '/entry:encode_dd@28','/release','/base:0x180000','/timestamp:0','/out:build/trace_dd.pe',
    *[out/(name+'.o') for name in ('trace_dd','j19_gtt','j19_blt','j19_dd')])
with pefile.PE(str(out/'trace_dd.pe')) as test:
    assert not hasattr(test,'DIRECTORY_ENTRY_IMPORT')

# Both fixtures use the product x86 HAL objects. Only hal.pe links the CPU
# queue. owner.pe models a BAR and DMA grant. Neither enters the product.
for name,entry,base,extra in [('hal','fixture','0x300000',[out/'j19_submit.o']),
                              ('owner','fixture_owner','0x81000000',[])]:
    obj=out/(name+'_fixture.o')
    run(cc,*kernel,'-c',f'tests/{name}.c','-o',obj)
    run(tools/'lld-link','/dll','/subsystem:native,5.01','/machine:x86','/nodefaultlib',
        f'/entry:{entry}@12','/release','/base:'+base,'/timestamp:0',f'/out:build/{name}.pe',
        obj,*extra,*hal_objects)
    with pefile.PE(str(out/(name+'.pe'))) as test:
        assert not hasattr(test,'DIRECTORY_ENTRY_IMPORT')
