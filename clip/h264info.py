import sys
class BR:
    def __init__(s,b): s.b=b; s.p=0
    def u(s,n):
        v=0
        for _ in range(n):
            v=(v<<1)|((s.b[s.p>>3]>>(7-(s.p&7)))&1); s.p+=1
        return v
    def ue(s):
        z=0
        while s.u(1)==0: z+=1
        return (1<<z)-1+(s.u(z) if z else 0)
    def se(s):
        k=s.ue(); return (k+1)//2 if k&1 else -(k//2)
def rbsp(n):
    o=bytearray(); i=0
    while i<len(n):
        if i+2<len(n) and n[i]==0 and n[i+1]==0 and n[i+2]==3: o+=b'\0\0'; i+=3
        else: o.append(n[i]); i+=1
    return bytes(o)
def nals(d):
    import re
    pos=[m.start() for m in re.finditer(b'\x00\x00\x01',d)]
    for i,p in enumerate(pos):
        e=pos[i+1] if i+1<len(pos) else len(d)
        n=d[p+3:e]
        while n and n[-1]==0 and i+1<len(pos): n=n[:-1]
        yield p,n
def sps(n):
    r=BR(rbsp(n[1:])); o={}
    o['profile']=r.u(8); o['constraints']=r.u(8); o['level']=r.u(8); o['sps_id']=r.ue()
    if o['profile'] in (100,110,122,244,44,83,86,118,128):
        o['chroma_format_idc']=r.ue()
        if o['chroma_format_idc']==3: r.u(1)
        o['bit_depth_luma']=r.ue()+8; o['bit_depth_chroma']=r.ue()+8; o['qpprime_bypass']=r.u(1)
        o['scaling_matrix']=r.u(1)
    o['log2_max_frame_num']=r.ue()+4
    o['poc_type']=r.ue()
    if o['poc_type']==0: o['log2_max_poc_lsb']=r.ue()+4
    elif o['poc_type']==1: o['poc1']='present'
    o['num_ref_frames']=r.ue(); o['gaps_allowed']=r.u(1)
    o['mb_w']=r.ue()+1; o['map_h']=r.ue()+1; o['frame_mbs_only']=r.u(1)
    if not o['frame_mbs_only']: o['mbaff']=r.u(1)
    o['direct_8x8']=r.u(1); o['crop']=r.u(1)
    if o['crop']: o['crop_lrtb']=[r.ue() for _ in range(4)]
    o['vui']=r.u(1)
    return o
def pps(n):
    r=BR(rbsp(n[1:])); o={}
    o['pps_id']=r.ue(); o['sps_id']=r.ue(); o['cabac']=r.u(1); o['bottom_field_pic_order']=r.u(1)
    o['slice_groups']=r.ue()+1
    o['num_ref_idx_l0_default']=r.ue()+1; o['num_ref_idx_l1_default']=r.ue()+1
    o['weighted_pred']=r.u(1); o['weighted_bipred']=r.u(2)
    o['pic_init_qp']=r.se()+26; o['pic_init_qs']=r.se()+26; o['chroma_qp_offset']=r.se()
    o['deblocking_control']=r.u(1); o['constrained_intra']=r.u(1); o['redundant_pic_cnt']=r.u(1)
    # more rbsp data?
    total=len(r.b)*8
    # find last 1 bit
    last=total-1
    while last>=0 and not (r.b[last>>3]>>(7-(last&7)))&1: last-=1
    if r.p<last:
        o['transform_8x8']=r.u(1); o['pic_scaling_matrix']=r.u(1)
        if not o['pic_scaling_matrix']: o['second_chroma_qp_offset']=r.se()
    else: o['transform_8x8']=0
    return o
if __name__=='__main__':
    d=open(sys.argv[1],'rb').read()
    seen=set(); cnt={}
    for p,n in nals(d):
        t=n[0]&0x1f; cnt[t]=cnt.get(t,0)+1
        if t in(7,8) and n not in seen:
            seen.add(n); print('SPS' if t==7 else 'PPS', n.hex()); print('   ',sps(n) if t==7 else pps(n))
    print('nal counts',cnt)
