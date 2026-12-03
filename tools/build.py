"""Builds build/iphlpapi.dll (the whole mod) with the zig toolchain from .tools/zig.
Developer-only; players just copy the DLL into the game's binaries\\x64.

    python tools/build.py
"""
import os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# `python tools/build.py competitive`: only the competitive balance switch and its F7 window
# (build/competitive/iphlpapi.dll), for testing it with other players
VARIANT = sys.argv[1] if len(sys.argv) > 1 else ''
OBJ = os.path.join(ROOT, 'build', 'obj' + ('_' + VARIANT if VARIANT else ''))
OUT = os.path.join(ROOT, 'build', VARIANT, 'iphlpapi.dll') if VARIANT else os.path.join(ROOT, 'build', 'iphlpapi.dll')
IMGUI = os.path.join(ROOT, 'third_party', 'imgui')
TARGET = ['-target', 'x86_64-windows-gnu']
CFLAGS = ['-O2', '-Wall', '-Wno-unused-function', '-I' + IMGUI, '-I' + os.path.join(IMGUI, 'backends')]

CFLAGS.append('-I' + OBJ)    # balance_data.h, made below
if VARIANT == 'competitive':
    CFLAGS.append('-DCOMPETITIVE_ONLY')
# `python tools/build.py doom`: the whole mod plus the original Doom on Shift+F3 (dll/doom.c), a personal build
# (build/doom/iphlpapi.dll). The engine is doomgeneric (GPLv2) from .local_doom/doomgeneric, never committed or
# released; the WAD goes in %USERPROFILE%\.goh_total_mp_overhaul\doom.
DOOM = os.path.join(ROOT, '.local_doom', 'doomgeneric', 'doomgeneric')
DOOM_SRC = ('dummy am_map doomdef doomstat dstrings d_event d_items d_iwad d_loop d_main d_mode d_net f_finale f_wipe '
            'g_game hu_lib hu_stuff info i_cdmus i_endoom i_joystick i_scale i_sound i_system i_timer memio m_argv '
            'm_bbox m_cheat m_config m_controls m_fixed m_menu m_misc m_random p_ceilng p_doors p_enemy p_floor '
            'p_inter p_lights p_map p_maputl p_mobj p_plats p_pspr p_saveg p_setup p_sight p_spec p_switch '
            'p_telept p_tick p_user r_bsp r_data r_draw r_main r_plane r_segs r_sky r_things sha1 sounds statdump '
            'st_lib st_stuff s_sound tables v_video wi_stuff w_checksum w_file w_main w_wad z_zone w_file_stdc '
            'i_input i_video doomgeneric').split()
if VARIANT == 'doom':
    CFLAGS += ['-DGOH_DOOM', '-I' + DOOM]

C_SRC = ['dll/goh_replay.c', 'dll/proxy_iphlpapi.c', 'dll/snap.c', 'dll/keep.c', 'dll/lz.c', 'dll/prof.c', 'dll/balance.c', 'dll/doctrine.c',
         'dll/online.c', 'dll/pvp.c', 'dll/always_day.c', 'dll/farshoot.c', 'dll/pathing.c', 'dll/uistat.c', 'dll/census.c', 'dll/report.c', 'dll/steamlobby.c', 'dll/update.c', 'dll/perf.c', 'dll/rea.c', 'dll/soap_join.c']
CPP_SRC = ['dll/ui.cpp', 'dll/music.cpp', 'dll/soap.cpp'] +[os.path.join(IMGUI, f) for f in
                            ('imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp',
                             'backends/imgui_impl_dx11.cpp', 'backends/imgui_impl_win32.cpp')]
LIBS = ['-ld3d11', '-ldxgi', '-ld3dcompiler_47', '-ldwmapi', '-limm32', '-lgdi32', '-luser32', '-lshell32', '-lwinmm',
        '-lmfplat', '-lmfreadwrite', '-lole32', '-lwinhttp', '-lbcrypt']
CFLAGS.append('-DGOH_CAMO')
CPP_SRC.append('dll/camo.cpp')
LIBS.append('-lcomdlg32')


