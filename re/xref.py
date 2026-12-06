import sys, struct, re
from elftools.elf.elffile import ELFFile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
class Bin:
    def __init__(s, path):
        s.d=open(path,'rb').read(); s.elf=ELFFile(open(path,'rb'))
        s.segs=[(p['p_vaddr'],p['p_offset'],p['p_filesz'],p['p_flags']) for p in s.elf.iter_segments() if p['p_type']=='PT_LOAD']
        s.text=s.elf.get_section_by_name('.text')
    def off(s,va):
        for v,o,sz,f in s.segs:
            if v<=va<v+sz: return o+va-v
    def va(s,off):
        for v,o,sz,f in s.segs:
            if o<=off<o+sz: return v+off-o
    def strva(s,text):
        return [s.va(m.start()) for m in re.finditer(re.escape(text.encode()), s.d)]
    def cstr(s,va):
        o=s.off(va)
        if o is None: return None
        e=s.d.find(b'\0',o); b=s.d[o:e]
        return b.decode('latin1') if 3<len(b)<200 and all(32<=c<127 or c in(9,10) for c in b) else None
    def refs(s,va):
        t=s.text; base=t['sh_addr']; o=t['sh_offset']; n=t['sh_size']; pat=struct.pack('<I',va); out=[]; i=s.d.find(pat,o)
        while i!=-1 and i<o+n:
            if (i-o)%4==0: out.append(base+i-o)
            i=s.d.find(pat,i+1)
        return out
    def dis(s,start,end,thumb=False):
        md=Cs(CS_ARCH_ARM, CS_MODE_THUMB if thumb else CS_MODE_ARM); o=s.off(start)
        for ins in md.disasm(s.d[o:o+end-start],start):
            note=''
            m=re.search(r'\[pc, #(-?0x[0-9a-f]+|-?\d+)\]',ins.op_str)
            if m and ins.mnemonic.startswith('ldr'):
                lit=ins.address+8+int(m.group(1),0); lo=s.off(lit)
                if lo is not None:
                    v=struct.unpack('<I',s.d[lo:lo+4])[0]; st=s.cstr(v)
                    note=f'   ; ={v:#x}'+(f' "{st[:70]}"' if st else '')
            yield f'{ins.address:#x}: {ins.mnemonic:8s}{ins.op_str}{note}'
if __name__=='__main__':
    b=Bin(sys.argv[1]); print('entry',hex(b.elf.header['e_entry']),'text',hex(b.text['sh_addr']),hex(b.text['sh_size']))
    for t in sys.argv[2:]:
        for v in b.strva(t):
            print(f'"{t}" @ {v:#x} refs:',[hex(r) for r in b.refs(v)])

def thumb_users(b, lit, span=0x1000):
    """find thumb instructions (ldr rX,[pc,#]) that load the literal at address lit"""
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); out=[]
    for a in range(lit-span, lit, 2):
        o=b.off(a)
        for ins in md.disasm(b.d[o:o+4], a):
            m=re.search(r'\[pc, #(-?0x[0-9a-f]+|-?\d+)\]',ins.op_str)
            if m and ins.mnemonic.startswith('ldr') and ((ins.address+4)&~3)+int(m.group(1),0)==lit: out.append(ins.address)
            break
    return out
def func_start(b, addr, maxback=0x800):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB)
    for a in range(addr, addr-maxback, -2):
        o=b.off(a)
        for ins in md.disasm(b.d[o:o+4], a):
            if ins.mnemonic in('push','push.w','stmdb') and 'lr' in ins.op_str: return a
            break
def dis_thumb(b,start,end):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); o=b.off(start); a=start; out=[]
    while a<end:
        got=False
        for ins in md.disasm(b.d[b.off(a):b.off(a)+4], a):
            note=''
            m=re.search(r'\[pc, #(-?0x[0-9a-f]+|-?\d+)\]',ins.op_str)
            if m and ins.mnemonic.startswith('ldr'):
                lit=((ins.address+4)&~3)+int(m.group(1),0); lo=b.off(lit)
                if lo is not None:
                    v=struct.unpack('<I',b.d[lo:lo+4])[0]; st=b.cstr(v)
                    note=f'   ; ={v:#x}'+(f' "{st[:60]}"' if st else '')
            out.append(f'{ins.address:#x}: {ins.mnemonic:8s}{ins.op_str}{note}'); a+=ins.size; got=True; break
        if not got: out.append(f'{a:#x}: .short'); a+=2
    return out

def plt_map(b):
    """map PLT stub address -> symbol name (ARM 12-byte stubs)"""
    e=b.elf; plt=e.get_section_by_name('.plt'); rel=e.get_section_by_name('.rel.plt'); dyn=e.get_section_by_name('.dynsym')
    m={}
    if not (plt and rel): return m
    base=plt['sh_addr']+20
    for i,r in enumerate(rel.iter_relocations()):
        m[base+12*i]=dyn.get_symbol(r['r_info_sym']).name
    return m
def annotate(b, lines):
    pm=plt_map(b); out=[]
    for l in lines:
        mm=re.search(r'blx?\s+#(0x[0-9a-f]+)',l)
        if mm:
            t=int(mm.group(1),16)
            for d in (0,-4,4,-8,8):
                if t+d in pm: l+=f'   ; {pm[t+d]}'; break
        out.append(l)
    return out

def movw_refs(b, targets):
    """find Thumb movw/movt pairs that build any of the target addresses; returns {target:[addr]}"""
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); t=b.text; base=t['sh_addr']; data=b.d[t['sh_offset']:t['sh_offset']+t['sh_size']]
    lows={x&0xffff for x in targets}; res={x:[] for x in targets}
    import struct
    # movw encoding T3: 11110 i 10 0 1 0 0 imm4 | 0 imm3 Rd imm8
    for off in range(0,len(data)-8,2):
        h1,h2=struct.unpack_from('<HH',data,off)
        if (h1&0xfbf0)==0xf240 and (h2&0x8000)==0:
            imm=((h1&0xf)<<12)|(((h1>>10)&1)<<11)|(((h2>>12)&7)<<8)|(h2&0xff)
            if imm in lows:
                rd=(h2>>8)&0xf
                for k in range(4,40,2):
                    g1,g2=struct.unpack_from('<HH',data,off+k)
                    if (g1&0xfbf0)==0xf2c0 and ((g2>>8)&0xf)==rd:
                        hi=((g1&0xf)<<12)|(((g1>>10)&1)<<11)|(((g2>>12)&7)<<8)|(g2&0xff)
                        full=(hi<<16)|imm
                        if full in res: res[full].append(base+off)
                        break
    return res

def pcrel_refs(b, target):
    """literal + 'add rX,pc' (Thumb) or 'add rX,pc,rX' (ARM) references"""
    import struct
    t=b.text; base=t['sh_addr']; o=t['sh_offset']; n=t['sh_size']; out=[]
    for i in range(0,n-4,4):
        v=struct.unpack_from('<I',b.d,o+i)[0]
        for bias,mode in ((4,'T'),(8,'A')):
            p=(target - v - bias)&0xffffffff
            if base<=p<base+n-4:
                if mode=='T' and p%2==0:
                    h=struct.unpack_from('<H',b.d,o+p-base)[0]
                    if (h&0xff78)==0x4478: out.append((p,'T',base+i))
                if mode=='A' and p%4==0:
                    w=struct.unpack_from('<I',b.d,o+p-base)[0]
                    if (w&0x0fff0000)==0x008f0000 or (w&0x0ff0f000)==0x0800f000 and False: out.append((p,'A',base+i))
    return out
