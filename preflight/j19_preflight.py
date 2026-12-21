"""Summarize local J19Probe + J19VBE reports on a development machine."""
from pathlib import Path
import argparse
import re

def modes(text):
    """Recheck static miniport conditions. Never trust the printed '+' alone."""
    rows=text.splitlines()
    if len(rows)<3: return []
    hdr=re.fullmatch(r'J19VBE  VBE\(hex\)=([0-9A-F]{4}) VRAM_64K=(\d{1,5})',rows[0])
    end=re.fullmatch(r'Graphics modes listed: (\d+)  Candidates\(\+\): (\d+)  Fallback\(\?\): (\d+)  IDs: (\d+)',rows[-1])
    if not hdr or not end or int(hdr[1],16)<512 or not 1<=int(hdr[2])<=65535: return []
    if rows[1]!='MODE ATTR SIZE BPP PITCH LFB_PITCH BASE PL/MM SRC R/G/B FORMAT CAND': return []
    if len(end[4])>3 or not 0<int(end[4])<256 or int(end[4])<len(rows)-3: return []
    found=[]
    for row in rows[2:-1]:
        col=row.split()
        if len(col)!=12: continue
        mode,attr,size,depth,pitch,linear,base,layout,src,rgb,fmt,mark=col
        if not (re.fullmatch('[0-9A-F]{4}',mode) and re.fullmatch('[0-9A-F]{4}',attr)
                and re.fullmatch('[0-9A-F]{8}',base) and re.fullmatch(r'\d{1,4}x\d{1,4}',size)
                and all(re.fullmatch(r'\d{1,5}',v) for v in (depth,pitch,linear))): continue
        if (depth,rgb,fmt) not in {('16','5@11/6@5/5@0','RGB565'),
                                   ('32','8@16/8@8/8@0','XRGB8888')}: continue
        if not (256<=int(mode,16)<=511 and int(attr,16)&0x99==0x99 and layout=='1/6'): continue
        version=int(hdr[1],16)
        if version<768:
            if src!='B' or pitch!=linear or mark!='+': continue
        elif (src,mark)!=(('L','+') if int(linear) else ('F','?')): continue
        stride=int(linear) or int(pitch)
        w,h=map(int,size.split('x'))
        start=int(base,16)
        if not (640<=w<=2560 and 480<=h<=1600 and w*int(depth)//8<=stride<=16384 and
                not stride%64 and start and not start%4096 and start+stride*h<=2**32 and
                stride*h<=int(hdr[2])*65536): continue
        found.append((mark,w,h,int(depth),stride))
    return sorted(set(found))

def analyze(probe,dos=''):
    lines=probe.lstrip('\ufeff').splitlines()
    if not lines or lines[0]!='J19Probe 1.0 (x86)' or lines[-1]!='[End of report]':
        return 2,['XP 报告不完整或格式不符']
    try:
        os=lines[lines.index('[OS]')+1:lines.index('[Present PCI display controllers]')]
        devices=lines[lines.index('[Present PCI display controllers]')+1:
                      lines.index('[Modes exposed by Windows, not a VBE or GPU capability list]')]
    except ValueError:
        return 2,['缺少系统或设备段']
    version=[m[1] for line in os if (m:=re.fullmatch(r'Windows = 5\.1 build 2600 SP([23])\.0, product type 1',line))]
    if len(version)!=1 or [v for v in os if v.startswith('OS architecture')] != ['OS architecture = x86']:
        return 2,['未确认 XP SP2 / SP3 x86']
    result=['Windows XP SP'+version[0]+' x86']
    ids=[v for v in devices if v.startswith('Hardware ID = ')]
    if len(ids)!=1 or not re.fullmatch(r'Hardware ID = PCI\\VEN_8086&DEV_0F31(?:&SUBSYS_[0-9a-f]{8})?(?:&REV_[0-9a-f]{2})?',ids[0],re.I):
        return 2,result+['未确认单一 8086:0F31 显示设备，请核对设备管理器']
    result+=['目标 PCI ID 匹配，主显示设备及 CPU 型号仍需另查']
    choices=modes(dos)
    if not choices: return 1,result+['缺少有效 VBE 候选或报告不完整']
    for mark,w,h,b,p in choices:
        result.append(f'{mark} {w}×{h} {b} bpp，行距 {p} 字节')
    if not any(c[:4]==('+',800,600,32) for c in choices):
        return 1,result+['缺少 INF 默认模式的明确候选，需复核']
    return 0,result+['找到默认模式候选。尚未验证 BAR、实际输出、XP 安装和 GPU 执行。']

def load(path):
    with path.open('rb') as f:
        data=f.read(2**21+1)
    if len(data)>2**21: raise ValueError()
    return data.decode('utf-8-sig')

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('xp',type=Path)
    p.add_argument('dos',type=Path,nargs='?')
    args=p.parse_args()
    try: code,lines=analyze(load(args.xp),load(args.dos) if args.dos else '')
    except (OSError,ValueError): code,lines=2,['无法读取报告或编码不符']
    print(*lines,sep='\n')
    return code

if __name__=='__main__':
    raise SystemExit(main())