def zig(*args):
    # Optional portable LLVM/MinGW: its prebuilt CRT also works in environments
    # where Zig cannot create/rename its generated runtime cache files.
    llvm = os.environ.get('GOH_LLVM_MINGW')
    if llvm:
        compiler = 'clang++.exe' if args[0] == 'c++' else 'clang.exe'
        flags = ['x86_64-w64-windows-gnu' if a == 'x86_64-windows-gnu' else a for a in args[1:]]
        flags.append('-D_WIN32_WINNT=0x0a00')
        if '-shared' in flags:
            flags.append('-static')  # keep libc++/libunwind inside the one proxy DLL
        command = [os.path.join(llvm, 'bin', compiler)] + flags
        env = dict(os.environ)
    else:
        env = dict(os.environ, PYTHONPATH=os.path.join(ROOT, '.tools', 'zig'))
        command = [sys.executable, '-m', 'ziglang'] + list(args)
    r = subprocess.run(command, cwd=ROOT, env=env)
    if r.returncode:
        sys.exit(r.returncode)


def obj(src):
    o = os.path.join(OBJ, os.path.splitext(os.path.basename(src))[0] + '.o')
    s = os.path.join(ROOT, src)
    if not os.path.exists(o) or os.path.getmtime(o) < os.path.getmtime(s) or 'dll' in src.replace('\\', '/').split('/')[0]:
        print('compile', os.path.basename(src))
        zig('cc' if src.endswith('.c') else 'c++', *TARGET, *CFLAGS, '-c', s, '-o', o)
    return o


GAME = os.environ.get('GOH_GAME_DIR', r'C:\Program Files (x86)\Steam\steamapps\common\Call to Arms - Gates of Hell')

# Competitive balance (dll/balance.c): our copy of each file, made from the game's own copy here.
# Every change is (block it sits in, text in that block, replacement of the same length).
BALANCE = [
    ('resource/gamelogic.pak', 'set/multiplayer/units/late/units_ger.set', [
        # defensive doctrine: 15 cm NbW 41 at tier 2, 12 cm sGrW 42 at tier 3 (tier delay and cooldown go
        # with the tier, each keeps its own doctrine-point price)
        (b'{"doctrine_120mm_sgrw42_late"', b'("doctrine_t2" cool(300) d(late_ger_defensive) cost(30))',
         b'("doctrine_t3" cool(480) d(late_ger_defensive) cost(30))'),
        (b'{"doctrine_150mm_nebelwerfer41_late"', b'("doctrine_t3" cool(480) d(late_ger_defensive) cost(60))',
         b'("doctrine_t2" cool(300) d(late_ger_defensive) cost(60))'),
        # the spawn menu and the decks lay purchases out in list order: the two blocks trade places. A
        # purchase's number is its place in the list (+0x50c), so dll/balance.c moves the copies already in
        # memory the same way when the switch flips (without that, a swap made the game spawn the mortar)
        ('swap', b'{"doctrine_120mm_sgrw42_late"', b'{"doctrine_150mm_nebelwerfer41_late"'),
    ]),
]


def block_at(t, start):
    """[begin, end) of the block that opens with start, up to and including its closing brace line"""
    b = t.find(start)
    assert b >= 0 and t.find(start, b + 1) < 0, start
    return b, t.index(b'\n}', b) + 2


def balance_header():
    import zipfile
    out = ['// made by tools/build.py from the game files: do not edit',
           'typedef struct { const char *pak, *path; unsigned crc; unsigned size; const unsigned char *data; } BalanceFile;']
    rows = []
    for i, (pak, path, changes) in enumerate(BALANCE):
        z = zipfile.ZipFile(os.path.join(GAME, pak))
        info = z.getinfo(path)
        t = z.read(path)
        for change in changes:
            if change[0] == 'swap':
                (a0, a1), (b0, b1) = sorted([block_at(t, change[1]), block_at(t, change[2])])
                assert a1 <= b0
                t = t[:a0] + t[b0:b1] + t[a1:b0] + t[a0:a1] + t[b1:]
                continue
            block, old, new = change
            assert len(old) == len(new), old
            b, end = block_at(t, block)
            k = t.find(old, b, end)
            assert k >= 0 and t.find(old, k + 1, end) < 0, (block, old)
            t = t[:k] + new + t[k + len(old):]
        out.append('static const unsigned char BAL_DATA_%d[] = {' % i)
        out += [' ' + ','.join(str(c) for c in t[j:j + 40]) + ',' for j in range(0, len(t), 40)]
        out.append('};')
        # crc and size of the game's own file: a game update that changes it turns the switch off
        rows.append('    {"%s", "%s", 0x%08xu, %du, BAL_DATA_%d},' % (pak, path, info.CRC, info.file_size, i))
    out += ['static const BalanceFile BALANCE_FILES[] = {'] + rows + ['};', '']
    h = os.path.join(OBJ, 'balance_data.h')
    text = '\n'.join(out)
    if not os.path.exists(h) or open(h).read() != text:
        open(h, 'w').write(text)
    return text


