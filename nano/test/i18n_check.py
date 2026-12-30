#!/usr/bin/env python3
"""Consistency check for Nano's translation files (ps3xmb/i18n/*.json).

Fails on:
  * a file that is not valid JSON, or not one object of strings;
  * a duplicate key in a file (NanoI18n keeps the first, so a later fix would be ignored);
  * a missing key: one some language translates and another lacks or leaves empty, and, when the
    Nano sources are reachable, a trDyn()/tfmt()/EN_ONLY() literal, a string a uiStrings() list
    names (the button map's), a BIOS catalogue row's qualifier or note, or a settings row's name or
    description, that a language does not translate;
  * a placeholder mismatch: a translation whose printf conversions differ from its key's in
    number, order or type (NanoI18n's formatSafe drops those at load, so the text stays English);
    where every conversion is numbered (%1$s, %2$s) the order may differ;
  * an fnText() key (text naming the function button) without exactly one string argument: one %s,
    or %1$s each time; a comboName() key (naming the hotkey combo) likewise; a comboText() key
    (naming both) without %1$s and %2$s, each at least once and nothing else; and any of those
    keys naming "Start + Select" itself (the combo is a setting: its name is filled in);
  * "Anbernic" in a translation file, or in a string literal of the Nano sources other than a log
    line or the device table: the device's button is named by devkeys::functionPrompt().

The files are found next to this test as Soong installs its data (<dir>/ps3xmb/i18n), else in the
source tree above it, else in $NANO_I18N_DIR. The sources are read from the source tree, or from
$ANDROID_BUILD_TOP/frameworks/base/cmds/gammaos-nano.

usage: i18n_check.py [nano_dir] [--verbose]
"""
import collections
import json
import os
import re
import sys
import unittest

EXCL = ('DevCreds', 'screenscraper_dev', '.local.')
NANO_REL = os.path.join('frameworks', 'base', 'cmds', 'gammaos-nano')


def conversions(s, space_flag):
    """The printf conversions of s in order, as NanoI18n.cpp conversions() finds them."""
    out = []
    i, n = 0, len(s)
    while i < n:
        if s[i] != '%':
            i += 1
            continue
        if i + 1 < n and s[i + 1] == '%':
            i += 2
            continue
        j = i + 1
        while j < n and s[j].isdigit():
            j += 1
        if j < n and s[j] == '$':
            j += 1
        else:
            j = i + 1
        while j < n and (s[j] in "-+#0'" or (space_flag and s[j] == ' ')):
            j += 1
        if j < n and s[j] == '*':
            j += 1
        else:
            while j < n and s[j].isdigit():
                j += 1
        if j < n and s[j] == '.':
            j += 1
            if j < n and s[j] == '*':
                j += 1
            else:
                while j < n and s[j].isdigit():
                    j += 1
        while j < n and s[j] in 'hlLqjzt':
            j += 1
        if j >= n or s[j] not in 'diouxXeEfFgGaAcspn':
            i += 1
            continue
        out.append(s[i:j + 1])
        i = j + 1
    return out


def numbered(conv):
    """Every conversion is a numbered one (%1$s): a translation may then give them in another order."""
    return bool(conv) and all(re.match(r'^%[0-9]+\$', c) for c in conv)


def format_safe(key, val):
    k, v = conversions(key, False), conversions(val, False)
    if numbered(k) and numbered(v):
        k, v = sorted(k), sorted(v)
    if k != v:
        return False
    if not k:
        return True
    ks, vs = conversions(key, True), conversions(val, True)
    if numbered(ks) and numbered(vs):
        ks, vs = sorted(ks), sorted(vs)
    return ks == vs


# ---- source literals --------------------------------------------------------------------------

ESC = {'n': 10, 't': 9, 'r': 13, '0': 0, '\\': 92, '"': 34, "'": 39, 'a': 7, 'b': 8, 'f': 12,
       'v': 11, '?': 63}
LIT = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
CHR = re.compile(r"'(?:[^'\\\n]|\\.)*'")


