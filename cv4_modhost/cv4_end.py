# cv4_end.py - the end of a game: its replay file and the picture of the map.
#
# The DLL queues the last screens itself (replay, statistics, ranking, Hall of
# Fame); cv4_screens shows them one after the other. Python 2.4.
import os, struct
import cv4_hud_live as L
import _cv4ui as U

EXT = ".CivBeyondSwordReplay"
SIDE = 512                         # of the picture, in dots
SIZE = SIDE * SIDE / 2             # DXT1: 8 bytes for 4 x 4 dots

# Colours measured by eye in real replays: (part of the type's name, dots, more dots)
LAND = (('OCEAN', (15, 40, 50), (18, 44, 54)), ('COAST', (24, 62, 72), (28, 68, 76)),
        ('SHALLOW', (32, 74, 78), (28, 66, 72)), ('SNOW', (200, 216, 236), (176, 192, 214)), ('ICE', (200, 216, 236), (176, 192, 214)),
        ('TUNDRA', (112, 108, 100), (92, 90, 86)), ('TAIGA', (112, 108, 100), (92, 90, 86)),
        ('BURNING', (226, 140, 40), (170, 80, 30)), ('DESERT', (178, 152, 110), (160, 134, 96)),
        ('BROKEN', (76, 70, 86), (60, 56, 70)), ('PERDITION', (96, 66, 46), (76, 50, 38)),
        ('MARSH', (62, 72, 48), (48, 58, 40)), ('PLAIN', (112, 104, 60), (96, 90, 52)), ('GRASS', (84, 90, 42), (72, 80, 38)))
WOOD = (30, 48, 18); HILL = (54, 52, 34); PEAK = (190, 194, 200)
# Which of the 16 dots take the second colour, two bits each.
SOME = (0x04000100, 0x00400010, 0x10000400, 0x01004000); HALF = (0x44114411, 0x11441144, 0x41144114, 0x14411441)

def _565(c): return (c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3

def paint():
    """The whole map, north on top, squeezed to a square."""
    C = L.GC[1]; gc = L.GC[0]; m = C.CyMap(); w = m.getGridWidth(); h = m.getGridHeight()
    kinds = {}; blocks = {}; out = []; n = SIDE / 4
    for by in range(n):
        y = h - 1 - (2 * by + 1) * h / (2 * n)
        for bx in range(n):
            x = (2 * bx + 1) * w / (2 * n)
            if (x, y) not in blocks:
                p = m.plot(x, y); t = p.getTerrainType()
                if t not in kinds:
                    kinds[t] = LAND[-1][1:]
                    try: s = gc.getTerrainInfo(t).getType()
                    except: s = ""
                    for part, a, b in LAND:
                        if part in s: kinds[t] = (a, b); break
                a, b = kinds[t]; dots = SOME
                if p.isPeak(): a = PEAK; b = HILL; dots = HALF
                elif not p.isWater():
                    f = p.getFeatureType(); s = ""
                    if f >= 0:
                        try: s = gc.getFeatureInfo(f).getType()
                        except: pass
                    if 'FOREST' in s or 'JUNGLE' in s: b = WOOD; dots = HALF
                    elif p.isHills(): b = HILL; dots = HALF
                blocks[(x, y)] = (_565(a), _565(b), dots)
            a, b, dots = blocks[(x, y)]
            out.append(struct.pack('<HHL', a, b, dots[(bx * 7 + by * 5) & 3]))
    return "".join(out)

def save(player):
    """CyGame.saveReplay: the EXE's part."""
    try:
        U.replay_paint(paint().encode('hex'))
        d = U.replay_dir()
        if not os.path.isdir(d): os.makedirs(d)
        import cv4_saves
        name = cv4_saves.filename(cv4_saves.default_name()).replace(' ', '_')
        n = len([1 for f in os.listdir(d) if f.lower().endswith(EXT.lower())])
        while os.path.exists(os.path.join(d, "%s_%d%s" % (name, n, EXT))): n += 1
        U.replay_save(int(player), os.path.join(d, "%s_%d%s" % (name, n, EXT)))
    except: L.oops('replay')

def picture(info):
    """The map picture of a replay as a file the engine can show, '' if none."""
    try:
        me = (info.getNumReplayMessages(), info.getFinalTurn(), info.getNormalizedScore()); path = None
        for l in U.replays().split('\n'):
            f = l.split('\t')
            if len(f) == 4 and (int(f[1]), int(f[2]), int(f[3])) == me: path = f[0]
        if path is None: return ""
        size = os.path.getsize(path)
        out = os.path.join(os.environ.get('TEMP', '.'), "cv4_replay_%08x.dds" % (hash("%s %d %d" % (path, size, os.path.getmtime(path))) & 0xffffffffL))
        if not os.path.exists(out):
            f = open(path, 'rb'); end = SIZE + 5 + len(U.mod_name()); f.seek(-end, 2); d = f.read(SIZE); f.close()
            head = 'DDS ' + struct.pack('<7L', 124, 0x81007, SIDE, SIDE, SIZE, 0, 0) + '\0' * 44
            head += struct.pack('<2L4s5L', 32, 4, 'DXT1', 0, 0, 0, 0, 0) + struct.pack('<5L', 0x1000, 0, 0, 0, 0)
            f = open(out, 'wb'); f.write(head + d); f.close()
        return out.replace('\\', '/')
    except: L.oops('replay picture'); return ""

def install(C):
    C.CyGame.saveReplay = lambda self, player: save(player)
