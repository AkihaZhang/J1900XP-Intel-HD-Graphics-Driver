"""Optional independent Gen7 packet check using Mesa's pinned XML (not bundled)."""
from hashlib import sha256
from pathlib import Path
from xml.etree import ElementTree as ET
import sys

XML_SHA256 = 'f75f4a73967b9c518d3240f8574ef8fb29bbfc86185ae88f29d524cd8e6dd59d'
STATES = {0x40:'RENDER_SURFACE_STATE', 0x80:'BINDING_TABLE_STATE', 0xc0:'SF_CLIP_VIEWPORT',
          0x100:'CC_VIEWPORT', 0x120:'SCISSOR_RECT', 0x140:'BLEND_STATE_ENTRY',
          0x180:'DEPTH_STENCIL_STATE', 0x1c0:'COLOR_CALC_STATE'}

def index_xml(path):
    data = Path(path).read_bytes()
    if sha256(data).hexdigest() != XML_SHA256:
        sys.exit("Expected mesa-22.3.6/src/intel/genxml/gen7.xml")
    root = ET.fromstring(data)
    structs = {e.get('name'):e for e in root.findall('struct')}
    commands = {}
    for e in root.findall('instruction'):
        header = 0
        for f in e.findall('field'):
            if f.get('default') and int(f.get('start')) >= 16 and int(f.get('end')) < 32:
                header |= int(f.get('default'),0) << int(f.get('start'))
        if e.get('name').startswith(('3D', 'PIPE_', 'PIPELINE_', 'STATE_BASE_', 'MI_BATCH_BUFFER_END')):
            assert header not in commands, e.get('name')
            commands[header] = e
    return structs, commands

def fields(structs, e, bits, start=0):
    for f in e:
        if f.tag == 'group':
            base, width = int(f.get('start')), int(f.get('size'))
            count = int(f.get('count'))
            if count == 0:
                count, extra = divmod(bits-base, width)
                assert count and extra == 0
            for i in range(count):
                yield from fields(structs,f,width,start+base+i*width)
        if f.tag == 'field':
            pos, end = int(f.get('start')), int(f.get('end'))
            assert end < bits, (f.get('name'), end, bits)
            sub = structs.get(f.get('type'))
            if sub is not None:
                yield from fields(structs,sub,end-pos+1,start+pos)
            else:
                yield f, start+pos, end-pos+1

def unpack(structs, e, data):
    name = e.get('name')
    bits = len(data)*8
    word = int.from_bytes(data, 'little')
    values, used = {}, 0
    for f, shift, width in fields(structs,e,bits):
        mask = (1 << width)-1
        val = (word >> shift) & mask
        key, kind = f.get('name'), f.get('type')
        used |= mask << shift
        if f.get('nonzero') == 'true':
            assert val, (name, key, shift, 'nonzero')
        if kind in ('mbz','mbo'):
            assert val == (mask if kind=='mbo' else 0), (name, shift, kind)
        if key == 'DWord Length':
            assert val+int(e.get('bias')) == len(data)//4, (name, val)
        elif f.get('default') is not None:
            assert val == int(f.get('default'),0), (name, key, val, f.get('default'))
        if kind in ('address', 'offset'):
            val <<= shift % 32
        values.setdefault(key, []).append(val)
    assert not word & ~used, (name, 'reserved bits', hex(word & ~used))
    return values

def decode(tables, data, textured=False):
    structs, commands = tables
    assert len(data)==12288
    result = {}
    for off, name in STATES.items():
        e = structs[name]
        result[name]=[unpack(structs,e,data[off:off+4*int(e.get('length'))])]
    if textured:
        for off,name in [(0x84,'BINDING_TABLE_STATE'),(0x700,'RENDER_SURFACE_STATE'),
                         (0x740,'SAMPLER_STATE')]:
            e=structs[name]
            result.setdefault(name,[]).append(unpack(structs,e,data[off:off+4*int(e.get('length'))]))
    cursor = 4096
    order=[]
    while cursor < 8192:
        word = int.from_bytes(data[cursor:cursor+4],'little')
        e = commands.get(word & 0xffff0000)
        assert e is not None, (hex(word),hex(cursor))
        name = e.get('name')
        order.append(name)
        n = int(e.get('length') or ((word&255)+int(e.get('bias'))))
        assert n > 0 and cursor+4*n<=8192
        result.setdefault(name,[]).append(unpack(structs,e,data[cursor:cursor+4*n]))
        cursor += n*4
        if name=='MI_BATCH_BUFFER_END':
            break
    assert 'MI_BATCH_BUFFER_END' in result and not any(data[cursor:])
    pc='PIPE_CONTROL'
    assert order[:4]==[pc,pc,'PIPELINE_SELECT','STATE_BASE_ADDRESS']
    ps=order.index('3DSTATE_PUSH_CONSTANT_ALLOC_PS')
    assert order[ps+1:ps+3]==[pc,'3DSTATE_URB_VS']
    assert order[-3:]==['3DPRIMITIVE',pc,'MI_BATCH_BUFFER_END']
    depth=order.index('3DSTATE_DEPTH_BUFFER')
    assert order[depth-3:depth]==[pc]*3
    for stage in ('VS','HS','DS','GS','PS'):
        assert ps<order.index('3DSTATE_CONSTANT_'+stage)<len(order)-3
    return result