def decode_c_literal(body):
    b = bytearray()
    i = 0
    while i < len(body):
        c = body[i]
        if c != '\\':
            b += c.encode('utf-8')
            i += 1
            continue
        e = body[i + 1]
        if e == 'x':
            j = i + 2
            while j < len(body) and body[j] in '0123456789abcdefABCDEF':
                j += 1
            b.append(int(body[i + 2:j], 16) & 0xFF)
            i = j
        elif e in '01234567':
            j = i + 1
            while j < len(body) and j < i + 4 and body[j] in '01234567':
                j += 1
            b.append(int(body[i + 1:j], 8) & 0xFF)
            i = j
        elif e == 'u':
            b += chr(int(body[i + 2:i + 6], 16)).encode('utf-8')
            i += 6
        else:
            b.append(ESC.get(e, ord(e)))
            i += 2
    return bytes(b)


CALL_OPEN = re.compile(r'[A-Za-z_][\w:.>-]*\s*\(\s*$')
COMPARED = re.compile(r'[=!]=\s*$')


def without_other_strings(expr):
    """expr without what is not text to translate: a literal compared with something (== "panel") and
    the arguments of a nested call (refusalMessage("busy")); a ternary's two texts stay."""
    out, i, n = [], 0, len(expr)
    while i < n:
        c = expr[i]
        if c == '"':
            m = LIT.match(expr, i)
            end = m.end() if m else i + 1
            if COMPARED.search(''.join(out)):
                out.append(' ')
            else:
                out.append(expr[i:end])
            i = end
        elif c == '(' and CALL_OPEN.search(''.join(out) + '('):
            depth = 0
            while i < n:   # skip the whole call, strings and all
                if expr[i] == '"':
                    m = LIT.match(expr, i)
                    i = m.end() if m else i + 1
                    continue
                depth += expr[i] == '('
                depth -= expr[i] == ')'
                i += 1
                if depth == 0:
                    break
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def literal_groups(expr):
    """Maximal runs of adjacent string literals in expr (both arms of a ternary are separate)."""
    groups, cur, pos = [], None, 0
    for m in LIT.finditer(expr):
        between = expr[pos:m.start()]
        if cur is not None and between.strip() == '':
            cur += decode_c_literal(m.group(1))
        else:
            if cur is not None:
                groups.append(cur)
            cur = decode_c_literal(m.group(1))
        pos = m.end()
    if cur is not None:
        groups.append(cur)
    return [g.decode('utf-8', 'replace') for g in groups]


def strip_comments(src):
    out, i, n = [], 0, len(src)
    while i < n:
        if src.startswith('//', i):
            j = src.find('\n', i)
            i = n if j < 0 else j
        elif src.startswith('/*', i):
            j = src.find('*/', i + 2)
            e = n if j < 0 else j + 2
            out.append('\n' * src.count('\n', i, e))
            i = e
        elif src[i] in '"\'':
            m = (LIT if src[i] == '"' else CHR).match(src, i)
            if m:
                out.append(m.group(0))
                i = m.end()
            else:
                out.append(src[i])
                i += 1
        else:
            out.append(src[i])
            i += 1
    return ''.join(out)


def first_arg(src, open_idx):
    """src[open_idx] == '('; the first top-level argument."""
    depth, i = 0, open_idx
    while i < len(src):
        c = src[i]
        if c in '"\'':
            m = (LIT if c == '"' else CHR).match(src, i)
            i = m.end() if m else i + 1
            continue
        if c in '([{':
            depth += 1
        elif c in ')]}':
            depth -= 1
            if depth == 0:
                return src[open_idx + 1:i]
        elif c == ',' and depth == 1:
            return src[open_idx + 1:i]
        i += 1
    return src[open_idx + 1:]


def source_keys(nano):
    """English keys the sources translate: key -> 'file:line' of one use."""
    keys = {}
    for f in source_files(nano):
        src = stripped_source(nano, f)
        pattern = (r'\b(trDyn|tfmt|fnText|comboText|comboName|EN_ONLY)\s*\(' if f == 'NanoMenuStrings.cpp'
                   else r'\b(trDyn|tfmt|fnText|comboText|comboName)\s*\(')
        for m in re.finditer(pattern, src):
            for g in literal_groups(without_other_strings(first_arg(src, m.end() - 1))):
                if g.strip():
                    keys.setdefault(g, '%s:%d' % (f, src.count('\n', 0, m.start()) + 1))
        # A module that leaves its text in English for the caller to translate lists every string in
        # a uiStrings() function (NanoButtonMap.cpp): those are keys too.
        for m in re.finditer(r'\buiStrings\(\)\s*\{', src):
            end = src.find('return', m.end())
            for lm in LIT.finditer(src, m.end(), end if end >= 0 else len(src)):
                g = decode_c_literal(lm.group(1)).decode('utf-8', 'replace')
                if g.strip():
                    keys.setdefault(g, '%s:%d' % (f, src.count('\n', 0, lm.start()) + 1))
        # The BIOS catalogue's rows show their qualifier and note through trDyn.
        if f == BIOS_CATALOG:
            for rm in BIOS_ROW.finditer(src):
                for body in rm.group('qual', 'note'):
                    g = decode_c_literal(body).decode('utf-8', 'replace')
                    if g.strip():
                        keys.setdefault(g, '%s:%d' % (f, src.count('\n', 0, rm.start()) + 1))
    return keys


