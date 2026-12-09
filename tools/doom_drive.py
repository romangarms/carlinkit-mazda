#!/usr/bin/env python3
"""Drive the doom program the way gauge does (tools/doom.h) and save frames as PNG, for testing off the car.
   Usage: doom_drive.py <outdir> <doom binary> -iwad DOOM1.WAD [doom args]
   The script below plays: title, menu to E1M1, then turns, gears, fire, steering, pedal, brake, automap, pause.
   Prints the time per exchange. Needs only the Python standard library."""
import os, struct, subprocess, sys, time, zlib

KN_L, KN_R, PRESS, RELEASE, BACK, TL, TR, TU, TD, NAV, MEDIA, PAUSE = range(1, 13)
STEER, PEDAL, BRAKE = 1, 2, 4
outdir, cmd = sys.argv[1], sys.argv[2:]
os.makedirs(outdir, exist_ok=True)
p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
times, pals = [], set()

def png(name, pal, pix):
    rows = b''.join(b'\0' + bytes(c for i in pix[y*320:(y+1)*320] for c in pal[3*i:3*i+3]) for y in range(200))
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    open(os.path.join(outdir, name + '.png'), 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR',
        struct.pack('>IIBBBBB', 320, 200, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))

def ex(ev=(), flags=0, turn=0, move=0, n=1, save=None, gap=0.12):
    """n exchanges, the events in the first one, gap seconds apart (the car runs ~8 frames/s)"""
    for k in range(n):
        e = list(ev) if k == 0 else []
        p.stdin.write(struct.pack('<IB16sBhb3x', 0x31494744, len(e), bytes(e), flags, turn, move)); p.stdin.flush()
        t = time.time(); d = p.stdout.read(64776); times.append(time.time() - t)
        if len(d) < 64776: sys.exit('doom closed its pipe')
        magic, state, gear, health = struct.unpack('<IBBB', d[:7])
        assert magic == 0x314F4744
        pals.add(d[8:776])
        time.sleep(max(0, gap - times[-1]))
    if save:
        png(save, d[8:776], d[776:])
        print('%-12s state %d gear %d health %d' % (save, state, gear, health))

ex(n=3, save='00_title')
ex([PRESS, RELEASE], n=4, save='01_menu')        # any key on the title opens the menu
ex([PRESS, RELEASE], n=4, save='02_episode')     # New Game
ex([PRESS, RELEASE], n=4, save='03_skill')       # Knee-Deep in the Dead
ex([PRESS, RELEASE], n=30, save='04_e1m1')       # Hurt me plenty (default); wait out the wipe
ex([KN_L, KN_L, KN_L], n=4, save='05_knob_left') # 45 degrees left
ex([TU, TU], n=1, save='06_gear_d')              # N -> D -> S, message shows
ex([TD], n=12, save='07_walked')                 # back to D, walk a while
ex([TD], n=2, save='08_stopped')                 # N
ex([PRESS], n=2, save='09_fire')                 # pistol flash
ex([RELEASE], n=8, save='10_released')
ex(flags=STEER, turn=-300, n=10, save='11_steer_right')
ex(flags=PEDAL, move=100, n=10, save='12_pedal')
ex(flags=BRAKE, n=2, save='13_brake_fire')
ex(n=8)
ex([NAV], n=2, save='14_automap')
ex([NAV, MEDIA, TR], n=8, save='15_strafe')
ex([PAUSE], n=3, save='16_pause_menu')
ex([BACK], n=3, save='17_back')
s = sorted(times[1:])
print('palettes seen %d' % len(pals))
print('exchanges %d, first (WAD load) %.0f ms, median %.1f ms, max %.1f ms' % (len(times), times[0]*1000,
      s[len(s)//2]*1000, s[-1]*1000))
p.stdin.close(); p.wait()