def validate(tables,data,textured=False,screen=False,triangles=1,depth=False):
    decoded = decode(tables,data,textured)
    def check(name, key, value, idx=0):
        if name not in decoded:
            name='3DSTATE_'+name
        actual=decoded[name][idx][key]
        assert actual==(value if isinstance(value,list) else [value]), (name,key,actual,value)
    base=0x104000
    for prefix in ('General State','Dynamic State','Indirect Object','Instruction','Surface State'):
        check('STATE_BASE_ADDRESS',prefix+' Base Address',base)
        check('STATE_BASE_ADDRESS',prefix+' Base Address Modify Enable',1)
        check('STATE_BASE_ADDRESS',prefix+' MOCS',1)
        if prefix!='Surface State':
            check('STATE_BASE_ADDRESS',prefix+' Access Upper Bound',base+4096)
            check('STATE_BASE_ADDRESS',prefix+' Access Upper Bound Modify Enable',1)
    check('BINDING_TABLE_POINTERS_PS','Pointer to PS Binding Table',0x80)
    check('BINDING_TABLE_STATE','Surface State Pointer',0x40)
    check('RENDER_SURFACE_STATE','Surface Base Address',0x109000)
    check('RENDER_SURFACE_STATE','Surface Format',192)
    check('RENDER_SURFACE_STATE','Surface Pitch',255)
    check('MULTISAMPLE','Pixel Location',1)
    check('URB_VS','VS URB Starting Address',1)
    check('URB_VS','VS Number of URB Entries',64)
    check('URB_VS','VS URB Entry Allocation Size',1)
    check('PUSH_CONSTANT_ALLOC_VS','Constant Buffer Size',8)
    check('CONSTANT_VS','Read Length',[0 if screen else 6,0,0,0])
    check('CONSTANT_VS','Buffer',[0 if screen else base+0x200,0,0,0])
    check('CLIP','Clip Enable',1)
    check('CLIP','API Mode',1)
    check('CLIP','Clip Mode',4 if screen else 0)
    check('CLIP','Perspective Divide Disable',int(screen))
    check('CLIP','Viewport XY Clip Test Enable',int(not screen))
    check('CLIP','Viewport Z Clip Test Enable',int(not screen))
    check('SF','Viewport Transform Enable',int(not screen))
    check('SF','Depth Buffer Surface Format',5 if depth else 1)
    check('DEPTH_BUFFER','Surface Format',5 if depth else 1)
    check('DEPTH_BUFFER','Surface Type',1 if depth else 7)
    check('DEPTH_BUFFER','Surface Base Address',0x11a000 if depth else 0)
    check('DEPTH_BUFFER','Surface Pitch',127 if depth else 0)
    for key in ('Width','Height'): check('DEPTH_BUFFER',key,63 if depth else 0)
    for key in ('Hierarchical Depth Buffer Enable','Stencil Write Enable','Depth','LOD'):
        check('DEPTH_BUFFER',key,0)
    check('DEPTH_BUFFER','MOCS',1)
    check('DEPTH_BUFFER','Depth Write Enable',int(depth))
    check('DEPTH_STENCIL_STATE','Depth Test Enable',int(depth))
    check('DEPTH_STENCIL_STATE','Depth Buffer Write Enable',int(depth))
    check('DEPTH_STENCIL_STATE','Depth Test Function',0)
    check('VS','Kernel Start Pointer',0x300)
    check('VS','Dispatch GRF Start Register For URB Data',1)
    check('PS','Kernel Start Pointer 0',0x440)
    check('PS','Dispatch GRF Start Register For Constant/Setup Data 0',4)
    check('PS','8 Pixel Dispatch Enable',1)
    check('SBE','Vertex URB Entry Read Offset',1)
    check('WM','Barycentric Interpolation Mode',1)
    cutout=bool(textured and screen)
    check('WM','Pixel Shader Kills Pixel',int(cutout))
    check('BLEND_STATE_ENTRY','Alpha Test Enable',int(cutout))
    check('BLEND_STATE_ENTRY','Alpha Test Function',5 if cutout else 0)
    check('COLOR_CALC_STATE','Alpha Test Format',0)
    check('COLOR_CALC_STATE','Alpha Reference Value As UNORM8',127 if cutout else 0)
    check('SF','Scissor Rectangle Enable',1)
    rect=(3,9,46,54) if cutout else (0,0,63,63)
    for k,v in zip(('X Min','Y Min','X Max','Y Max'),rect):
        check('SCISSOR_RECT','Scissor Rectangle '+k,v)
    vb=base+(0x600 if triangles==1 else 0x800)
    check('VERTEX_BUFFERS','Buffer Starting Address',vb)
    pos=16 if screen else 12
    stride=pos+4+8*textured
    check('VERTEX_BUFFERS','End Address',vb+3*stride*triangles-1)
    check('VERTEX_BUFFERS','Buffer Pitch',stride)
    check('VERTEX_ELEMENTS','Source Element Offset',[0,pos]+[pos+4]*textured)
    check('VERTEX_ELEMENTS','Source Element Format',[0 if screen else 64,199]+[133]*textured)
    check('VERTEX_ELEMENTS','Component 0 Control',[1]*(2+textured))
    check('VERTEX_ELEMENTS','Component 1 Control',[1]*(2+textured))
    check('VERTEX_ELEMENTS','Component 2 Control',[1,1]+[2]*textured)
    check('VERTEX_ELEMENTS','Component 3 Control',[1 if screen else 3,1]+[3]*textured)
    check('PS','Sampler Count',int(textured))
    check('PS','Binding Table Entry Count',1+textured)
    check('SBE','Number of SF Output Attributes',1+textured)
    check('VS','Vertex URB Entry Read Length',1+textured)
    check('SAMPLER_STATE_POINTERS_PS','Pointer to PS Sampler State',0x740 if textured else 0)
    if textured:
        check('BINDING_TABLE_STATE','Surface State Pointer',0x700,1)
        check('RENDER_SURFACE_STATE','Surface Base Address',0x116000,1)
        check('RENDER_SURFACE_STATE','Surface Format',192,1)
        check('RENDER_SURFACE_STATE','Width',14,1)
        check('RENDER_SURFACE_STATE','Height',62,1)
        check('RENDER_SURFACE_STATE','Surface Pitch',63,1)
        check('SAMPLER_STATE','Min Mode Filter',1)
        check('SAMPLER_STATE','Mag Mode Filter',0)
        check('SAMPLER_STATE','TCX Address Control Mode',2)
        check('SAMPLER_STATE','TCY Address Control Mode',1)
        check('SAMPLER_STATE','Mip Mode Filter',0)
        check('SAMPLER_STATE','Non-normalized Coordinate Enable',0)
    check('3DPRIMITIVE','Primitive Topology Type',4)
    check('3DPRIMITIVE','Vertex Count Per Instance',3*triangles)
    check('3DPRIMITIVE','Instance Count',1)
    assert len(decoded['PIPE_CONTROL'])==8
    for i in range(8):
        check('PIPE_CONTROL','Command Streamer Stall Enable',1,i)
        check('PIPE_CONTROL','Stall At Pixel Scoreboard',int(i in (1,3)),i)
        check('PIPE_CONTROL','Render Target Cache Flush Enable',int(i in (0,7)),i)
        check('PIPE_CONTROL','DC Flush Enable',int(i in (0,7)),i)
        check('PIPE_CONTROL','Depth Cache Flush Enable',int(i in (0,2,5,7)),i)
        check('PIPE_CONTROL','Depth Stall Enable',int(i in (4,6)),i)
        for fld in ('Texture Cache Invalidation','Constant Cache Invalidation',
                    'VF Cache Invalidation','State Cache Invalidation','Instruction Cache Invalidate'):
            check('PIPE_CONTROL',fld+' Enable',int(i==1),i)
        check('PIPE_CONTROL','TLB Invalidate',int(i==7),i)
        check('PIPE_CONTROL','Post Sync Operation',int(i==7),i)
        check('PIPE_CONTROL','LRI Post Sync Operation',0,i)
        if i!=7:
            check('PIPE_CONTROL','Address',0,i)
            check('PIPE_CONTROL','Immediate Data',0,i)
    check('PIPE_CONTROL','Destination Address Type',1,-1)
    check('PIPE_CONTROL','Post Sync Operation',1,-1)
    check('PIPE_CONTROL','Address',0x101000,-1)
    check('PIPE_CONTROL','Immediate Data',(77<<32)|2,-1)
    return sum(map(len,decoded.values()))-len(STATES)-3*textured