# {"id", SEC_..., listed, "system", "emulators", "qualifier", "note"}
BIOS_CATALOG = 'NanoBiosCatalog.cpp'
_LIT = r'"(?:[^"\\\n]|\\.)*"'
BIOS_ROW = re.compile(r'\{"[a-z0-9_]+",\s*SEC_[A-Z_]+,\s*(?:true|false),\s*%s,\s*%s,\s*'
                      r'"(?P<qual>(?:[^"\\\n]|\\.)*)",\s*'
                      r'"(?P<note>(?:[^"\\\n]|\\.)*)"\}' % (_LIT, _LIT))


_STRIPPED = {}


def stripped_source(nano, f):
    """The text of Nano's file f without comments (read once: every check scans every file)."""
    key = (os.path.abspath(nano), f)
    if key not in _STRIPPED:
        with open(os.path.join(nano, f), encoding='utf-8', errors='replace') as fh:
            _STRIPPED[key] = strip_comments(fh.read())
    return _STRIPPED[key]


# Folders whose code shows a player nothing: the tests and the host stand-in, tools, libraries of others,
# and the shader compiler. platform/ and the rest are read: a text may be made there and shown by the menu.
SKIP_DIRS = ('test', 'tests', 'tools', 'host', 'compat', 'shaderc', 'liba52', 'nanosvg', 'build', 'cmake', 'docs',
             'ps3xmb')


def source_files(nano):
    """Nano's source files, those of its subfolders too, as paths from nano with forward slashes."""
    found = []
    for folder, dirs, files in os.walk(nano):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        rel = os.path.relpath(folder, nano).replace(os.sep, '/')
        found += [f if rel == '.' else rel + '/' + f for f in files
                  if f.endswith(('.cpp', '.h', '.inc')) and not any(x in f for x in EXCL)]
    return sorted(found)


# The settings tree's rows: a name or description with a %s is shown through fnText.
DATA_TREE = 'NanoMenuPS3Data.h'


def fn_text_keys(nano, call='fnText'):
    """fnText() keys (or another such call's): key -> 'file:line' of one use."""
    keys = {}
    for f in source_files(nano):
        src = stripped_source(nano, f)
        for m in re.finditer(r'\b%s\s*\(' % call, src):
            for g in literal_groups(first_arg(src, m.end() - 1)):
                keys.setdefault(g, '%s:%d' % (f, src.count('\n', 0, m.start()) + 1))
        if f == DATA_TREE and call == 'fnText':
            for lm in LIT.finditer(src):
                text = decode_c_literal(lm.group(1)).decode('utf-8', 'replace')
                if '%s' in text:
                    keys.setdefault(text, '%s:%d' % (f, src.count('\n', 0, lm.start()) + 1))
    return keys


BRAND = 'Anbernic'
LOG_CALL = re.compile(r'\b(ALOG[VDIWE]|SLOG[VDIWE]|LOG_ALWAYS_FATAL(?:_IF)?|LOG_FATAL_IF|__android_log_print)\s*\(')
# (file, literal) pairs that may name the brand: the RG Cube's built-in keys (the device table's
# stand-in) and a saved hide id from before the row was renamed.
BRAND_ALLOWED = {
    ('NanoDeviceKeys.cpp', 'Anbernic'),
    ('NanoMenuRowRules.h', '/Anbernic Button Opens Quick Menu'),
}


