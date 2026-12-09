#!/usr/bin/env python3
"""Patch doomgeneric for tools/doom.c (the Doom that gauge runs over pipes):
     g_game.c     two hooks in G_BuildTiccmd: DG_NextWeaponHook() (MEDIA = next weapon) and DG_TiccmdHook(cmd)
                  (knob turn, gears, strafe, fire, use, steering wheel and accelerator from tools/doom.c)
     d_loop.c     build up to 9 tics ahead instead of 3, so the game keeps full speed at the car's ~8 frames/s
     i_system.c   I_Quit exits (doomgeneric returns and keeps running)
     m_config.c   config and savegames go to dg_config_dir (tools/doom.c, /tmp/doom/) instead of "."
   Usage: doomgeneric.patch.py path/to/doomgeneric/doomgeneric"""
import sys
d = sys.argv[1]

def patch(name, pairs):
    p = d + '/' + name; s = open(p).read()
    if 'carlinkit-mazda' in s: print('already patched', p); return
    for a, b in pairs:
        assert s.count(a) == 1, 'doomgeneric source layout changed in %s: patch by hand' % name
        s = s.replace(a, b)
    open(p, 'w', newline='\n').write(s); print('patched', p)

patch('g_game.c', [
    ('#include "g_game.h"\n', '#include "g_game.h"\n'
     'void DG_TiccmdHook(ticcmd_t *cmd);   /* carlinkit-mazda: tools/doom.c */\nint DG_NextWeaponHook(void);\n'),
    ('    // If the previous or next weapon button is pressed, the\n',
     '    if (DG_NextWeaponHook()) next_weapon = 1;\n\n    // If the previous or next weapon button is pressed, the\n'),
    ('    // special buttons\n', '    DG_TiccmdHook(cmd);\n\n    // special buttons\n'),
])
patch('d_loop.c', [
    ('if (!net_client_connected && maketic - gameticdiv > 2)',
     'if (!net_client_connected && maketic - gameticdiv > 8)   /* carlinkit-mazda: was 2 */'),
])
patch('i_system.c', [
    ('    SDL_Quit();\n\n    exit(0);\n#endif\n}', '    SDL_Quit();\n\n    exit(0);\n#endif\n    exit(0);   /* carlinkit-mazda */\n}'),
])
patch('m_config.c', [
    ('    char *result = (char *)malloc(2);\n',
     '    { extern const char *dg_config_dir; return M_StringDuplicate(dg_config_dir); }   /* carlinkit-mazda */\n'
     '    char *result = (char *)malloc(2);\n'),
])
