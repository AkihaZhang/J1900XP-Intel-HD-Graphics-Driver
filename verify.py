"""Rebuild with each XP service-pack macro, test, then compare outputs."""
from pathlib import Path
import sys, subprocess, os

if not __debug__:
    sys.exit("Please enable Python assertions.")
os.chdir(Path(__file__).resolve().parent)
from artifacts import FILES
saved = {}
for sp in ('2','3'):
    for script in ('build.py','check.py'):
        subprocess.run([sys.executable,'-u',script],env={**os.environ, 'XP_SP':sp},check=True)
    for f in FILES:
        data = (Path('build') / f).read_bytes()
        if saved.setdefault(f,data) != data:
            sys.exit('SP2 vs SP3 build mismatch: '+f)
print(f'PASS: all {len(FILES)} package files are byte-identical with XP SP2 and SP3 target macros.')
print('Windows XP SP2/SP3 boot, installation and hardware behavior remain untested.')
