#!/usr/bin/env python3
"""cv4test.py - start, drive, watch and stop cv4_modhost + cv4_engine for tests.

One session at a time (the host allows one instance). Everything a session
writes goes to its run folder (default build/cv4test): logs, the player's
options and saves (so the user's own are never touched), pictures, results.

    cv4test.py start [--new PLAYERS | --load SAVE] [--cheats] [--stub] [--wait game|menu]
    cv4test.py state [--game]               what the processes and the engine say
    cv4test.py shot [FILE]                  a picture of the window, now
    cv4test.py video SECONDS [--fps N]      an .mp4 film (needs ffmpeg: env FFMPEG or the PATH; without it an animated .png)
    cv4test.py click X Y [--right|--middle|--double] [--shift --ctrl --alt]
    cv4test.py click --name NAME            the middle of a thing on screen (see "hits")
    cv4test.py press|release|move X Y [--right] ;  drag X1 Y1 X2 Y2 [--right] ;  wheel N
    cv4test.py key NAME [--shift --ctrl --alt]     (SDL names: Return, Escape, F1, Z, Space ...)
    cv4test.py hold NAME MS [--shift ...]   keep a key down for MS milliseconds (arrows move the map)
    cv4test.py text "words to type"
    cv4test.py look X Y                     centre the view on a plot
    cv4test.py hits [--grep TEXT]           every clickable thing with its place
    cv4test.py wait game|menu|hud|screen|no-screen|popup|no-popup|idle [--timeout S]
    cv4test.py wait --log REGEX [--timeout S]
    cv4test.py py "python 2.4 code"         run in the live game; out(...) prints back
    cv4test.py py --file script.py
    cv4test.py log [-n LINES] [--grep REGEX]
    cv4test.py stop

Exit code 0 = done, 1 = failed (timeout, not running, engine did not answer).
The engine side is the "live control" part of TestInput in cv4_engine/main.cpp
(env CV4_ENGINE_CONTROL); the game side is the host's pyexec.txt.
"""
import argparse, json, os, re, struct, subprocess, sys, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
HOST = os.path.join(ROOT, "cv4_modhost", "cv4_modhost.exe")
def _ucrt():
    """MSYS2's ucrt64\\bin: CV4_UCRT, else MSYS_ROOT of config.local.sh / config.sh, else the usual place."""
    if os.environ.get("CV4_UCRT"): return os.environ["CV4_UCRT"]
    for f in ("config.local.sh", "config.sh"):
        try: m = re.search(r'MSYS_ROOT(?::=|=)([^}\s"]+)', open(os.path.join(ROOT, f)).read())
        except IOError: m = None
        if m:
            p = m.group(1)
            if re.match(r"/[a-zA-Z]/", p): p = p[1].upper() + ":" + p[2:]
            return os.path.join(p.replace("/", os.sep), "ucrt64", "bin")
    return r"C:\msys64\ucrt64\bin"
UCRT = _ucrt()
CIV4 = os.environ.get("CIV4_DIR", r"C:\Program Files (x86)\Steam\steamapps\common\Sid Meier's Civilization IV Beyond the Sword")
MOD_DLL = os.path.join(CIV4, "Beyond the Sword", "Mods", "Ashes of Erebus", "Assets", "CvGameCoreDLL.dll")


class Fail(Exception):
    pass


