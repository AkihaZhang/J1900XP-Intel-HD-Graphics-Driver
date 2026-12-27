"""Check PE imports against the named x86 XP service pack exports, offline.
No binaries are executed. No package download or Windows installation.
"""
import argparse
import hashlib
import json
import re
from pathlib import Path
import pefile

ROOT=Path(__file__).resolve().parent.parent
BASELINE=Path(__file__).with_name('xp-exports.json')
PROJECT=('j19mp.sys','j19disp.dll','j19probe.exe','j19d3d.exe','j19scene.exe','j19depth.exe','j19shader.exe','j19tex.exe','j19dd7.exe')
INTEL=('igxpmp32.sys','igxprd32.dll','igxpgd32.dll','igxpdv32.dll','igxpdx32.dll','igxpco32.dll')
# Optional probes for Wine are negative environment indicators, not dependencies.
DYNAMIC={'j19d3d.exe':{'d3d9.dll':{'Direct3DCreate9'}},
         'j19scene.exe':{'d3d9.dll':{'Direct3DCreate9'}},
         'j19shader.exe':{'d3d9.dll':{'Direct3DCreate9'}},
         'j19tex.exe':{'d3d9.dll':{'Direct3DCreate9'}},
         'j19depth.exe':{'d3d9.dll':{'Direct3DCreate9'}},
         'j19dd7.exe':{'ddraw.dll':{'DirectDrawCreateEx'}},
         'j19probe.exe':{'kernel32.dll':{'GetNativeSystemInfo'}}}
ALT={'ntoskrnl.exe':'ntkrnlmp.exe','hal.dll':'halmacpi.dll'}

def pe(path):
    p=pefile.PE(str(path),fast_load=True)
    if p.FILE_HEADER.Machine!=0x14c or p.OPTIONAL_HEADER.Magic!=0x10b:
        raise ValueError('expected i386 PE32: '+path.name)
    p.parse_data_directories(directories=[0,1,2,13])
    return p

def names(p):
    return {s.name.decode('ascii') if s.name else '#'+str(s.ordinal):s
            for s in getattr(getattr(p,'DIRECTORY_ENTRY_EXPORT',None),'symbols',()) if s.address}

def imports(path):
    required={}
    with pe(path) as p:
        for table in ('DIRECTORY_ENTRY_IMPORT','DIRECTORY_ENTRY_DELAY_IMPORT'):
            for d in getattr(p,table,()):
                group=required.setdefault(d.dll.decode('ascii').lower(),set())
                for i in d.imports:
                    group.add(i.name.decode('ascii') if i.name else '#'+str(i.ordinal))
    for lib,deps in DYNAMIC.get(path.name,{}).items():
        required.setdefault(lib,set()).update(deps)
    return required

def chain(required,resolve):
    seen=set()
    failed=[]
    def follow(lib,symbol,parents):
        key=(lib,symbol)
        if key in parents:
            raise ValueError('forwarder cycle: '+lib+'!'+symbol)
        if key in seen: return
        seen.add(key)
        ok,target=resolve(lib,symbol)
        if not ok:
            failed.append(lib+'!'+symbol)
        elif target:
            module,name=target.split('.',1)
            provider=module.lower()
            follow(provider+('.exe' if provider=='ntoskrnl' else '.dll'),name,parents|{key})
        if lib in ALT:
            follow(ALT[lib],symbol,parents|{key})
    for lib,items in required.items():
        for name in items:
            follow(lib,name,set())
    return sorted(failed)

def inspect(directory,images):
    files={f.name.lower():f for f in directory.iterdir() if f.is_file()}
    info={}
    tables={}
    def resolve(lib,sym):
        if lib not in tables:
            path=files[lib]
            with pe(path) as p:
                f=p.VS_FIXEDFILEINFO[0]
                ver=(f.FileVersionMS>>16,f.FileVersionMS&65535,f.FileVersionLS>>16,f.FileVersionLS&65535)
                tables[lib]={k:v.forwarder for k,v in names(p).items()}
                info[lib]={'version':'.'.join(map(str,ver)), 'sha256':hashlib.sha256(path.read_bytes()).hexdigest(),
                           'checked':set(),'forwarded':{}}
        if sym not in tables[lib]: return False,None
        info[lib]['checked'].add(sym)
        value=tables[lib][sym]
        if value:
            info[lib]['forwarded'][sym]=value.decode('ascii')
        return True,info[lib]['forwarded'].get(sym)
    for path in images:
        chain(imports(path),resolve)
    for record in info.values(): record['checked']=sorted(record['checked'])
    return info

def verify(info,images):
    def resolve(lib,sym):
        table=info.get(lib,{})
        return sym in table.get('checked',()),table.get('forwarded',{}).get(sym)
    failures=[]
    for f in images:
        need=imports(f)
        misses=chain(need,resolve)
        if misses: failures.append(f.name)
        print(' ',f.name,sum(map(len,need.values())),'required',', '.join(misses) if misses else 'OK')
    return failures

def summarize_intel(folder):
    inf=(folder/'igxp32.inf').read_text('latin1')
    print('INF',sorted(set(re.findall(r'VEN_8086&DEV_([0-9A-Fa-f]{4})',inf,re.I))))
    for name in INTEL:
        path=folder/name
        with pe(path) as p:
            print(name,hashlib.sha256(path.read_bytes()).hexdigest(),sorted(names(p)))
            print({k:len(v) for k,v in imports(path).items()})

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sp2',type=Path,help='flat directory of expanded KB835935 x86 system files')
    parser.add_argument('--sp3',type=Path,help='flat directory of expanded KB936929 x86 system files')
    parser.add_argument('--intel',type=Path,help='local Intel 5437 Graphics folder, metadata only')
    parser.add_argument('--write',type=Path,help='write a new project-only compatibility snapshot')
    args=parser.parse_args()
    project=[ROOT/'build'/i for i in PROJECT]
    sources={k:v for k,v in [('SP2',args.sp2),('SP3',args.sp3)] if v}
    if not sources and (args.intel or args.write): parser.error('provide service pack files')
    if args.write and len(sources)!=2: parser.error('both service packs are required')
    data={k:inspect(path,project) for k,path in sources.items()} if sources else json.loads(BASELINE.read_text())
    if not sources and set(data)!={'SP2','SP3'}: raise SystemExit('missing service pack')
    failed=[]
    if args.intel: summarize_intel(args.intel)
    for sp,info in data.items():
        print(sp,'direct imports and declared dynamic APIs' if sources else 'frozen project import checks')
        suffix={'SP2':'.2600.2180','SP3':'.2600.5512'}[sp]
        if not all(v['version'].endswith(suffix) for v in info.values()):
            raise SystemExit('Unexpected system file versions for '+sp)
        failed.extend(verify(info,project))
        if args.intel:
            intel=[args.intel/i for i in INTEL]
            print(' Intel 5437 sample, static imports only')
            failed.extend(verify(inspect(sources[sp],intel),intel))
    if failed: raise SystemExit('Unchecked imports: '+', '.join(sorted(set(failed))))
    if args.write: args.write.write_text(json.dumps(data,sort_keys=True,indent=2)+'\n')

if __name__=='__main__':
    main()