# Our layout of the Internet / LAN game list (dll/pvp.c): the game's own with a PVP button after JOIN and a frame
# for the global chat over the friends.
# Same length as the game's file, so it is swapped in the stream the game opened, like the balance files:
# a commented-out debug block makes the room, the rest is padded with spaces.
PVP_BUTTON = b'''
                                                                                <BackgroundPanel backgroundResource="/interface/skin/game/frame/window_single/halo_bkg_line" sizeMode="fromContent" >
                                                                                    <Insets right="25" left="25"/>
                                                                                    <Children>
                                                                                        <MenuLinkButton id="btn_pvp">
                                                                                            <Insets left="3" right="3" />
                                                                                            <Text value="PVP" />
                                                                                        </MenuLinkButton>
                                                                                    </Children>
                                                                                </BackgroundPanel>'''


GLOBAL_CHAT = b'''<PercentPanel percent="0.5" gap="2" direction="vertical">
                                                    <Children>
                                                        <FrameView id="gchat_frame" resource="/interface/skin/game/frame/window" placement="center" />
                                                    </Children>
                                                </PercentPanel>'''


def pvp_layout(t):
    """the game list with a PVP button after JOIN; a commented-out debug block makes the room"""
    a = t.index(b'<!--<StackPanel percent="0.4">')
    b = t.index(b'</StackPanel>-->', a) + len(b'</StackPanel>-->')
    u = t[:a] + t[b:]
    j = u.index(b'id="btn_join_game"')
    k = u.index(b'</BackgroundPanel>', j) + len(b'</BackgroundPanel>')
    u = u[:k] + PVP_BUTTON + u[k:]
    assert u.count(b'gap="55"') == 1
    u = u.replace(b'gap="55"', b'gap="40"')     # room for a fifth button in the row
    # the right column: an empty frame for our global chat (ui.cpp draws in it) where the game has its chat
    # commented out, and the friends below it in the rest
    a = u.index(b'<!--<PercentPanel percent="0.5" gap="2" direction="vertical">')
    b = u.index(b'</PercentPanel>-->', a) + len(b'</PercentPanel>-->')
    assert b'MenuChat.xml' in u[a:b]
    u = u[:a] + GLOBAL_CHAT + u[b:]
    friends = b'<PercentPanel percent="0.9" gap="2" direction="vertical" enableif="!session.debug">'
    assert u.count(friends) == 1
    u = u.replace(friends, friends.replace(b'0.9', b'0.4'))
    end = u.rindex(b'</Layout>')
    assert len(u) <= len(t)
    return u[:end] + b' ' * (len(t) - len(u)) + u[end:]


def uncomment(t, start, stop):
    """a commented-out block back in: "<!--" and "-->" become spaces, so the length stays"""
    a = t.index(start)
    assert t.count(start) == 1 and t[a - 4:a] == b'<!--', start
    b = t.index(stop, a) + len(stop)
    assert t[b:b + 3] == b'-->', stop
    return t[:a - 4] + b'    ' + t[a:b] + b'   ' + t[b + 3:]