if __name__=='__main__':
    if not __debug__ or len(sys.argv) not in (3,4,6,7,8):
        sys.exit("python tests/check_genxml.py gen7.xml engine.fixture [texture.fixture [screen.fixture screen_tex.fixture [group.fixture [depth.fixture]]]]")
    tables=index_xml(sys.argv[1])
    data=Path(sys.argv[2]).read_bytes()
    count=validate(tables,data)
    # Reserved field, invalid length, omitted MOCS, wrong primitive or fence, overfetch.
    checks=[(0x80,1),(4096,1),(4096+4*13+1,1),(4096+4*237,1),
            (4096+4*246,1),(12287,128),(4096+4*43+2,16),(4096+4*244+2,4),
            (4096+4*244+1,32),(4096+4*6+1,4)]
    for byte,bit in checks:
        bad=bytearray(data)
        bad[byte]^=bit
        try:
            validate(tables,bad)
        except AssertionError:
            continue
        sys.exit(f"accepted altered packet at {byte}")
    print(f'PASS: Mesa Gen7 XML, {count} commands, {len(STATES)} indirect states and {len(checks)} negative controls')

    if len(sys.argv)>=4:
        tex=Path(sys.argv[3]).read_bytes()
        count=validate(tables,tex,True)
        for byte,bit in [(0x85,1),(0x704,32),(0x740+3*4,64),(0x741,64)]:
            bad=bytearray(tex)
            bad[byte]^=bit
            try:
                validate(tables,bad,True)
            except AssertionError:
                continue
            sys.exit(f"accepted altered texture state at {byte}")
        print(f'PASS: Mesa Gen7 XML, {count} commands, {len(STATES)+3} indirect states and 4 texture controls')
    for tex,path in enumerate(sys.argv[4:6]):
        data=Path(path).read_bytes()
        count=validate(tables,data,bool(tex),True)
        probes=[(0x78120002,9,2),(0x78120002,9,128),(0x78130005,4,2),(0x78150005,4,1),
                (0x78080003,4,4),(0x78090003+tex*2,10,2),(0x78140001,7,2),(0x78130005,9,8)]
        changes=[(data.index(header.to_bytes(4,'little'),4096)+offset,bit)
                 for header,offset,bit in probes]+[(0x124,1),(0x146,1),(0x1c4,16)]
        for at,bit in changes:
            bad=bytearray(data)
            bad[at]^=bit
            try:
                validate(tables,bad,bool(tex),True)
            except AssertionError:
                continue
            sys.exit(f"accepted altered screen state at {at}")
        print(f'PASS: Mesa Gen7 XML, XYZRHW (TEX{tex}), {count} commands and {len(changes)} negative controls')
    if len(sys.argv)>=7:
        data=Path(sys.argv[6]).read_bytes()
        count=validate(tables,data,triangles=42)
        for header,offset,bit in [(0x78080003,9,2),(0x78080003,12,4),(0x7b000005,8,1)]:
            bad=bytearray(data)
            at=bad.index(header.to_bytes(4,'little'),4096)+offset
            bad[at]^=bit
            try:
                validate(tables,bad,triangles=42)
            except AssertionError:
                continue
            sys.exit(f"accepted altered group range at {at}")
        print(f'PASS: Mesa Gen7 XML, {count} commands, 126 vertices and 3 group range controls')
    if len(sys.argv)==8:
        data=Path(sys.argv[7]).read_bytes()
        count=validate(tables,data,screen=True,triangles=2,depth=True)
        z=data.index((0x78050005).to_bytes(4,'little'),4096)
        sf=data.index((0x78130005).to_bytes(4,'little'),4096)
        for at,bit in [(z+4,1),(z+6,4),(z+7,16),(z+9,16),(z+12,16),(sf+5,64),
                       (0x18b,4),(0x18b,128),(0x18b,8)]:
            bad=bytearray(data)
            bad[at]^=bit
            try:
                validate(tables,bad,screen=True,triangles=2,depth=True)
            except AssertionError:
                continue
            sys.exit(f"accepted altered D16 state at {at}")
        print(f'PASS: Mesa Gen7 XML, {count} commands, D16 clear with 9 negative controls')
