#!/usr/bin/env python3
"""Rewrite an H.264 clip so it decodes under ANOTHER stream's SPS/PPS.

Why: the dongle's car-facing program sends the phone's SPS/PPS to the car once and
drops every later one. Anything injected mid-session is therefore decoded with the
phone's parameter sets, so its slice headers must be written for those.

  h264_retarget.py SOURCE.h264 REFERENCE.h264 OUT.h264

REFERENCE is any capture of the phone's stream (only its first SPS and PPS are used).
OUT starts with the reference SPS/PPS (so it plays in ffmpeg/VLC and the injector can
check them against the live session), followed by the re-headed slices.

Limits (checked, the tool stops if they are not met): CABAC, frame-only, single slice
group, I/P slices only, no weighted prediction, no reference list reordering, and the
macroblock-level PPS settings (8x8 transform, chroma QP offsets, constrained intra)
must already be equal - encode the source accordingly (see make_clip.sh).
"""
import sys, re

class BR:
    def __init__(s, b): s.b = b; s.p = 0
    def u(s, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | ((s.b[s.p >> 3] >> (7 - (s.p & 7))) & 1); s.p += 1
        return v
    def ue(s):
        z = 0
        while s.u(1) == 0: z += 1
        return (1 << z) - 1 + (s.u(z) if z else 0)
    def se(s):
        k = s.ue(); return (k + 1) // 2 if k & 1 else -(k // 2)

class BW:
    def __init__(s): s.bits = []
    def u(s, n, v):
        for i in range(n - 1, -1, -1): s.bits.append((v >> i) & 1)
    def ue(s, v):
        v += 1; n = v.bit_length(); s.u(n - 1, 0); s.u(n, v)
    def se(s, v): s.ue(2 * v - 1 if v > 0 else -2 * v)
    def align_ones(s):
        while len(s.bits) % 8: s.bits.append(1)
    def bytes(s):
        assert len(s.bits) % 8 == 0
        return bytes(int(''.join(map(str, s.bits[i:i + 8])), 2) for i in range(0, len(s.bits), 8))

def unescape(n):
    o = bytearray(); i = 0
    while i < len(n):
        if i + 2 < len(n) and n[i] == 0 and n[i + 1] == 0 and n[i + 2] == 3: o += b'\0\0'; i += 3
        else: o.append(n[i]); i += 1
    return bytes(o)

def escape(r):
    o = bytearray(); z = 0
    for c in r:
        if z >= 2 and c <= 3: o.append(3); z = 0
        o.append(c); z = z + 1 if c == 0 else 0
    return bytes(o)

def nals(d):
    pos = [m.start() for m in re.finditer(b'\x00\x00\x01', d)]
    for i, p in enumerate(pos):
        e = pos[i + 1] if i + 1 < len(pos) else len(d)
        n = d[p + 3:e]
        if i + 1 < len(pos):
            while n and n[-1] == 0: n = n[:-1]
        if n: yield n

def parse_sps(n):
    r = BR(unescape(n[1:])); o = {}
    o['profile'] = r.u(8); r.u(8); o['level'] = r.u(8); o['sps_id'] = r.ue()
    if o['profile'] in (100, 110, 122, 244, 44, 83, 86, 118, 128):
        cf = r.ue(); assert cf == 1, 'only 4:2:0 supported'
        assert r.ue() == 0 and r.ue() == 0, 'only 8-bit supported'
        r.u(1); assert r.u(1) == 0, 'SPS scaling matrices not supported'
    o['frame_num_bits'] = r.ue() + 4
    o['poc_type'] = r.ue()
    if o['poc_type'] == 0: o['poc_bits'] = r.ue() + 4
    else: assert o['poc_type'] == 2, 'poc type 1 not supported'
    o['num_ref_frames'] = r.ue(); r.u(1)
    o['mb_w'] = r.ue() + 1; o['mb_h'] = r.ue() + 1
    assert r.u(1) == 1, 'interlaced streams not supported'
    return o

def parse_pps(n):
    r = BR(unescape(n[1:])); o = {}
    o['pps_id'] = r.ue(); o['sps_id'] = r.ue(); o['cabac'] = r.u(1); o['bottom_poc'] = r.u(1)
    assert r.ue() == 0, 'slice groups not supported'
    o['l0'] = r.ue() + 1; o['l1'] = r.ue() + 1
    o['weighted_pred'] = r.u(1); o['weighted_bipred'] = r.u(2)
    o['init_qp'] = r.se() + 26; r.se(); o['chroma_off'] = r.se()
    o['deblock_ctl'] = r.u(1); o['constrained_intra'] = r.u(1); o['redundant'] = r.u(1)
    total = len(r.b) * 8; last = total - 1
    while last >= 0 and not (r.b[last >> 3] >> (7 - (last & 7))) & 1: last -= 1
    o['t8x8'] = 0; o['chroma_off2'] = o['chroma_off']
    if r.p < last:
        o['t8x8'] = r.u(1); assert r.u(1) == 0, 'PPS scaling matrices not supported'
        o['chroma_off2'] = r.se()
    return o

def first(d, t):
    for n in nals(d):
        if n[0] & 0x1f == t: return n
    sys.exit('no NAL of type %d found' % t)

def main():
    if len(sys.argv) != 4: sys.exit(__doc__)
    src = open(sys.argv[1], 'rb').read(); ref = open(sys.argv[2], 'rb').read()
    ssps_n, spps_n = first(src, 7), first(src, 8); tsps_n, tpps_n = first(ref, 7), first(ref, 8)
    ss, sp, ts, tp = parse_sps(ssps_n), parse_pps(spps_n), parse_sps(tsps_n), parse_pps(tpps_n)
    for k in ('mb_w', 'mb_h'): assert ss[k] == ts[k], 'picture size differs: %s' % k
    for k in ('cabac', 't8x8', 'chroma_off', 'chroma_off2', 'constrained_intra', 'weighted_pred'):
        assert sp[k] == tp[k], 'PPS setting "%s" differs (source %d, reference %d): re-encode the source to match' % (k, sp[k], tp[k])
    assert sp['cabac'] == 1 and sp['weighted_pred'] == 0 and sp['redundant'] == 0 and tp['redundant'] == 0 and sp['bottom_poc'] == 0 and tp['bottom_poc'] == 0
    assert ss['num_ref_frames'] <= ts['num_ref_frames'], 'source uses more reference frames than the reference stream allows'
    out = bytearray(b'\0\0\0\1' + tsps_n + b'\0\0\0\1' + tpps_n)
    since_idr = 0; n_i = n_p = 0
    for n in nals(src):
        t = n[0] & 0x1f; ref_idc = (n[0] >> 5) & 3
        if t in (6, 7, 8, 9): continue
        assert t in (1, 5), 'unsupported NAL type %d' % t
        assert ref_idc != 0, 'non-reference frames not supported (encode without B-frames)'
        rb = unescape(n[1:]); r = BR(rb); w = BW()
        first_mb = r.ue(); assert first_mb == 0, 'more than one slice per frame not supported'
        st = r.ue(); assert st % 5 in (0, 2), 'only I and P slices supported'
        isP = st % 5 == 0
        r.ue()                                      # pps id
        r.u(ss['frame_num_bits'])                   # frame_num (recomputed below)
        if t == 5: since_idr = 0; idr_id = r.ue()
        if ss['poc_type'] == 0: r.u(ss['poc_bits'])
        w.ue(first_mb); w.ue(st); w.ue(tp['pps_id'])
        w.u(ts['frame_num_bits'], since_idr % (1 << ts['frame_num_bits']))
        if t == 5: w.ue(idr_id)
        if ts['poc_type'] == 0: w.u(ts['poc_bits'], (2 * since_idr) % (1 << ts['poc_bits']))
        if isP:
            active = sp['l0']
            if r.u(1): active = r.ue() + 1
            if active == tp['l0']: w.u(1, 0)
            else: w.u(1, 1); w.ue(active - 1)
            assert r.u(1) == 0, 'reference list reordering not supported'
            w.u(1, 0)
        if t == 5: w.u(2, r.u(2))
        else:
            a = r.u(1); w.u(1, a)
            while a:
                op = r.ue(); w.ue(op)
                if op == 0: break
                if op in (1, 3): w.ue(r.ue())
                if op == 2: w.ue(r.ue())
                if op in (3, 6): w.ue(r.ue())
                if op == 4: w.ue(r.ue())
        if isP: w.ue(r.ue())                        # cabac_init_idc
        w.se(r.se() + sp['init_qp'] - tp['init_qp'])  # slice_qp_delta
        d = None
        if sp['deblock_ctl']:
            d = r.ue(); ab = (r.se(), r.se()) if d != 1 else (0, 0)
        if tp['deblock_ctl']:
            if d is None: w.ue(0); w.se(0); w.se(0)
            else:
                w.ue(d)
                if d != 1: w.se(ab[0]); w.se(ab[1])
        else: assert d in (None, 0) and (d is None or ab == (0, 0)), 'reference stream cannot signal deblocking settings'
        while r.p % 8: assert r.u(1) == 1, 'bad CABAC alignment'
        w.align_ones()
        out += b'\0\0\0\1' + bytes([n[0]]) + escape(w.bytes() + rb[r.p // 8:])
        since_idr += 1
        if isP: n_p += 1
        else: n_i += 1
    open(sys.argv[3], 'wb').write(out)
    print('wrote %s: %d key frames, %d other frames, %d bytes; headers rewritten for SPS %s PPS %s'
          % (sys.argv[3], n_i, n_p, len(out), tsps_n.hex(), tpps_n.hex()))

if __name__ == '__main__': main()