def replays_tab(t):
    """Extras: the Replays tab the game has commented out (what the replay_unlock mod did with a file of its own)"""
    a = t.rindex(b'\n', 0, t.index(b'<Tab titleKey="main_menu2/replays">')) + 1
    out = []
    for l in t[a:].split(b'\n')[:3]:              # the three commented lines: <Tab>, its DialogRef, </Tab>
        s = l.rstrip(b'\r')
        assert s.startswith(b'<!--') and s.endswith(b'-->'), s
        out.append(b'    ' + s[4:-3] + b'   ' + l[len(s):])
    head = b'\n'.join(out)
    u = t[:a] + head + t[a + len(head):]
    import re
    u = re.sub(rb'<!--.*?-->', b'', u, flags=re.S)
    marker = b'<Tab id="leaderboard"'
    tab = (b'<Tab id="camouflage" titleValue="CAMOUFLAGE">'
           b'<StackPanel id="camo_root"><Children><DialogRef refid="gui_library"/>'
           b'</Children></StackPanel></Tab>')
    u = u.replace(marker, tab + marker)
    assert len(u) + 6 <= len(t), 'Camouflage tab exceeds the original stream, with room for its Russian title'
    u += b' ' * (len(t) - len(u))
    assert len(u) == len(t)
    return u


def save_replay_button(t):
    """the results page's "save replay" button, commented out by the game"""
    k = t.index(b'id="btn_save_replay"')
    return uncomment(t, t[t.rindex(b'<DockPanel placement="bottom">', 0, k):k], b'</DockPanel>')


# Our versions of a few interface layouts (dll/pvp.c swaps them in the stream the game opened), each the
# same length as the game's file.
UI_EDITS = [
    ('resource/interface/interface.pak', 'layout/PageMultiplayerCustom.xml', pvp_layout),
    ('resource/interface/interface.pak', 'layout/PageExtras.xml', replays_tab),
    ('resource/interface/interface.pak', 'layout/views/GameResult.xml', save_replay_button),
]


def update_key_header():
    """the public half of the release key (tools/sign.py) for dll/update.c; none: the updater refuses everything"""
    p = os.path.join(ROOT, 'tools', 'update_pubkey.txt')
    key = bytes.fromhex(open(p).read().strip()) if os.path.exists(p) else b''
    text = chr(10).join(['// made by tools/build.py from tools/update_pubkey.txt: do not edit',
                         'static const unsigned char UPDATE_PUBKEY[] = {%s};' % (','.join(str(b) for b in key) or '0'), ''])
    h = os.path.join(OBJ, 'update_key.h')
    if not os.path.exists(h) or open(h).read() != text:
        open(h, 'w').write(text)


def ui_header():
    import zipfile
    out = ['// made by tools/build.py from the game files: do not edit',
           'typedef struct { const char *pak, *path; unsigned crc; unsigned size; const unsigned char *data; } UiFile;']
    rows = []
    for i, (pak, path, edit) in enumerate(UI_EDITS):
        z = zipfile.ZipFile(os.path.join(GAME, pak))
        info = z.getinfo(path)
        t = z.read(path)
        u = edit(t)
        assert len(u) == len(t), path
        out.append('static const unsigned char UI_DATA_%d[] = {' % i)
        out += [' ' + ','.join(str(c) for c in u[j:j + 40]) + ',' for j in range(0, len(u), 40)]
        out.append('};')
        rows.append('    {"%s", "%s", 0x%08xu, %du, UI_DATA_%d},' % (pak, path, info.CRC, info.file_size, i))
    out += ['static const UiFile UI_FILES[] = {'] + rows + ['};', '']
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'vehicle_ranges.py'), os.path.join(OBJ, 'vehicle_ranges.h')], check=True)
    h = os.path.join(OBJ, 'ui_files.h')
    text = chr(10).join(out)
    if not os.path.exists(h) or open(h).read() != text:
        open(h, 'w').write(text)


REA_SRC = os.path.join(ROOT, 'third_party', 'rea', 'xvidcore_rea_1067.dll')
REA_SHA = '8f60628635cf'


def rea_header():
    """the REA replay fix ported to 1.069 (tools/rea_port.py) as bytes for dll/rea.c, which runs it from memory:
    replays stay true to the battle without a second DLL in the game folder"""
    import hashlib
    h = os.path.join(OBJ, 'rea_image.h')
    if not os.path.exists(REA_SRC):
        print('WARNING: no', REA_SRC, '- the build has no replay fix (replays drift on 1.069)')
        text = '// made by tools/build.py: no REA source\nstatic const unsigned char REA_IMAGE[] = {0};\n'
    else:
        port = os.path.join(OBJ, 'rea_1069.dll')
        subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'rea_port.py'), REA_SRC, port], check=True, capture_output=True)
        d = open(port, 'rb').read()
        assert hashlib.sha256(d).hexdigest().startswith(REA_SHA), 'the REA port changed'
        text = chr(10).join(['// made by tools/build.py from %s by tools/rea_port.py: do not edit' % os.path.basename(REA_SRC),
                             'static const unsigned char REA_IMAGE[] = {'] +
                            [' ' + ','.join(str(c) for c in d[j:j + 40]) + ',' for j in range(0, len(d), 40)] + ['};', ''])
    if not os.path.exists(h) or open(h).read() != text:
        open(h, 'w').write(text)


