"""Source of truth for distribution layout and version checks."""
VERSION = (0, 4, 0, 0)
LABEL = '.'.join(map(str, VERSION[:3]))
TAG = 'v'+LABEL+'-alpha.1'
DRIVER = ('j19mp.sys','j19disp.dll','j19.inf')
XP = ('j19probe.exe','j19d3d.exe','j19scene.exe','j19depth.exe','j19shader.exe','j19tex.exe','j19dd7.exe')
DOS = 'j19vbe.com'
FILES = (*DRIVER,*XP,DOS)