# The two settings lists' rows, translated as they are drawn from a variable, so source_keys does not see
# them: DATA_TREE's names and descriptions, and the labels of the old list's builder. Left out: a sample
# row and a product name.
OLD_TREE = 'NanoMenuSettingsTree.cpp'
DATA_ROW = re.compile(r'^\s*\{"((?:[^"\\\n]|\\.)*)",\d+,(?:"((?:[^"\\\n]|\\.)*)"|nullptr),', re.M)
OLD_ROW = re.compile(r'\bb\.(?:beginCategory|toggle|text|list|action|screen|info)\(\s*(?:"[^"]*"|\w+),\s*'
                     r'"((?:[^"\\\n]|\\.)*)"')
SETTINGS_NOT_KEYS = ('*User', 'LiveDisplay')


def settings_texts(nano):
    """The settings rows' texts: text -> 'file:line'."""
    found = {}
    for f, rows in ((DATA_TREE, DATA_ROW), (OLD_TREE, OLD_ROW)):
        src = stripped_source(nano, f)
        for m in rows.finditer(src):
            for body in m.groups():
                text = decode_c_literal(body or '').decode('utf-8', 'replace')
                if text.strip() and text not in SETTINGS_NOT_KEYS:
                    found.setdefault(text, '%s:%d' % (f, src.count('\n', 0, m.start()) + 1))
    return found


def brand_literals(nano):
    """String literals naming the brand outside log calls and BRAND_ALLOWED: 'file:line: literal'."""
    out = []
    for f in source_files(nano):
        src = stripped_source(nano, f)
        logs = []
        for m in LOG_CALL.finditer(src):
            depth, i = 0, m.end() - 1   # the whole call: the brand may be in any argument
            while i < len(src):
                c = src[i]
                if c in '"\'':
                    lm = (LIT if c == '"' else CHR).match(src, i)
                    i = lm.end() if lm else i + 1
                    continue
                depth += c == '('
                depth -= c == ')'
                i += 1
                if depth == 0:
                    break
            logs.append((m.start(), i))
        for lm in LIT.finditer(src):
            text = decode_c_literal(lm.group(1)).decode('utf-8', 'replace')
            if BRAND not in text or (f, text) in BRAND_ALLOWED:
                continue
            if any(a <= lm.start() < b for a, b in logs):
                continue
            out.append('%s:%d: %r' % (f, src.count('\n', 0, lm.start()) + 1, text))
    return out


# ---- the microSD card's texts -----------------------------------------------------------------

# A text the user reads about the card: a sentence or a label that names the card or internal
# storage. It may reach the screen without a trDyn() round the literal (a dialog's body, a settings
# row's description, a text chosen into a variable and translated where it is drawn), so every
# literal of this kind is held to a translation, not only the ones a call names.
CARD_WORDS = re.compile(r'micro ?SD|\bSD card|internal storage|\bcard\b', re.I)
# Files whose card words are not shown text: a graphics card's (log text), and the BIOS catalogue, whose
# folder paths (slotWhere) and the "Game Express CD Card" slot name are not shown on screen (its qualifier
# and note are, and are checked as catalogue rows). /proc paths and lower-case log text elsewhere (the sound driver's
# card%d, the shaders' logs) are already left out by card_literals.
CARD_NOT_SHOWN = ('NanoBiosCatalog.cpp', 'platform/linux/display/SecondScreen.cpp')


def call_spans(src, call_re):
    """(start, end) of every call matching call_re in src (its whole argument list, strings aside)."""
    spans = []
    for m in call_re.finditer(src):
        depth, i = 0, m.end() - 1
        while i < len(src):
            c = src[i]
            if c in '"\'':
                lm = (LIT if c == '"' else CHR).match(src, i)
                i = lm.end() if lm else i + 1
                continue
            depth += c == '('
            depth -= c == ')'
            i += 1
            if depth == 0:
                break
        spans.append((m.start(), i))
    return spans


def texts_of(src):
    """(where it starts, text) of every string literal of src, adjacent ones joined as the compiler does."""
    pos, cur, start = 0, None, 0
    groups = []
    for lm in LIT.finditer(src):
        if cur is not None and src[pos:lm.start()].strip() == '':
            cur += decode_c_literal(lm.group(1))
        else:
            if cur is not None:
                groups.append((start, cur))
            cur, start = decode_c_literal(lm.group(1)), lm.start()
        pos = lm.end()
    if cur is not None:
        groups.append((start, cur))
    return [(at, raw.decode('utf-8', 'replace')) for at, raw in groups]


