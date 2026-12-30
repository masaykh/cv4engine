# cv4_settings.py - the player's settings file, cv4_settings.json: the same file and
# the same rules as cv4_ipc/cv4_settings.h (read that for what they are). Keep the two
# in step. Python 2.4 has no json module, and the file is two levels of plain values.
import os

PRE = ("VIDEO_", "VOLUME_", "MOUSE_", "CLOCK_", "ALARM_", "MENU")

def machine_key(k):
    for p in PRE:
        if k.startswith(p): return True
    return len(k) > 1 and 'a' <= k[1] <= 'z'

# ---- reading -----------------------------------------------------------------
class _In:
    def __init__(self, s): self.s = s; self.i = 0
    def space(self):
        while self.i < len(self.s) and self.s[self.i] in ' \t\r\n': self.i += 1
    def take(self, c):
        self.space()
        if self.i < len(self.s) and self.s[self.i] == c: self.i += 1; return True
        return False
    def text(self):
        if not self.take('"'): raise ValueError("a name or text was expected at %d" % self.i)
        o = []; s = self.s
        while s[self.i] != '"':
            c = s[self.i]; self.i += 1
            if c != '\\': o.append(c); continue
            c = s[self.i]; self.i += 1
            if c == 'u': o.append(unichr(int(s[self.i:self.i + 4], 16)).encode('utf-8')); self.i += 4
            else: o.append({'n': '\n', 't': '\t', 'r': '\r', 'b': '\b', 'f': '\f'}.get(c, c))
        self.i += 1
        return ''.join(o)
    def value(self):
        self.space(); s = self.s
        if s[self.i] == '"': return self.text()
        if s[self.i] in '{[':                       # nothing nested belongs here: skipped
            depth = 0; inside = False
            while True:
                c = s[self.i]; self.i += 1
                if inside:
                    if c == '\\': self.i += 1
                    elif c == '"': inside = False
                elif c == '"': inside = True
                elif c in '{[': depth += 1
                elif c in '}]':
                    depth -= 1
                    if depth == 0: return None
        a = self.i
        while s[self.i] not in ',} \t\r\n': self.i += 1
        w = s[a:self.i]
        return {'true': '1', 'false': '0', 'null': '0'}.get(w, w)

def parse(text):
    """{section: {key: value as text}}; ValueError or IndexError for a bad file."""
    if text.startswith('\xef\xbb\xbf'): text = text[3:]
    p = _In(text); doc = {}
    if not p.take('{'): raise ValueError("no {")
    if p.take('}'): return doc
    while True:
        name = p.text()
        if not p.take(':'): raise ValueError("no : after %s" % name)
        if not p.take('{'): p.value()
        else:
            sec = doc.setdefault(name, {})
            if not p.take('}'):
                while True:
                    key = p.text()
                    if not p.take(':'): raise ValueError("no : after %s" % key)
                    v = p.value()
                    if v is not None: sec[key] = v
                    if not p.take(','): break
                if not p.take('}'): raise ValueError("no } after %s" % name)
        if not p.take(','): break
    if not p.take('}'): raise ValueError("no } at the end")
    return doc

def load(path):
    """The file, None when it is not there; raises for one that cannot be read."""
    try: f = open(path, 'rb')
    except IOError: return None
    text = f.read(); f.close()
    return parse(text)

# ---- writing -----------------------------------------------------------------
def _whole(v):
    d = v
    if d[:1] == '-': d = d[1:]
    return d.isdigit() and len(d) <= 9 and not (d[0] == '0' and len(d) > 1)

def _quoted(v):
    o = ['"']
    for c in v:
        if c in '"\\': o.append('\\' + c)
        elif c == '\n': o.append('\\n')
        elif c == '\t': o.append('\\t')
        elif c == '\r': o.append('\\r')
        elif ord(c) < 0x20: o.append('\\u%04x' % ord(c))
        else: o.append(c)
    return ''.join(o) + '"'

def text_of(doc):
    names = [n for n in doc.keys() if n != 'default']; names.sort()
    names = ['default'] + names
    o = ['{\n']
    for n in range(len(names)):
        sec = doc.get(names[n], {})
        o.append('    ' + _quoted(names[n]) + ': {')
        keys = sec.keys(); keys.sort()
        if keys:
            o.append('\n')
            for k in range(len(keys)):
                v = str(sec[keys[k]])
                if not _whole(v): v = _quoted(v)
                o.append('        ' + _quoted(keys[k]) + ': ' + v + (k + 1 < len(keys) and ',\n' or '\n'))
            o.append('    ')
        o.append(n + 1 < len(names) and '},\n' or '}\n')
    o.append('}\n')
    return ''.join(o)

def save(path, doc):
    part = path + '.part'
    f = open(part, 'wb'); f.write(text_of(doc)); f.close()
    for i in range(20):                             # the other program may hold it
        try:
            if os.path.exists(path): os.remove(path)
            os.rename(part, path); return
        except OSError: pass
    try: os.remove(part)
    except OSError: pass
    raise IOError("cannot replace %s" % path)

# ---- the rules ---------------------------------------------------------------
def merged(doc, mod):
    """What holds for a mod: "default" with the mod's own on top."""
    out = dict(doc.get('default', {}))
    if mod: out.update(doc.get(mod, {}))
    return out

def put(doc, mod, key, value):
    value = str(value)
    d = doc.setdefault('default', {})
    if not mod or mod == 'default': d[key] = value; return
    mine = doc.setdefault(mod, {})
    if machine_key(key):
        if mine.has_key(key): mine[key] = value
        else: d[key] = value
    elif d.get(key) == value:
        if mine.has_key(key): del mine[key]
    else: mine[key] = value
