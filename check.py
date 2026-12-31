"""One-command checks for a freshly built source tree. Never loads the driver."""
from pathlib import Path
from artifacts import FILES, VERSION
import os, sys, subprocess, shlex, hashlib

if not __debug__:
    sys.exit("Tests require assertions. Do not pass -O.")
os.chdir(Path(__file__).resolve().parent)
def run(*args):
    subprocess.run([str(i) for i in args],check=True)

compiler = shlex.split(os.environ.get('CC','cc'))
extra = shlex.split(os.environ.get('CHECK_CFLAGS',''))
for test, sources in {
    'probe': ['probe/test_parser.c'],
    'gtt': ['gtt/j19_gtt.c','gtt/test_gtt.c'],
    'pool': ['gtt/j19_gtt.c','gtt/j19_pool.c','gtt/j19_resident.c','gtt/test_pool.c'],
    'resident': ['gtt/j19_gtt.c','gtt/j19_resident.c','gtt/test_resident.c'],
    'dd': ['gtt/j19_gtt.c','gen7/j19_blt.c','ddraw/j19_dd.c','ddraw/test_dd.c'],
    'target': ['gtt/j19_gtt.c','gen7draw/j19_target.c','gen7draw/test_target.c'],
    'submit': ['gen7/j19_blt.c','submit/j19_submit.c','submit/test_submit.c'],
    'blt': ['gen7/j19_blt.c','gen7/test_blt.c'],
    'gt':['engine/j19_gt.c','engine/test_gt.c'],
    'port':['engine/j19_port.c','engine/j19_flow.c','engine/test_port.c','gtt/j19_gtt.c'],
    'window':['engine/j19_engine.c','engine/j19_flow.c','engine/test_window.c',
              'engine/j19_window.c','engine/j19_gt.c','engine/j19_port.c','gtt/j19_resident.c','gtt/j19_pool.c',
              'ddraw/j19_dd.c','gtt/j19_gtt.c','gen7/j19_blt.c','gen7draw/j19_draw.c',
              'gen7draw/j19_target.c','gen7pipe/j19_pipe.c'],
    'engine':['engine/j19_engine.c','engine/j19_flow.c','engine/test_engine.c',
              'ddraw/j19_dd.c','gtt/j19_gtt.c','gen7/j19_blt.c','gen7draw/j19_draw.c',
              'gen7draw/j19_target.c','gen7pipe/j19_pipe.c'],
    'pipe': ['gtt/j19_gtt.c','dp2/j19_dp2.c','gen7draw/j19_target.c','gen7draw/j19_draw.c',
             'gen7pipe/j19_pipe.c','gen7pipe/test_pipe.c'],
    'buffers': ['dp2/j19_dp2.c','dp2/test_buffers.c'],
    'groups': ['dp2/j19_dp2.c','dp2/test_groups.c'],
    'query': ['dp2/j19_dp2.c','dp2/test_query.c'],
    'vertex_function': ['dp2/j19_vs.c','dp2/test_vs.c'],
    'shader': ['dp2/j19_dp2.c','dp2/test_ps.c'],
    'dp2': ['dp2/j19_dp2.c','dp2/test_dp2.c'],
    'draw': ['dp2/j19_dp2.c','gen7draw/j19_draw.c','gen7draw/test_draw.c']
}.items():
    if 'dp2/j19_dp2.c' in sources: sources.extend(('dp2/j19_ps.c','dp2/j19_vs.c'))
    target=Path('build')/('test_'+test)
    run(*compiler,'-std=c11','-O2','-Wall','-Wextra','-Werror',*extra,*sources,'-o',target)
    fixtures=[f'build/{test}.fixture'] if test in ('pipe','engine') else []
    if test=='engine':
        engine_fixtures=fixtures+['build/texture.fixture','build/screen.fixture',
                                  'build/screen_tex.fixture','build/group.fixture','build/depth.fixture']
        fixtures=engine_fixtures
    run(target,*fixtures)
if os.environ.get("J19_GENXML"):
    run(sys.executable,"tests/check_genxml.py",os.environ["J19_GENXML"],*engine_fixtures)
for script in ['compat/check_xp.py','compat/test_chain.py','compat/test_kernel.py','preflight/test_preflight.py','preflight/test_reports.py',
               'tests/test_driver.py','tests/test_blit.py','tests/test_tools.py','tests/test_hal.py',
               'tests/test_ddraw.py','tests/test_stretch.py','tests/test_transfer.py','tests/test_d3dhal.py','tests/test_buffers.py','tests/test_resident.py','tests/test_eu.py',
               'tests/test_screen.py','tests/test_pixel.py','tests/test_groups.py','tests/test_depth.py','tests/test_depth_app.py','tests/test_owner.py','tests/test_query.py','tests/test_upload.py','tests/test_exchange.py','tests/test_decl.py','tests/test_layout.py',
               'tests/test_combine.py','tests/test_shader.py','tests/test_const.py','tests/test_vs.py','tests/test_shader_app.py','tests/test_texture_app.py',
               'tests/test_trace.py','tests/test_scene.py','vbecheck/test_vbe.py']:
    run(sys.executable,script)
inf=Path('build/j19.inf').read_text('ascii')
assert 'Models,NTx86.5.1,NTx86.5.2' in inf
assert not any(line.strip() and not line.startswith(';') for line in
               inf.split('[Models.NTx86.5.2]')[1].split('[')[0].splitlines())
assert inf.count('PCI')==1 and r'PCI\VEN_8086&DEV_0F31' in inf
assert 'j19mp.sys=1' in inf and 'j19disp.dll=1' in inf and 'InstalledDisplayDrivers,0x00010000,j19disp' in inf
assert Path('build/j19vbe.com').read_bytes()==Path('vbecheck/j19vbe.com').read_bytes()
assert [line.split(',')[-1] for line in inf.splitlines() if line.startswith('DriverVer=')]==[
    '.'.join(map(str, VERSION))]
for name in FILES:
    data=(Path('build')/name).read_bytes()
    print('%s  %s'%(hashlib.sha256(data).hexdigest(),name))
print('PASS. All checks offline. No XP kernel, firmware, real monitor or GPU tested.')