def card_literals(nano):
    """Texts about the card or internal storage the sources hold outside log lines (adjacent literals
    joined, as the compiler does): text -> 'file:line'. Three words at least, not a path, a command or
    a shader line, and not starting in lower case or as a path (a log or an identifier's text)."""
    found = {}
    for f in source_files(nano):
        if f in CARD_NOT_SHOWN:
            continue
        src = stripped_source(nano, f)
        logs = call_spans(src, LOG_CALL)
        for at, text in texts_of(src):
            if (not CARD_WORDS.search(text) or len(text.split()) < 3 or text[:1].islower() or text[:1] in '/.~'
                    or any(x in text for x in (';', '{', '/proc', '/sys', '/data')) or any(a <= at < b for a, b in logs)):
                continue
            found.setdefault(text, '%s:%d' % (f, src.count('\n', 0, at) + 1))
    return found


# ---- sentences --------------------------------------------------------------------------------

# A sentence may be made far from the screen (a function that says why a share failed, a file of
# platform/) and be translated where it is drawn, so no call names it here. So every text that reads as
# one is held to a translation: it starts with a capital and has three words with a sentence's end, or
# five words. A sentence put together from pieces is found as well, as its first piece has no key.
SENTENCE_END = re.compile(r'[a-z)][.!?](?:\s|$)')
# Not for the player: log lines (each file's own log macros too), and what the compiler says.
NOT_SHOWN_CALL = re.compile(r'\b(?:[A-Z_]*LOG[A-Z_]*|NOC_[A-Z]|NBC_[A-Z]|[tk]log|log|f?printf|(?:_S|s)tatic_assert)\s*\(')
# (file, start of the text; '' is the whole file): what no player reads, or what is no sentence of Nano's.
SENTENCES_NOT_SHOWN = (
    ('stb_image.h', ''),                               # another project's
    ('NanoMenuStrings.cpp', ''),                       # has its own languages beside the English
    ('NanoEsdeEmulators.inc', ''),                     # ES-DE's names of emulators
    ('platform/linux/Capabilities.cpp', ''),           # notes on each feature
    ('platform/linux/MonitorModes.cpp', 'Error: '),    # a command's answers
    ('NanoMonitorHolder.cpp', 'Error: '),
    ('platform/linux/actions/Network.cpp', 'Mozilla/5.0'),
    ('platform/linux/PackInsFiles.cpp', 'Beneath a Steel Sky ('),     # ScummVM's own name for the game
    ('platform/linux/Updater.cpp', 'Online updates are off.'),        # not reached while they are off
    ('platform/linux/display/SecondScreen.cpp', 'GETRESOURCES'),
    ('NanoMenuDrm.cpp', 'Nano shows on the output alone'),
    ('NanoBiosCatalog.cpp', "Azahar's folder"),                       # slotWhere: for the documents
    ('NanoBiosCatalog.cpp', "Joey64's data folder"),
    ('NanoBiosCatalog.cpp', "ScummVM's extra path"),
    ('NanoBiosCatalog.cpp', "YabaSanshiro 2's BIOS folder"),
    ('NanoButtonMapReaders.cpp', 'M64Plus FZ > '),                    # the way through that app's own screens
    ('NanoScraper.cpp', 'ScreenScraper developer credentials not set'),   # the menu has its own text for these
    ('NanoScraper.cpp', 'TheGamesDB API key not set'),
    ('NanoOtaCheck.cpp', 'The update server '),                       # otaErrorShown reads the number back
    ('NanoMenuOta.cpp', 'The update server returned an error (HTTP %d).'),
    ('NanoMenuShares.cpp', 'This system cannot connect to '),         # an image with shares has all four types
    ('NanoFileJob.cpp', 'Thimsy OS is moving files here.'),           # in a file, for a computer
    # Notes for the log.
    ('platform/linux/lazy/LazyLib.cpp', ''),            # what does not work without a library
    ('NanoArcadeRemap.cpp', ''),
    ('NanoDolphinWii.cpp', 'Wii Remote 1 had '),
    ('NanoDsLayout.cpp', "Azahar's Cycle Layout"),
    ('NanoDsLayout.cpp', 'SeedlessDS in Dual Screen: '),
    ('NanoM64Library.cpp', 'M64Plus FZ stops reading '),
    ('NanoMenuRomSeed.cpp', "Nano's record cannot be read"),
    ('NanoRaConfig.cpp', "RetroArch's per-game remap"),
    ('NanoRomSeed.cpp', 'ISOPaths is not a count'),
    ('NanoTriggerPins.cpp', 'DS L/R keep '),
)