def balance_tag(data_text):
    """version of the switch shown to players: the same for every build (full or competitive) made from the
    same dll/balance.c and the same copies, so equal tags mean the games agree on every purchase"""
    import zlib
    src = b''.join(open(os.path.join(ROOT, 'dll', f), 'rb').read().replace(b'\r\n', b'\n') for f in ('balance.c', 'pathing.c'))
    return '%04X' % (zlib.crc32(src + data_text.encode()) & 0xffff)


def mod_version():
    """what the player sees as the mod's version: when it was built and from which commit"""
    import subprocess
    import time
    try:
        rev = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    except OSError:
        rev = ''
    return time.strftime('%Y.%m.%d-%H%M') + ('-' + rev if rev else '')


def doom_objs():
    """doomgeneric's files, built apart: its exit() ends Doom's thread (dg_exit), its config and saves go to our folder"""
    if not os.path.isdir(DOOM):
        sys.exit('no %s: git clone https://github.com/ozkl/doomgeneric .local_doom/doomgeneric' % DOOM)
    d_main = os.path.join(DOOM, 'd_main.c')
    s = open(d_main, encoding='latin-1').read()
    if 'dg_config_dir' not in s:
        old = '        M_SetConfigDir(NULL);'
        assert s.count(old) == 1
        s = s.replace(old, '        { extern char *dg_config_dir(void); M_SetConfigDir(dg_config_dir()); }')
        open(d_main, 'w', encoding='latin-1').write(s)
    out_dir = os.path.join(OBJ, 'doom')
    os.makedirs(out_dir, exist_ok=True)
    os.makedirs(os.path.join(ROOT, '.local_doom', 'stub'), exist_ok=True)
    open(os.path.join(ROOT, '.local_doom', 'stub', 'SDL_mixer.h'), 'a').close()   # i_sound.c includes it with FEATURE_SOUND
    flags = ['-O2', '-w', '-I' + DOOM, '-I' + os.path.join(ROOT, '.local_doom', 'stub'), '-DFEATURE_SOUND',
             '-Dexit=dg_exit', '-D_DEFAULT_SOURCE', '-include', 'stdlib.h']
    objs = []
    for name in DOOM_SRC + ['doom_dg']:
        src = os.path.join(ROOT, 'dll', 'doom_dg.c') if name == 'doom_dg' else os.path.join(DOOM, name + '.c')
        o = os.path.join(out_dir, name + '.o')
        if not os.path.exists(o) or os.path.getmtime(o) < os.path.getmtime(src):
            print('compile doom', name)
            zig('cc', *TARGET, *flags, '-c', src, '-o', o)
        objs.append(o)
    return objs


def main():
    os.makedirs(OBJ, exist_ok=True)
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'imgui_skin.py'), IMGUI], check=True)   # GImGuiSkin into the submodule
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    tag = balance_tag(balance_header())
    ui_header()
    update_key_header()
    rea_header()
    CFLAGS.append('-DBALANCE_TAG="%s"' % tag)
    version = mod_version()
    CFLAGS.append('-DMOD_VERSION="%s"' % version)
    objs = [obj(s) for s in C_SRC + CPP_SRC + (['dll/doom.c'] if VARIANT == 'doom' else [])]
    if VARIANT == 'doom':
        objs += doom_objs()
    # no -static: with -shared zig would emit an ar archive; its libc++ is linked in statically anyway
    zig('c++', *TARGET, '-shared', '-O2', '-o', OUT, *objs, *LIBS)
    open(OUT + '.version', 'w').write(version)
    print('built', OUT, os.path.getsize(OUT) // 1024, 'KB, balance version', tag, 'mod version', version)


if __name__ == '__main__':
    main()