class Session(object):
    def __init__(self, run):
        self.run = os.path.abspath(run)
        self.ctl = os.path.join(self.run, "ctl")
        self.file = os.path.join(self.run, "session.json")
        self.log = os.path.join(self.run, "host.log")
        self.info = {}
        if os.path.isfile(self.file):
            try: self.info = json.load(open(self.file))
            except ValueError: self.info = {}

    # ---- processes ------------------------------------------------------------
    @staticmethod
    def alive(pid):
        if not pid: return False
        out = subprocess.run(["tasklist", "/FI", "PID eq %d" % pid, "/FO", "CSV", "/NH"],
                             capture_output=True, text=True).stdout
        return ('"%d"' % pid) in out

    @staticmethod
    def running(names=("cv4_modhost.exe", "cv4_engine.exe", "stub.exe")):
        out = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True).stdout
        found = []
        for line in out.splitlines():
            f = [x.strip('"') for x in line.split('","')]
            if len(f) > 1 and f[0].lower() in names: found.append((f[0], int(f[1])))
        return found

    def adopt(self):
        """Exit to the main menu, loading a save or changing the mod starts a new host for
        the same engine. If ours has ended, take the one that writes this session's log."""
        if not self.info.get("host") or self.alive(self.info["host"]): return
        r = subprocess.run(["powershell", "-NoProfile", "-Command",
                            "Get-CimInstance Win32_Process -Filter \"Name='cv4_modhost.exe'\" | ForEach-Object { '{0}|{1}' -f $_.ProcessId, $_.CommandLine }"],
                           capture_output=True, text=True)
        want = os.path.normcase(os.path.normpath(self.log))
        for line in r.stdout.splitlines():
            pid, _, cmd = line.partition("|")
            if want in os.path.normcase(cmd.replace("/", "\\")) and pid.strip().isdigit():
                self.info["host"] = int(pid); self.save()
                return

    def engine_pid(self):
        if self.info.get("engine"): return self.info["engine"]
        try:
            with open(self.log, "r", errors="replace") as h: head = h.read(4000)
        except IOError: return 0
        m = re.search(r"engine spawned pid=(\d+)", head)
        pid = int(m.group(1)) if m else 0
        if not pid and self.info.get("host"):
            # Host and engine write one log; their lines can run into each other. Then: the host's child.
            r = subprocess.run(["powershell", "-NoProfile", "-Command",
                                "(Get-CimInstance Win32_Process -Filter 'ParentProcessId=%d' | Where-Object { $_.Name -ne 'conhost.exe' } | Select-Object -First 1).ProcessId" % self.info["host"]],
                               capture_output=True, text=True)
            try: pid = int(r.stdout.strip())
            except ValueError: pid = 0
        if pid:
            self.info["engine"] = pid; self.save()
        return self.info.get("engine", 0)

    def save(self):
        with open(self.file, "w") as h: json.dump(self.info, h, indent=1)

    def start(self, a):
        others = self.running(("cv4_modhost.exe",))
        if others: raise Fail("a host is already running (pid %s): stop it first" % ", ".join(str(p) for _, p in others))
        for d in (self.run, self.ctl, os.path.join(self.run, "saves"), os.path.join(self.run, "shots")): os.makedirs(d, exist_ok=True)
        for n in ("cmd.txt", "cmd.taken", "ack.txt", "state.json", "hits.txt"):
            try: os.remove(os.path.join(self.ctl, n))
            except OSError: pass
        for n in ("pyexec.txt", "host.log"):
            try: os.remove(os.path.join(self.run, n))
            except OSError: pass
        options = os.path.join(self.run, "cv4_settings.json")
        if a.options: options = os.path.abspath(a.options)     # as it is, even if not there: the first-run case
        elif not os.path.isfile(options) or a.fresh_options:
            src = os.path.join(ROOT, "cv4_modhost", "cv4_settings.json")
            open(options, "w").write(open(src).read() if os.path.isfile(src) else '{ "default": {} }\n')
        env = dict(os.environ)
        if a.host:
            # A released folder brings its own libraries; like play.cmd, only the game's folder is added.
            env["PATH"] = os.path.join(CIV4, "Beyond the Sword") + os.pathsep + os.pathsep.join(
                p for p in env.get("PATH", "").split(os.pathsep) if "msys64" not in p.lower())
        else:
            env["PATH"] = UCRT + os.pathsep + env.get("PATH", "")
        env["CV4_SAVE_DIR"] = os.path.join(self.run, "saves")
        env["CV4_ENGINE_CONTROL"] = self.ctl
        if a.cheats: env["CV4_CHEATS"] = "1"
        for kv in a.env or []:
            k, _, v = kv.partition("="); env[k] = v
        cmd = [a.host or HOST, a.dll or MOD_DLL, "--log", self.log, "--options", options]
        if a.stub: cmd += ["--engine", self.stub()]
        if a.load: cmd += ["--load", os.path.abspath(a.load), "--autostart", "startgame"]     # without it the host waits at the menu
        elif a.new: cmd += ["--autostart", "startgame\tplayers=%d" % a.new + (a.script and "\tscript=" + a.script or "")]
        flags = 0x00000008 | 0x00000200          # DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP
        out = open(os.path.join(self.run, "host.out"), "w")
        p = subprocess.Popen(cmd, cwd=self.run, env=env, stdout=out, stderr=subprocess.STDOUT,
                             stdin=subprocess.DEVNULL, creationflags=flags)
        self.info = {"host": p.pid, "engine": 0, "started": time.time(), "stub": bool(a.stub),
                     "seq": 0, "command": cmd}
        self.save()
        print("started: host pid %d, run folder %s" % (p.pid, self.run))
        if a.wait: self.wait(a.wait, a.timeout)

    def stub(self):
        exe = os.path.join(ROOT, "build", "cv4test_stub.exe")
        if not os.path.isfile(exe):
            env = dict(os.environ); env["PATH"] = UCRT + os.pathsep + env.get("PATH", "")
            ipc = os.path.join(ROOT, "cv4_ipc")
            r = subprocess.run(["clang", "-O1", "-o", exe, os.path.join(HERE, "headless_stub", "stub.c"),
                                os.path.join(ipc, "cv4_ipc_sock.c"), "-I" + ipc, "-lws2_32"], env=env, capture_output=True, text=True)
            if r.returncode: raise Fail("could not build the stub engine:\n" + r.stderr)
        return exe

    def stop(self):
        host, engine = self.info.get("host", 0), self.engine_pid()
        if self.alive(engine) and not self.info.get("stub"):
            try: self.send(["quit"], wait=False)
            except Fail: pass
            for _ in range(25):
                if not self.alive(engine) and not self.alive(host): break
                time.sleep(0.2)
        for pid in (host, engine):
            if self.alive(pid): subprocess.run(["taskkill", "/PID", str(pid), "/F"], capture_output=True)
        time.sleep(0.5)
        left = [pid for pid in (host, engine) if self.alive(pid)]
        if left: raise Fail("still running: %s" % left)
        # a stub started by the host ends with it; say so if one is left
        print("stopped (host %s, engine %s)" % (host or "-", engine or "-"))

    # ---- talking to the engine ---------------------------------------------------
    def need_engine(self):
        if self.info.get("stub"): raise Fail("this session runs the window-less stub: no engine to ask")
        if not self.alive(self.engine_pid()): raise Fail("the engine is not running")

    def send(self, lines, wait=True, timeout=30.0):
        """Hand lines to the engine; with wait, return when it has done them all."""
        self.need_engine()
        cmd = os.path.join(self.ctl, "cmd.txt"); tmp = os.path.join(self.ctl, "cmd.new")
        end = time.time() + timeout
        while os.path.exists(cmd):               # the last batch has not been taken yet
            if time.time() > end: raise Fail("the engine does not take commands (is it frozen?)")
            time.sleep(0.02)
        self.info["seq"] = seq = self.info.get("seq", 0) + 1
        self.save()
        ack = os.path.join(self.ctl, "ack.txt")
        try: os.remove(ack)           # the engine cannot replace a file this tool is just reading
        except OSError: pass
        with open(tmp, "w", newline="\n") as h:
            for l in lines: h.write(l + "\n")
            if wait: h.write("ack %d\n" % seq)
        os.replace(tmp, cmd)
        if not wait: return
        while time.time() < end:
            try:
                if open(ack).read().strip() == str(seq): return
            except (IOError, OSError): pass
            time.sleep(0.02)
        raise Fail("the engine did not finish the commands in %.0f s" % timeout)

    def ask(self, verb, name, timeout=10.0):
        path = os.path.join(self.ctl, name)
        try: os.remove(path)
        except OSError: pass
        self.send(["%s %s" % (verb, path)], timeout=timeout)
        end = time.time() + timeout
        while time.time() < end:
            if os.path.isfile(path):
                try: return open(path, "r", encoding="utf-8", errors="replace").read()
                except (IOError, OSError): pass
            time.sleep(0.02)
        raise Fail("no answer to '%s'" % verb)

    def engine_state(self, timeout=10.0):
        return json.loads(self.ask("state", "state.json", timeout))

    def hits(self):
        out = []
        for l in self.ask("hits", "hits.txt").splitlines():
            f = l.split("\t")
            if len(f) >= 6: out.append({"where": f[0], "name": f[1], "box": [float(v) for v in f[2:6]], "text": f[6] if len(f) > 6 else ""})
        return out

    def shot(self, path=None, timeout=15.0):
        if not path: path = os.path.join(self.run, "shots", time.strftime("%H%M%S") + "_%03d.png" % (time.time() * 1000 % 1000))
        path = os.path.abspath(path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        try: os.remove(path)
        except OSError: pass
        self.send(["shot " + path])
        self.settled([path], timeout)
        return path

    @staticmethod
    def settled(paths, timeout):
        """Wait until the files are there and no longer grow."""
        end = time.time() + timeout; last = None
        while time.time() < end:
            try: sizes = [os.path.getsize(p) for p in paths]
            except OSError: sizes = None
            if sizes and min(sizes) > 0 and sizes == last: return
            last = sizes
            time.sleep(0.15)
        raise Fail("picture not written: %s" % paths[-1])

    def video(self, seconds, fps, out=None, keep=False):
        n = max(1, int(round(seconds * fps))); gap = max(1, int(round(1000.0 / fps)))
        d = os.path.join(self.run, "video", time.strftime("%H%M%S"))
        os.makedirs(d, exist_ok=True)
        self.send(["record %d %d %s" % (n, gap, d)])
        frames = [os.path.join(d, "f%05d.png" % i) for i in range(n)]
        time.sleep(seconds)
        self.settled(frames, 20.0 + seconds)
        ff = ffmpeg()
        if ff:
            out = os.path.abspath(out or (d + ".mp4"))
            r = subprocess.run([ff, "-y", "-loglevel", "error", "-framerate", "%g" % fps, "-i", os.path.join(d, "f%05d.png"),
                                "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "20", "-movflags", "+faststart", out],
                               capture_output=True, text=True)
            if r.returncode: raise Fail("ffmpeg: " + r.stderr.strip()[-400:])
            if not keep:
                for p in frames: os.remove(p)
                os.rmdir(d)
        else:
            out = os.path.abspath(out or (d + ".png"))
            apng(frames, out, gap)
        return d, out, n

    # ---- the game (host) ---------------------------------------------------------
    def py(self, code, timeout=60.0):
        """Run Python 2.4 in the live game. out(x) in the code prints back here."""
        if not self.alive(self.info.get("host", 0)): raise Fail("the host is not running")
        res = os.path.join(self.run, "py_result.txt"); px = os.path.join(self.run, "pyexec.txt")
        try: os.remove(res)
        except OSError: pass
        body = "\n".join("        " + l for l in code.replace("\r", "").split("\n"))
        script = ("def _cv4test():\n    import traceback\n    _lines = []\n    def out(*a):\n        _lines.append(u' '.join([unicode(x) for x in a]))\n"
                  "    try:\n%s\n        pass\n    except:\n        _lines.append(u'ERROR ' + unicode(traceback.format_exc(), 'latin-1'))\n"
                  "    _h = open(r'%s', 'w'); _h.write(u'\\n'.join(_lines).encode('utf-8')); _h.close()\n    _h = open(r'%s', 'w'); _h.write('1'); _h.close()\n_cv4test()\n"
                  % (body, res + ".part", res + ".done"))
        for p in (res + ".part", res + ".done"):
            try: os.remove(p)
            except OSError: pass
        end = time.time() + timeout
        while os.path.exists(px):
            if time.time() > end: raise Fail("the host does not take scripts (game not in its live loop yet?)")
            time.sleep(0.05)
        with open(px + ".new", "w", newline="\n") as h: h.write(script)
        os.replace(px + ".new", px)
        while time.time() < end:
            if os.path.isfile(res + ".done"):
                return open(res + ".part", "r", encoding="utf-8", errors="replace").read()
            time.sleep(0.05)
        raise Fail("the script did not finish in %.0f s" % timeout)

    GAME = """import CvPythonExtensions as C, cv4_popup, cv4_screens, _cv4ui
g = C.CyGame(); gc = C.CyGlobalContext(); me = g.getActivePlayer(); p = gc.getPlayer(me)
out('turn %d' % g.getGameTurn())
out('player %d %s units %d cities %d gold %d' % (me, gc.getLeaderHeadInfo(p.getLeaderType()).getType(), p.getNumUnits(), p.getNumCities(), p.getGold()))
out('turn_active %d autoplay %d debug %d' % (p.isTurnActive(), g.getAIAutoPlay(), g.isDebugMode()))
out('selection %s' % (_cv4ui.selection() or '-'))
out('mode %d' % _cv4ui.mode())
out('screens %s' % (','.join([m.name for m in cv4_screens.OPEN]) or '-'))
out('script_popups %d' % len(cv4_popup.QUEUE))"""

    # ---- waiting -------------------------------------------------------------------
    def log_text(self):
        try: return open(self.log, "r", errors="replace").read()
        except IOError: return ""

    def wait(self, what, timeout, pattern=None):
        end = time.time() + timeout
        test = {
            "game": lambda s: s["state"] == "game" and s["hud_ready"],
            "menu": lambda s: s["state"] == "menu" and s["host_phase"] in (1, 6),
            "hud": lambda s: s["hud_ready"],
            "screen": lambda s: s["screen"], "no-screen": lambda s: not s["screen"],
            "popup": lambda s: s["popup"], "no-popup": lambda s: not s["popup"],
            "idle": lambda s: s["pending"] == 0,
        }
        while time.time() < end:
            if not self.alive(self.info.get("host", 0)): raise Fail("the host has ended; last log lines:\n" + self.tail(8))
            if pattern:
                if re.search(pattern, self.log_text()): return
            elif self.info.get("stub"):
                t = self.log_text()
                if (what == "game" and "[unitsnap] posted" in t) or (what == "menu" and "entering idle loop" in t): return
            else:
                try:
                    if test[what](self.engine_state(timeout=5.0)): return
                except Fail: pass
            time.sleep(0.5)
        raise Fail("waited %.0f s for %s in vain; last log lines:\n%s" % (timeout, pattern or what, self.tail(8)))

    def tail(self, n, grep=None):
        lines = [l for l in self.log_text().splitlines()
                 if "MLFEnumerateFiles" not in l and "xml.log]" not in l and not l.startswith("[xml]")]
        if grep: lines = [l for l in lines if re.search(grep, l)]
        return "\n".join(l[:300] for l in lines[-n:])


def ffmpeg():
    """ffmpeg.exe: env FFMPEG, or the PATH. None: films are animated PNGs."""
    import shutil
    for p in (os.environ.get("FFMPEG"), shutil.which("ffmpeg")):
        if p and os.path.isfile(p): return p
    return None


def apng(frames, out, gap_ms):
    """Join PNG pictures of one size into one animated PNG (plays in a browser)."""
    def chunks(data):
        at = 8
        while at < len(data):
            n, kind = struct.unpack(">I4s", data[at:at + 8])
            yield kind, data[at + 8:at + 8 + n]
            at += 12 + n
    def chunk(kind, body): return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
    first = open(frames[0], "rb").read()
    ihdr = [b for k, b in chunks(first) if k == b"IHDR"][0]
    w, h = struct.unpack(">II", ihdr[:8])
    res = [b"\x89PNG\r\n\x1a\n", chunk(b"IHDR", ihdr), chunk(b"acTL", struct.pack(">II", len(frames), 0))]
    seq = 0
    for i, f in enumerate(frames):
        data = first if i == 0 else open(f, "rb").read()
        res.append(chunk(b"fcTL", struct.pack(">IIIIIHHBB", seq, w, h, 0, 0, gap_ms, 1000, 0, 0))); seq += 1
        for k, b in chunks(data):
            if k != b"IDAT": continue
            if i == 0: res.append(chunk(b"IDAT", b))
            else: res.append(chunk(b"fdAT", struct.pack(">I", seq) + b)); seq += 1
    res.append(chunk(b"IEND", b""))
    with open(out, "wb") as h: h.write(b"".join(res))


def mods(a): return (1 if a.shift else 0) | (2 if a.ctrl else 0) | (4 if a.alt else 0)

def with_mods(a, lines):
    m = mods(a)
    return (["mods %d" % m] + lines + ["mods 0"]) if m else lines


def main():
    for stream in (sys.stdout, sys.stderr):          # game texts hold letters a console page may lack
        try: stream.reconfigure(errors="replace")
        except AttributeError: pass
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--run", default=os.path.join(ROOT, "build", "cv4test"), help="the session's folder")
    sub = ap.add_subparsers(dest="verb", required=True)
    def keys(p):
        for k in ("shift", "ctrl", "alt"): p.add_argument("--" + k, action="store_true")
    p = sub.add_parser("start"); p.add_argument("--new", type=int, metavar="PLAYERS"); p.add_argument("--load", metavar="SAVE")
    p.add_argument("--cheats", action="store_true"); p.add_argument("--stub", action="store_true", help="no window: the host alone")
    p.add_argument("--dll", help="another mod's CvGameCoreDLL.dll")
    p.add_argument("--host", help="cv4_modhost.exe of an unpacked release, to test that instead of the build here"); p.add_argument("--env", action="append", metavar="NAME=VALUE")
    p.add_argument("--fresh-options", action="store_true"); p.add_argument("--script", help="map script of a new game"); p.add_argument("--options", help="settings file to use as it is"); p.add_argument("--wait", choices=["game", "menu"]); p.add_argument("--timeout", type=float, default=300)
    sub.add_parser("stop")
    p = sub.add_parser("state"); p.add_argument("--game", action="store_true", help="also ask the game itself")
    p = sub.add_parser("shot"); p.add_argument("file", nargs="?")
    p = sub.add_parser("video"); p.add_argument("seconds", type=float); p.add_argument("--fps", type=float, default=10); p.add_argument("--out")
    p.add_argument("--keep", action="store_true", help="keep the single pictures beside the film")
    p = sub.add_parser("click"); p.add_argument("x", nargs="?", type=float); p.add_argument("y", nargs="?", type=float)
    p.add_argument("--name"); p.add_argument("--right", action="store_true"); p.add_argument("--middle", action="store_true"); p.add_argument("--double", action="store_true"); keys(p)
    for v in ("press", "release", "move"):
        p = sub.add_parser(v); p.add_argument("x", type=float); p.add_argument("y", type=float); p.add_argument("--right", action="store_true"); keys(p)
    p = sub.add_parser("drag"); [p.add_argument(n, type=float) for n in ("x1", "y1", "x2", "y2")]; p.add_argument("--right", action="store_true"); keys(p)
    p = sub.add_parser("wheel"); p.add_argument("n", type=float)
    p = sub.add_parser("key"); p.add_argument("name"); keys(p)
    p = sub.add_parser("hold"); p.add_argument("name"); p.add_argument("ms", type=int); keys(p)
    p = sub.add_parser("text"); p.add_argument("words")
    p = sub.add_parser("look"); p.add_argument("x", type=int); p.add_argument("y", type=int)
    p = sub.add_parser("hits"); p.add_argument("--grep")
    p = sub.add_parser("wait"); p.add_argument("what", nargs="?", choices=["game", "menu", "hud", "screen", "no-screen", "popup", "no-popup", "idle"])
    p.add_argument("--log", metavar="REGEX"); p.add_argument("--timeout", type=float, default=120)
    p = sub.add_parser("py"); p.add_argument("code", nargs="?"); p.add_argument("--file"); p.add_argument("--timeout", type=float, default=60)
    p = sub.add_parser("log"); p.add_argument("-n", type=int, default=20); p.add_argument("--grep")
    a = ap.parse_args()
    s = Session(a.run)
    if a.verb != "start": s.adopt()
    try:
        v = a.verb
        if v == "start": s.start(a)
        elif v == "stop": s.stop()
        elif v == "state":
            st = {"host": {"pid": s.info.get("host", 0), "alive": s.alive(s.info.get("host", 0))},
                  "engine": {"pid": s.engine_pid(), "alive": s.alive(s.engine_pid())}, "run": s.run}
            t = s.log_text()
            st["log"] = {"exceptions": len(re.findall(r"\*\*\* VEH|RAISED 0x", t)), "python_errors": t.count("Traceback"),
                         "unit_snapshots": t.count("[unitsnap] posted")}
            if st["engine"]["alive"] and not s.info.get("stub"):
                try: st["engine"].update(s.engine_state())
                except Fail as e: st["engine"]["answer"] = str(e)
            if a.game and st["host"]["alive"]:
                try: st["game"] = dict(l.split(" ", 1) for l in s.py(s.GAME).splitlines() if " " in l)
                except Fail as e: st["game"] = str(e)
            print(json.dumps(st, indent=1))
        elif v == "shot": print(s.shot(a.file))
        elif v == "video":
            d, out, n = s.video(a.seconds, a.fps, a.out, a.keep)
            print("film of %d pictures: %s" % (n, out))
        elif v == "click":
            x, y = a.x, a.y
            if a.name:
                found = [h for h in s.hits() if h["name"] == a.name] or [h for h in s.hits() if a.name.lower() in (h["name"] + " " + h["text"]).lower()]
                if not found: raise Fail("nothing on screen is called '%s' (see: cv4test.py hits)" % a.name)
                b = found[-1]["box"]; x, y = (b[0] + b[2]) / 2, (b[1] + b[3]) / 2
                print("clicking %s '%s' at %.0f %.0f" % (found[-1]["where"], found[-1]["name"], x, y))
            elif x is None or y is None: raise Fail("click needs X Y or --name")
            verb = "right" if a.right else "middle" if a.middle else "double" if a.double else "left"
            s.send(with_mods(a, ["%s %.0f %.0f" % (verb, x, y), "wait 150"]))
        elif v in ("press", "release", "move"):
            verb = v if v == "move" else ("r" + v if a.right else v)
            s.send(with_mods(a, ["%s %.0f %.0f" % (verb, a.x, a.y)]) if v != "release" else ["%s %.0f %.0f" % (verb, a.x, a.y), "mods 0"])
        elif v == "drag":
            pre = "r" if a.right else ""
            steps = ["%spress %.0f %.0f" % (pre, a.x1, a.y1)]
            for i in range(1, 6): steps += ["wait 60", "move %.0f %.0f" % (a.x1 + (a.x2 - a.x1) * i / 5, a.y1 + (a.y2 - a.y1) * i / 5)]
            s.send(with_mods(a, steps + ["wait 120", "%srelease %.0f %.0f" % (pre, a.x2, a.y2), "wait 150"]))
        elif v == "wheel": s.send(["wheel %g" % a.n])
        elif v == "key": s.send(with_mods(a, ["key " + a.name, "wait 100"]))
        elif v == "hold": s.send(with_mods(a, ["hold %s %d" % (a.name, a.ms), "wait %d" % (a.ms + 100)]))
        elif v == "text": s.send(["type " + a.words])
        elif v == "look": s.send(["look %d %d" % (a.x, a.y), "wait 300"])
        elif v == "hits":
            for h in s.hits():
                line = "%-7s %-40s %5.0f %5.0f %5.0f %5.0f  %s" % ((h["where"], h["name"]) + tuple(h["box"]) + (h["text"],))
                if not a.grep or a.grep.lower() in line.lower(): print(line)
        elif v == "wait":
            if not a.what and not a.log: raise Fail("wait for what?")
            s.wait(a.what, a.timeout, a.log); print("ok")
        elif v == "py":
            code = open(a.file).read() if a.file else a.code
            if not code: raise Fail("py needs code or --file")
            r = s.py(code, a.timeout); print(r)
            if "ERROR Traceback" in r: return 1
        elif v == "log": print(s.tail(a.n, a.grep))
        return 0
    except Fail as e:
        print("FAILED: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