def sentence_literals(nano):
    """The sentences the sources hold: text -> 'file:line'."""
    found = {}
    for f in source_files(nano):
        src = stripped_source(nano, f)
        spans = None
        for at, text in texts_of(src):
            words = len(text.split())
            if (not text[:1].isupper() or words < 3 or (words < 5 and not SENTENCE_END.search(text))
                    or not re.search(r'[a-z]{2} [a-z]', text)
                    or any(x in text for x in ('/data', '/proc', '/sys', '$('))
                    or any(f == g and text.startswith(start) for g, start in SENTENCES_NOT_SHOWN)):
                continue
            if spans is None:
                spans = call_spans(src, NOT_SHOWN_CALL)
            if any(a <= at < b for a, b in spans):
                continue
            found.setdefault(text, '%s:%d' % (f, src.count('\n', 0, at) + 1))
    return found


# ---- locating the files -----------------------------------------------------------------------

def candidate_dirs():
    here = [os.path.dirname(os.path.abspath(p)) for p in (sys.argv[0], __file__) if p]
    dirs = []
    for d in here:
        dirs += [d, os.path.dirname(d)]
    if os.environ.get('ANDROID_BUILD_TOP'):
        dirs.append(os.path.join(os.environ['ANDROID_BUILD_TOP'], NANO_REL))
    dirs.append(os.getcwd())
    return dirs


def find_i18n_dir(nano_arg):
    if os.environ.get('NANO_I18N_DIR'):
        return os.environ['NANO_I18N_DIR']
    for d in ([nano_arg] if nano_arg else []) + candidate_dirs():
        p = os.path.join(d, 'ps3xmb', 'i18n')
        if os.path.isdir(p):
            return p
    return None


def find_source_dir(nano_arg):
    for d in ([nano_arg] if nano_arg else []) + candidate_dirs():
        if os.path.isfile(os.path.join(d, 'NanoI18n.cpp')):
            return d
    return None


# ---- the checks -------------------------------------------------------------------------------

NANO_ARG = None
VERBOSE = False


class I18nTables:
    def __init__(self, i18n_dir):
        self.dir = i18n_dir
        self.langs = sorted(x[:-5] for x in os.listdir(i18n_dir) if x.endswith('.json'))
        self.tables, self.dups, self.parse_errors = {}, {}, {}
        for lang in self.langs:
            dups = []

            def hook(pairs, dups=dups):
                seen = set()
                for k, _ in pairs:
                    if k in seen:
                        dups.append(k)
                    seen.add(k)
                return dict(pairs)

            with open(os.path.join(i18n_dir, lang + '.json'), 'rb') as fh:
                raw = fh.read()
            try:
                t = json.loads(raw.decode('utf-8'), object_pairs_hook=hook)
                if not isinstance(t, dict):
                    raise ValueError('top level is not an object')
            except Exception as e:  # pylint: disable=broad-except
                self.parse_errors[lang] = str(e)
                t = {}
            self.tables[lang] = t
            if dups:
                self.dups[lang] = dups


def report(problems, title):
    if not problems:
        return ''
    shown = problems if VERBOSE else problems[:40]
    more = '' if len(shown) == len(problems) else '\n  ... and %d more' % (len(problems) - len(shown))
    return '%s (%d):\n  %s%s' % (title, len(problems), '\n  '.join(shown), more)


