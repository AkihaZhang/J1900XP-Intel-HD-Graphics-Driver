"""Build a clean committed tree twice and package just the checked artifacts."""
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath
import hashlib
import io
import os
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZipInfo, ZIP_STORED
from artifacts import DRIVER, XP, DOS, FILES, LABEL, TAG

BASE = Path(__file__).resolve().parent
OUTPUT = BASE/'outputs'

def git(*args):
    return subprocess.check_output(['git',*args],cwd=BASE)

def digest(data):
    return hashlib.sha256(data).hexdigest()

def wintext(s):
    return s.replace('\r\n','\n').replace('\n','\r\n').encode('utf-8-sig')

def source_tree(commit,root):
    files={}
    with ZipFile(io.BytesIO(git('archive','--format=zip',commit))) as archive:
        for info in archive.infolist():
            if info.is_dir(): continue
            name=info.filename
            path=PurePosixPath(name)
            if (path.is_absolute() or '..' in path.parts or '\\' in name or
                name.startswith('build/') or (info.external_attr>>28) not in (0,8)):
                raise ValueError('unexpected source entry '+name)
            raw=archive.read(info)
            files[name]=raw
            local=root/name
            local.parent.mkdir(parents=True,exist_ok=True)
            local.write_bytes(raw)
            if name.endswith('.sh'): local.chmod(0o755)
    return files

def zip_bytes(name,files,stamp):
    if len({p.casefold() for p in files})!=len(files):
        raise ValueError('duplicate Windows file name')
    members=dict(files)
    sums=''.join(f'{digest(blob)}  {path}\n' for path,blob in sorted(files.items()))
    members['SHA256SUMS.txt']=sums.encode('ascii')
    tmp=io.BytesIO()
    with ZipFile(tmp,'w',ZIP_STORED) as z:
        for rel,data in sorted(members.items()):
            info=ZipInfo(name+'/'+rel,stamp)
            info.create_system=3
            info.external_attr=(0o100755 if rel.endswith('.sh') else 0o100644)<<16
            z.writestr(info,data,compress_type=ZIP_STORED)
    with ZipFile(tmp) as z:
        if len(z.namelist())!=len(members) or z.testzip():
            raise ValueError('archive integrity check failed')
        for rel,data in members.items():
            if z.read(name+'/'+rel)!=data:
                raise ValueError('archived bytes differ for '+rel)
    return tmp.getvalue()

def main():
    if not __debug__: sys.exit('Assertions required')
    if git('status','--porcelain','--untracked-files=no'):
        sys.exit('Commit tracked changes first. Only HEAD is packaged.')
    commit=git('rev-parse','HEAD').decode().strip()
    ts=int(git('show','-s','--format=%ct',commit))
    stamp=datetime.fromtimestamp(ts,timezone.utc).timetuple()[:6]
    env=dict(os.environ)
    env['LLVM_MINGW']=str(Path(env.get('LLVM_MINGW',BASE.parent/'toolchain')).resolve())
    if env.get('J19_GENXML'): env['J19_GENXML']=str(Path(env['J19_GENXML']).resolve())
    with TemporaryDirectory(prefix='j19-source-') as tmp:
        root=Path(tmp)
        sources=source_tree(commit,root)
        if sources['artifacts.py']!=(BASE/'artifacts.py').read_bytes():
            raise ValueError('artifact configuration differs from HEAD')
        log=[]
        with subprocess.Popen([sys.executable,'-u','verify.py'],cwd=root,env=env,
                              stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True) as p:
            for line in p.stdout:
                print(line,end='',flush=True)
                log.append(line.rstrip())
            if p.wait(): sys.exit('Clean verification failed')
        binaries={n:(root/'build'/n).read_bytes() for n in FILES}
    expected=[f'{digest(b)}  {n}' for n,b in binaries.items()]
    if [l for l in log if re.fullmatch(r'[0-9a-f]{64}  j19\S+',l)]!=expected*2:
        sys.exit('SP2/SP3 manifests do not match the files being packed')
    summary=[f'J1900XP {TAG}  {commit}', 'Offline checks only. No XP installation or GPU results.']
    summary+=list(dict.fromkeys(l for l in log if l.startswith('PASS: ') and not l.startswith('PASS: Mesa Gen7 XML') and
                                 '/' not in l and '\\' not in l))
    summary+=['','XP SP2 and SP3 x86 artifacts',*expected]
    tools={'READ-ME.txt':wintext(sources['docs/TOOLS.txt'].decode()),
           'DOS/J19VBE.COM':binaries[DOS],
           'preflight/j19_preflight.py':sources['preflight/j19_preflight.py']}
    tools.update({'XP/'+n:binaries[n] for n in XP})
    dev={'tools/'+name:b for name,b in tools.items()}
    dev.update({'experimental-gdi/'+n:binaries[n] for n in DRIVER})
    dev.update({'src/'+name:b for name,b in sources.items()})
    dev['checks.txt']=('\r\n'.join(summary)+'\r\n').encode()
    notice=sources['docs/EXPERIMENTAL.txt'].decode()
    dev['READ-ME.txt']=wintext(notice+'\nGit commit  '+commit+'\n')
    dev['experimental-gdi/EXPERIMENTAL.txt']=wintext(notice)
    OUTPUT.mkdir(exist_ok=True)
    for kind,parts in (('diagnostics',tools),('XP-SP2-SP3-x86-dev',dev)):
        name=f'J1900XP-{LABEL}-{kind}'
        data=zip_bytes(name,parts,stamp)
        final=OUTPUT/(name+'.zip')
        tmp=final.with_suffix('.zip.part')
        tmp.write_bytes(data)
        tmp.replace(final)
        print(f'{digest(data)}  {final.name}  ({len(parts)+1} files)')

if __name__=='__main__': main()
