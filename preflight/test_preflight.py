import contextlib,io,runpy
from pathlib import Path
from j19_preflight import analyze,modes

with contextlib.redirect_stdout(io.StringIO()):
    dos=runpy.run_path(str(Path(__file__).resolve().parents[1]/'vbecheck'/'test_vbe.py'))['run']
xp="""\ufeffJ19Probe 1.0 (x86)
[OS]
Windows = 5.1 build 2600 SP2.0, product type 1
OS architecture = x86

[Present PCI display controllers]
Controller 1
Hardware ID = PCI\\VEN_8086&DEV_0F31&SUBSYS_ABCD1234&REV_0E
Driver name = PRIVATE

[Modes exposed by Windows, not a VBE or GPU capability list]

[End of report]
"""
ok=dos('one',width=800,height=600,linear=3200)[1]
for ver in ['v2','v3']:
    rpt=dos(ver)[1]
    assert len(modes(rpt))==2,rpt
    assert analyze(xp,rpt)[0]==1
for sp in ('2','3'):
    code,report=analyze(xp.replace('SP2','SP'+sp),ok)
    assert code==0 and 'PRIVATE' not in str(report),(report,ok)
for old,new in [('0F31','0F310'),('0F31','0162'),('SP2','SP1'),('x86','x64'),('End','Partial')]:
    assert analyze(xp.replace(old,new),ok)[0]==2
for rpt in ['',ok.replace('3200','64'),ok.replace('8@16','8@20'),ok.replace('IDs: 1','IDs: 256'),
            ok.replace('E0000000','FFFFFFFC'),ok.split('Graphics modes')[0]]:
    assert analyze(xp,rpt)[0]==1
print('PASS: XP inventory + actual DOS program in simulated VBE 2/3, no device approval')
