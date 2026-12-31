#!/usr/bin/env python3
"""Hidden test runs on a Mac: no window, no sound to hear. The Mac build, or a PC's Windows build under Wine.

  mac_drive.py NAME [-t LIMIT] [-s SAVE] [-x EXE] STEP... [-- OPTIONS]            one game
  mac_drive.py --pair NAME [-s SAVE] [--host EXE] [--join EXE] [--sec N] [-- OPTIONS]
                                                    two games, a deathmatch in Stalingrad, orders from both, every turn compared
STEP      w2.5 (wait), shot, cpu, "hold right 2.5" (a key held), or a line for --control: "click 400 290", "key esc", "wheel -1".
          menu: past the two films; load: from there to the quick save; tut: into the tutorial
-s        a saved game (P0001001.SAV): becomes the quick save of the player DEFAULT, with the COMM3.CFG beside it. Copied, never written to
-x, --host, --join   a commandos3.exe from a PC (build\\commandos3.exe), run under Wine; its picture stays 800x600 (in 1920x1080 the Vulkan
          part of Wine 11 fails). What Wine needs is said at wine_ready() below
OPTIONS   go to the game: --size 1920x1080, --pace, --net, --check; for the Windows build also --native, --dplay ours|ms

Pictures, log and saves go to work/runs/NAME. A run ends itself, after LIMIT seconds (60) at the latest. SOUND=raw writes what would be heard
into sound.raw there (the Mac build only)."""
import glob, os, re, shutil, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNS, WINE, TOOLS = os.path.join(HERE, 'work', 'runs'), os.path.join(HERE, 'work', 'wine'), os.path.join(HERE, 'tools')
WINE_BIN = '/Applications/Wine Stable.app/Contents/Resources/wine/bin/'
KEYS = {'esc': 0x1B, 'enter': 0x0D, 'return': 0x0D, 'space': 0x20, 'tab': 9, 'left': 0x25, 'up': 0x26, 'right': 0x27, 'down': 0x28,
        **{f'f{i}': 0x6F + i for i in range(1, 13)}}
MACROS = {'menu': 'w3.5|key esc|w1.6|key esc|w3.2', 'load': 'menu|click 400 290|w2.1|click 400 370|w9',
          'tut': 'menu|click 400 290|w2.1|click 400 290|w2.1|click 400 244|w2.1|click 400 554|w6|key esc|w3'}