class I18nCheck(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        d = find_i18n_dir(NANO_ARG)
        if not d:
            raise unittest.SkipTest('ps3xmb/i18n not found')
        cls.t = I18nTables(d)

    def test_files_present(self):
        self.assertEqual(len(self.t.langs), 21, 'languages: %s' % ' '.join(self.t.langs))

    def test_parse(self):
        probs = ['%s: %s' % kv for kv in sorted(self.t.parse_errors.items())]
        for lang, t in sorted(self.t.tables.items()):
            probs += ['%s: %r is not a string' % (lang, k) for k, v in t.items() if not isinstance(v, str)]
        self.assertFalse(probs, report(probs, 'unreadable files or non-string values'))

    def test_no_duplicate_keys(self):
        probs = ['%s: %r' % (lang, k) for lang, ks in sorted(self.t.dups.items()) for k in ks]
        self.assertFalse(probs, report(probs, 'duplicate keys'))

    def test_no_missing_keys_across_languages(self):
        union = set()
        for t in self.t.tables.values():
            union.update(k for k, v in t.items() if isinstance(v, str) and v)
        probs = []
        for lang in self.t.langs:
            t = self.t.tables[lang]
            probs += ['%s lacks %r' % (lang, k) for k in sorted(union)
                      if not (isinstance(t.get(k), str) and t.get(k))]
        self.assertFalse(probs, report(probs, 'keys translated in one language but not another'))

    def test_source_keys_translated(self):
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        keys = source_keys(nano)
        probs = []
        for k, where in sorted(keys.items()):
            missing = [lang for lang in self.t.langs
                       if not (isinstance(self.t.tables[lang].get(k), str) and self.t.tables[lang].get(k))]
            if missing:
                langs = 'every language' if len(missing) == len(self.t.langs) else ','.join(missing)
                probs.append('%r (%s) missing in %s' % (k, where, langs))
        self.assertFalse(probs, report(probs, 'source strings with no translation'))

    def test_settings_texts_translated(self):
        """Every settings row's name and description has a translation in every language."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = []
        for k, where in sorted(settings_texts(nano).items()):
            missing = [lang for lang in self.t.langs
                       if not (isinstance(self.t.tables[lang].get(k), str) and self.t.tables[lang].get(k))]
            if missing:
                langs = 'every language' if len(missing) == len(self.t.langs) else ','.join(missing)
                probs.append('%r (%s) missing in %s' % (k, where, langs))
        self.assertFalse(probs, report(probs, 'settings texts with no translation'))

    def test_card_texts_translated(self):
        """Every text the sources hold about the microSD card or internal storage has a translation in
        every language, whatever call (or none) carries it to the screen: the card's notices must not
        show in English."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = []
        for k, where in sorted(card_literals(nano).items()):
            missing = [lang for lang in self.t.langs
                       if not (isinstance(self.t.tables[lang].get(k), str) and self.t.tables[lang].get(k))]
            if missing:
                langs = 'every language' if len(missing) == len(self.t.langs) else ','.join(missing)
                probs.append('%r (%s) missing in %s' % (k, where, langs))
        self.assertFalse(probs, report(probs, 'card texts with no translation'))

    def test_sentences_translated(self):
        """Every sentence the sources hold, those of platform/ too, has a translation in every language."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = []
        for k, where in sorted(sentence_literals(nano).items()):
            missing = [lang for lang in self.t.langs
                       if not (isinstance(self.t.tables[lang].get(k), str) and self.t.tables[lang].get(k))]
            if missing:
                langs = 'every language' if len(missing) == len(self.t.langs) else ','.join(missing)
                probs.append('%r (%s) missing in %s' % (k, where, langs))
        self.assertFalse(probs, report(probs, 'sentences with no translation (translate them, or name them in '
                                              'SENTENCES_NOT_SHOWN if no player reads them)'))

    def test_card_texts_are_whole_sentences(self):
        """A card text is one key, never English pieces put together at run time: a trDyn() argument
        is a literal (or a choice between literals), not a sum of strings with words in them."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = []
        for f in source_files(nano):
            if f in CARD_NOT_SHOWN:
                continue
            src = stripped_source(nano, f)
            for m in re.finditer(r'\btrDyn\s*\(', src):
                arg = first_arg(src, m.end() - 1)
                if re.search(r'"\s*\+|\+\s*"', arg) and CARD_WORDS.search(arg):
                    probs.append('%s:%d: %s' % (f, src.count('\n', 0, m.start()) + 1, ' '.join(arg.split())[:100]))
        self.assertFalse(probs, report(probs, 'card texts translated in pieces'))

    def test_function_name_placeholders(self):
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = []
        for k, where in sorted(fn_text_keys(nano).items()):
            conv = conversions(k, True)
            if not (conv == ['%s'] or (conv and all(c == '%1$s' for c in conv))):
                probs.append('%r (%s): %s' % (k, where, conv))
        self.assertFalse(probs, report(probs, 'fnText keys without one %s (or %1$s throughout)'))

    def test_hold_texts_name_the_seconds_once(self):
        """fnText(key, holdMs) names the function button's hold: the digit 3, once, in English and in every
        translation, since devkeys::withHoldSeconds puts this device's seconds in its place."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        keys, probs = set(), []
        for f in source_files(nano):
            src = stripped_source(nano, f)
            for m in re.finditer(r'\bfnText\s*\(\s*(?=")', src):
                arg = first_arg(src, src.index('(', m.start()))
                rest = src[src.index('(', m.start()) + 1 + len(arg):]
                if rest.startswith(','):
                    keys.update(literal_groups(arg))
        self.assertTrue(keys, 'no fnText(key, holdMs) found')
        for k in sorted(keys):
            for lang, text in [('en', k)] + [(lang, self.t.tables[lang].get(k) or '3') for lang in self.t.langs]:
                if text.count('3') != 1:
                    probs.append('%s: %r' % (lang, text))
        self.assertFalse(probs, report(probs, 'texts that do not name the 3 s hold once, with the digit'))

    def test_combo_placeholders(self):
        """comboName names the hotkey combo (one %s, or %1$s throughout); comboText the function button
        as %1$s and the combo as %2$s, both numbered, each at least once."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = []
        for k, where in sorted(fn_text_keys(nano, 'comboName').items()):
            conv = conversions(k, True)
            if not (conv == ['%s'] or (conv and all(c == '%1$s' for c in conv))):
                probs.append('comboName %r (%s): %s' % (k, where, conv))
        for k, where in sorted(fn_text_keys(nano, 'comboText').items()):
            conv = conversions(k, True)
            if set(conv) != {'%1$s', '%2$s'}:
                probs.append('comboText %r (%s): %s' % (k, where, conv))
        self.assertFalse(probs, report(probs, 'combo keys with the wrong placeholders'))

    def test_no_literal_combo_in_named_keys(self):
        """The hotkey combo is a setting: text that names buttons (fnText, comboText, comboName) has
        the combo's name filled in, never "Start + Select" itself."""
        nano = find_source_dir(NANO_ARG)
        if not nano:
            self.skipTest('Nano sources not reachable')
        probs = ['%s %r (%s)' % (call, k, where) for call in ('fnText', 'comboText', 'comboName')
                 for k, where in sorted(fn_text_keys(nano, call).items()) if 'Start + Select' in k]
        self.assertFalse(probs, report(probs, 'keys naming "Start + Select" (use comboText or comboName)'))

    def test_numbered_placeholders_may_change_order(self):
        self.assertTrue(format_safe('a %1$s b %2$s', 'x %2$s y %1$s'))
        self.assertTrue(format_safe('a %2$s b %1$s c %1$s', '%1$s %1$s %2$s'))
        self.assertFalse(format_safe('a %1$s b %2$s', 'x %2$s'))
        self.assertFalse(format_safe('a %1$s b %2$s', 'x %s y %s'))
        self.assertFalse(format_safe('a %s b %d', 'x %d y %s'))

    def test_no_brand_name_in_ui_text(self):
        probs = ['[%s] %r' % (lang, k) for lang in self.t.langs for k, v in self.t.tables[lang].items()
                 if BRAND in k or (isinstance(v, str) and BRAND in v)]
        nano = find_source_dir(NANO_ARG)
        if nano:
            probs += brand_literals(nano)
        self.assertFalse(probs, report(probs, '"%s" in UI text (use devkeys::functionPrompt())' % BRAND))

    def test_placeholders_match(self):
        probs = []
        for lang in self.t.langs:
            for k, v in self.t.tables[lang].items():
                if isinstance(v, str) and v and not format_safe(k, v):
                    probs.append('[%s] %r -> %r: key %s, translation %s'
                                 % (lang, k, v, conversions(k, True), conversions(v, True)))
        self.assertFalse(probs, report(probs, 'translations whose placeholders differ from the key'))


def main():
    global NANO_ARG, VERBOSE
    args = [a for a in sys.argv[1:] if not a.startswith('-')]
    VERBOSE = '--verbose' in sys.argv
    NANO_ARG = args[0] if args else None
    argv = [sys.argv[0]] + (['-v'] if VERBOSE else [])
    result = unittest.main(argv=argv, exit=False, verbosity=2).result
    sys.exit(0 if result.wasSuccessful() else 1)


if __name__ == '__main__':
    main()