# ---- Wine --------------------------------------------------------------------------------------------------------------
def wine_env():
    # COMM3_STARTED: --headless need not start itself again on a desktop of its own, there is no window anyway
    return dict(os.environ, WINEPREFIX=WINE, WINEDEBUG=os.environ.get('WINEDEBUG', '-all'), COMM3_STARTED='1', PCRECOMP_MUTE='1',
                WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d;dsound,dplayx,dpwsockx,dpmodemx=n')


def wine(*args):
    subprocess.run([WINE_BIN + args[0], *args[1:]], env=wine_env(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def linker():
    """LLVM's linker for Windows: `brew install lld`, or the one that comes with Rust."""
    if shutil.which('lld-link'): return ['lld-link'], os.environ
    for p in glob.glob(os.path.expanduser('~/.rustup/toolchains/*/lib/rustlib/*/bin/rust-lld')):
        return [p, '-flavor', 'link'], dict(os.environ, DYLD_LIBRARY_PATH=p.split('/lib/rustlib/')[0] + '/lib')
    sys.exit('no linker for the silent dsound.dll: brew install lld')


def silent_dsound(to):
    """tools/silent_dsound.c as a 32-bit dsound.dll. Without any sound device the game's film player reads an object that is not there."""
    link, env = linker()
    tmp = os.path.join(HERE, 'work', 'silent')
    os.makedirs(tmp, exist_ok=True)
    source = open(os.path.join(TOOLS, 'silent_dsound.c')).read()
    imports = re.findall(r'^DI .*?\bS (\w+)\((.*?)\);', source, re.M)
    with open(tmp + '/k32.def', 'w') as f:
        f.write('LIBRARY kernel32.dll\nEXPORTS\n')
        for n, args in imports: f.write('  _%s@%d\n' % (n, 0 if args == 'void' else 4 * (1 + re.sub(r'\([^()]*\)', '', args).count(','))))
    with open(tmp + '/dsound.def', 'w') as f: f.write('LIBRARY dsound.dll\nEXPORTS\n  DirectSoundCreate @1\n  DirectSoundEnumerateA @2\n')
    run = lambda *a: subprocess.run(a, cwd=tmp, env=env, check=True)
    run('clang', '-target', 'i686-pc-windows-msvc', '-O2', '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe', '-c',
        os.path.join(TOOLS, 'silent_dsound.c'), '-o', 'silent.obj')
    run(*link, '/lib', '/machine:x86', '/def:k32.def', '/out:k32.lib')
    run(*link, '/dll', '/machine:x86', '/nodefaultlib', '/entry:DllMain@12', '/def:dsound.def', '/out:dsound.dll', 'silent.obj', 'k32.lib')
    b = bytearray(open(tmp + '/dsound.dll', 'rb').read())        # the library wants _Sleep@4, kernel32 calls it Sleep
    for m in list(re.finditer(rb'_([A-Za-z]+)@\d+\0', bytes(b))): b[m.start():m.end()] = (m[1] + b'\0').ljust(m.end() - m.start(), b'\0')
    open(to, 'wb').write(b)


def wine_ready():
    """A Wine folder of its own, work/wine: neither window nor sound. Needed: Wine 11 (`brew install --cask wine-stable`), a linker (above), and
    in work/ms Microsoft's dplayx.dll, dpwsockx.dll, dpmodemx.dll and dplaysvr.exe, from the DirectX that old games bring along (dxnt.cab):
    the game asks the DLL for the address object, and Wine's own refuses its 16-bit names. --dplay ours, the default here, is still ours."""
    if not os.path.exists(WINE_BIN + 'wine'): sys.exit('no Wine: brew install --cask wine-stable')
    if os.path.exists(WINE + '/ready'): return
    ms = [os.path.join(HERE, 'work', 'ms', f) for f in ('dplayx.dll', 'dpwsockx.dll', 'dpmodemx.dll', 'dplaysvr.exe')]
    if not all(map(os.path.exists, ms)): sys.exit("Microsoft's DirectPlay is not in work/ms: " + ', '.join(os.path.basename(f) for f in ms))
    os.makedirs(WINE, exist_ok=True)
    wine('wineboot', '-i')
    for key, name, value in ((r'HKCU\Software\Wine\Drivers', 'Graphics', 'null'), (r'HKCU\Software\Wine\Drivers', 'Audio', ''),
                             (r'HKCU\Software\Wine\Direct3D', 'renderer', 'vulkan')):
        wine('wine', 'reg', 'add', key, '/v', name, '/d', value, '/f')
    wine('wineserver', '-w')
    for link in glob.glob(WINE + '/drive_c/users/*/*'):          # Wine links these to the real Documents, Desktop and so on
        if os.path.islink(link):
            os.unlink(link)
            os.mkdir(link)
    system = WINE + '/drive_c/windows/syswow64/'
    for f in ms: shutil.copyfile(f, system + os.path.basename(f))
    silent_dsound(system + 'dsound.dll')
    open(WINE + '/ready', 'w').close()


def windows_path(p): return 'Z:' + os.path.abspath(p).replace('/', '\\')


# ---- one game ----------------------------------------------------------------------------------------------------------
def expand(steps):
    r = []
    for s in steps: r += expand(MACROS[s].split('|')) if s in MACROS else [s]
    return r


class Game:
    def __init__(self, name, steps, options=(), limit=60, save=None, exe=None):
        self.name, self.steps, self.limit, self.exe, self.shots = name, expand(steps), limit, exe, []
        self.out = os.path.join(RUNS, name)
        shutil.rmtree(self.out, ignore_errors=True)
        data = os.path.join(self.out, 'data')
        os.makedirs(data + '/Output')
        self.control, self.log = os.path.join(self.out, 'control'), os.path.join(self.out, 'log')
        open(self.control, 'w').close()
        game = os.path.join(HERE, 'game')
        if exe:                                          # it writes into the game's folder: a clone, no space taken
            data = os.path.join(self.out, 'game')
            subprocess.run(['cp', '-Rc', game, data], check=True)
            env = wine_env()
            args = [WINE_BIN + 'wine', os.path.abspath(exe), '--run', '--headless', '--game', windows_path(data), '--rebased',
                    windows_path(os.path.join(HERE, 'work', 'rebased')), '--control', windows_path(self.control), '--watchdog', str(limit)]
            if '--dplay' not in options: args += ['--dplay', 'ours']
        else:
            env = dict(os.environ, SDL_MAC_BACKGROUND_APP='1', SDL_AUDIODRIVER='disk' if os.environ.get('SOUND') == 'raw' else 'dummy',
                       SDL_DISKAUDIOFILE=os.path.join(self.out, 'sound.raw'))
            args = [os.path.join(HERE, 'build-mac', 'commandos3'), '--game', game, '--headless', '--data', data, '--control', self.control,
                    '--watchdog', str(limit)]
        if save:
            shutil.copyfile(save, data + '/Output/QS0000.SAV')
            cfg = os.path.join(os.path.dirname(os.path.abspath(save)), 'COMM3.CFG')
            if os.path.exists(cfg): shutil.copyfile(cfg, data + '/Output/COMM3.CFG')
        self.start = time.time()
        self.p = subprocess.Popen(args + list(options), cwd=HERE, env=env, stdout=open(self.log, 'w'), stderr=subprocess.STDOUT)

    def left(self): return self.p.poll() is None and time.time() - self.start < self.limit

    def say(self, line, rest=0.35):
        if self.exe:                                     # the Windows host's names for the same
            m = re.fullmatch(r'key (\w+)', line)
            if m: line = 'key %d' % KEYS.get(m[1], ord(m[1][0].upper()))
            if line.startswith('shot '): line = 'shot ' + windows_path(line[5:-4] + '.bmp')
        with open(self.control, 'a') as f: f.write(line + '\n')
        time.sleep(rest)

    def play(self):
        for s in self.steps:
            m, h = re.fullmatch(r'w([\d.]+)', s), re.fullmatch(r'hold (\w+) ([\d.]+)', s)
            until = time.time() + float(m[1]) if m else 0
            while m and time.time() < until and self.left(): time.sleep(0.05)
            if not self.left(): break
            if s == 'shot':
                self.shots.append(os.path.join(self.out, '%02d.png' % (len(self.shots) + 1)))
                self.say('shot ' + self.shots[-1])
            elif s == 'cpu': print(self.name, '%cpu, KB:', subprocess.run(['ps', '-o', '%cpu=,rss=', '-p', str(self.p.pid)], capture_output=True, text=True).stdout.strip())
            elif h:
                self.say('down ' + h[1], float(h[2]))
                self.say('up ' + h[1])
            elif not m: self.say(s)
        if self.p.poll() is None: self.say('quit')
        try: self.p.wait(15)
        except subprocess.TimeoutExpired: self.p.kill()
        for s in self.shots:                             # a PC's pictures are .bmp
            if os.path.exists(s[:-4] + '.bmp'):
                subprocess.run(['sips', '-s', 'format', 'png', s[:-4] + '.bmp', '--out', s], stdout=subprocess.DEVNULL)
                os.remove(s[:-4] + '.bmp')
        text = open(self.log, errors='replace').read()
        late = re.findall(r'^\[pace\].*', text, re.M)
        print(f'{self.name}: exit {self.p.returncode} after {time.time() - self.start:.0f} s, {len(self.shots)} pictures'
              + (f'; {late[-1]}' if late else '') + ('; CRASHED, see its log' if '=== fault' in text or '=== crash' in text else ''))


# ---- two games ---------------------------------------------------------------------------------------------------------
def compare(games):
    """Each turn's sum of where everybody is, both sides' own, from both logs. The [check] lines in one log do not do: a game hears its own sums
    too, and goes on counting when the other has gone. The original code (--native) writes none of its own: there it is what the other side
    received beyond its own, which a host hears twice and a player once (seen with the check off on the other side, in its COMM3.CFG too)."""
    own, got = [], []
    for g in games:
        own.append({})
        got.append({})
        for kind, turn, s in re.findall(r'^\[sum\] (own|got) turn (\d+) (\w+)', open(g.log, errors='replace').read(), re.M):
            if kind == 'own': own[-1][int(turn)] = s
            else: got[-1].setdefault(int(turn), []).append(s)
    if all(own):
        both = sorted(set(own[0]) & set(own[1]))
        bad = [t for t in both if own[0][t] != own[1][t]]
    else:
        i = 0 if own[0] else 1
        both = sorted(t for t in own[i] if len(got[i].get(t, [])) > 2 - i)
        bad = [t for t in both if set(got[i][t]) != {own[i][t]}]
    print(f'{len(both)} turns in both, {len(bad)} DIFFERENT' + (f', the first is {bad[0]}' if bad else ''))


def pair(name, options, save, host, join, sec):
    start = (['w3.5'] if host or join else []) + ['menu', 'click 400 330', 'w5', 'click 400 280', 'w0.5', 'key enter', 'w3.5']
    def orders(exe, a, b, c, d):                         # a man chosen with 1, sent twice; under Wine the picture is 800x600
        x, y = (c, d) if exe else (a, b)
        return ['key 1', 'w0.5', 'move %d %d' % x, 'w0.4', 'shot', 'click %d %d' % x, 'w5', 'shot', 'w1.5', 'move %d %d' % y, 'w0.4',
                'click %d %d' % y, 'w%g' % max(6, sec - 10), 'shot']
    size = lambda exe: [] if exe or '--size' in options else ['--size', '1920x1080']
    first = start + ['click 279 500', 'w15', 'click 280 410', 'w3', 'click 280 410', 'w7'] + orders(host, (1000, 400), (1150, 330), (420, 260), (520, 330))
    second = start + ['w3.5', 'click 519 500', 'w4', 'click 400 280', 'w0.5', 'click 279 535', 'w3.5', 'shot', 'w14'] + \
        orders(join, (800, 700), (900, 560), (420, 260), (520, 330))
    for exe in (host, join):
        if not exe: continue
        if '--size' in options: sys.exit('--size: not with Wine')
    ours = lambda exe: [o for i, o in enumerate(options) if exe or not (o in ('--native', '--dplay') or i and options[i - 1] == '--dplay')]
    games = [Game(name + '-host', first, ['--net', '--check', *size(host), *ours(host)], 80 + sec, save, host),
             Game(name + '-join', second, ['--net', '--check', *size(join), *ours(join)], 80 + sec, save, join)]
    threads = [threading.Thread(target=g.play) for g in games]
    for t in threads: t.start()
    for t in threads: t.join()
    compare(games)


def main():
    a = sys.argv[1:]
    options = a[a.index('--') + 1:] if '--' in a else []
    a = a[:a.index('--')] if '--' in a else a
    given, rest = {}, []
    while a:
        if a[0] in ('-t', '-s', '-x', '--host', '--join', '--pair', '--sec') and len(a) > 1: given[a[0]], a = a[1], a[2:]
        else: rest, a = rest + a[:1], a[1:]
    if not given.get('--pair') and not rest: sys.exit(__doc__)
    exes = [given.get(k) for k in ('-x', '--host', '--join')]
    if any(exes): wine_ready()
    try:
        if '--pair' in given: pair(given['--pair'], options, given.get('-s'), exes[1], exes[2], int(given.get('--sec', 22)))
        else: Game(rest[0], rest[1:], options, int(given.get('-t', 60)), given.get('-s'), exes[0]).play()
    finally:
        if any(exes): wine('wineserver', '-k')           # nothing of ours stays behind


main()
