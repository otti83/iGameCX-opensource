#!/usr/bin/env python3
"""Write config/wine-seed/com-classes.reg and wow64-links.reg from Wine's registration resources and wine.inf.in.

STAGE_WINE_DIR holds x86_64-windows and i386-windows with the built modules."""
import argparse, hashlib, pathlib, re, struct, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / 'config/wine-seed-src'
ARCHES = (('x86_64-windows', False), ('i386-windows', True))
SKIP_MODULES = {(False, 'wintrust.dll'), (True, 'wintrust.dll'), (True, 'windowscodecs.dll')}
SKIP_CLSIDS_NATIVE = {c.upper() for c in (
    '{529a9e6b-6587-4f23-ab9e-9c7d683e3c50}', '{33c53a50-f456-4884-b049-85fd643ecfed}',
    '{a4b544a1-438d-4b41-9325-869523e2d6c7}', '{ebb08c45-6c4a-4fdc-ae53-4eb8c4c7db8e}',
    '{3ce74de4-53d3-4d74-8b83-431b3828ba53}', '{00021401-0000-0000-c000-000000000046}')}
SKIP_PROGIDS = {'msxml2.domdocument', 'msxml.domdocument'}
SKIP_EXTENSIONS = {'.exe', '.sys'}
DEFAULTS_END = ';; above: only where the prefix has no value'
ROOT_KEYS = {'software': 'Software', 'system': 'System'}
INF_SECTIONS = ('[DirectX]', '[MCI]', '[Fonts]', '[VCRuntime.ntamd64]', '[VCRuntime.ntarm64]', '[VCRuntime.ntx86]')
NO_PROGRAM = ('hh.exe', 'infdefaultinstall.exe')
SHOWN_BY_APP = ('wordpad.exe',)


def die(message):
    sys.exit('make-com-seed: ' + message)



def registry_scripts(path):
    data = path.read_bytes()
    if data[:2] != b'MZ':
        return []
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    sections, opt_size = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    directory = opt + (112 if struct.unpack_from('<H', data, opt)[0] == 0x20b else 96)
    res_rva = struct.unpack_from('<I', data, directory + 2 * 8)[0]
    if not res_rva:
        return []
    table = [struct.unpack_from('<IIII', data, opt + opt_size + 40 * i + 8) for i in range(sections)]

    def offset(rva):
        for virtual_size, address, raw_size, raw in table:
            if address <= rva < address + max(virtual_size, raw_size):
                return raw + rva - address
        die('%s: RVA outside sections' % path)

    base = offset(res_rva)

    def entries(off):
        named, ids = struct.unpack_from('<HH', data, base + off + 12)
        for i in range(named + ids):
            yield struct.unpack_from('<II', data, base + off + 16 + 8 * i)

    def name_of(value):
        if not value & 0x80000000:
            return value
        at = base + (value & 0x7fffffff)
        length = struct.unpack_from('<H', data, at)[0]
        return data[at + 2:at + 2 + 2 * length].decode('utf-16-le')

    out = []
    for type_name, type_off in entries(0):
        if name_of(type_name) != 'WINE_REGISTRY':
            continue
        for _, name_off in entries(type_off & 0x7fffffff):
            for _, data_off in entries(name_off & 0x7fffffff):
                rva, size = struct.unpack_from('<II', data, base + data_off)
                start = offset(rva)
                out.append(data[start:start + size].decode('utf-8').rstrip('\0'))
    return out



def tokens(text):
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c.isspace():
            i += 1
        elif c in '{}=':
            yield c, False
            i += 1
        elif c == "'":
            i += 1
            word = ''
            while True:
                j = text.index("'", i)
                word += text[i:j]
                i = j + 1
                if i < n and text[i] == "'":
                    word += "'"
                    i += 1
                    continue
                break
            yield word, True
        else:
            j = i
            while j < n and not text[j].isspace():
                j += 1
            yield text[i:j], False
            i = j


skipped_roots = set()


def parse_script(text, module):
    """-> [(path list, value name or None, (type, data) or None)]"""
    for key, value in (('%MODULE%', 'C:\\windows\\system32\\' + module), ('%SystemRoot%', 'C:\\windows')):
        text = re.sub(re.escape(key), lambda _: value, text, flags=re.I)
    text = text.replace('%%', '%')
    stream = list(tokens(text))
    pos = 0
    out = []

    def take():
        nonlocal pos
        pos += 1
        return stream[pos - 1]

    def block(path):
        nonlocal pos
        while True:
            word, quoted = take()
            if word == '}' and not quoted:
                return
            kind = None
            if not quoted and word.lower() in ('noremove', 'forceremove', 'val', 'delete'):
                kind = word.lower()
                word, quoted = take()
            value = None
            if pos < len(stream) and stream[pos] == ('=', False):
                pos += 1
                type_code = take()[0].lower()
                data = take()[0]
                value = (type_code, data)
            if kind == 'delete':
                continue
            if kind == 'val':
                out.append((path, word, value))
                continue
            child = path + [p for p in word.split('\\') if p]
            out.append((child, None, None))
            if value:
                out.append((child, '', value))
            if pos < len(stream) and stream[pos] == ('{', False):
                pos += 1
                block(child)

    while pos < len(stream):
        root = take()[0].upper()
        if take()[0] != '{':
            die('%s: malformed registry script' % module)
        root = {'HKCR': ['Software', 'Classes'], 'HKEY_CLASSES_ROOT': ['Software', 'Classes'],
                'HKLM': [], 'HKEY_LOCAL_MACHINE': []}.get(root)
        outside = root is None     # HKCU / HKU (per user): not a machine-wide class registration, left out
        mark = len(out)
        block(root or [])
        if outside:
            del out[mark:]
            skipped_roots.add(module)
    return out



def quote(text, stop='"'):
    out = []
    for ch in text:
        code = ord(ch)
        if ch == '\\':
            out.append('\\\\')
        elif ch in stop:
            out.append('\\' + ch)
        elif code < 32 or code > 126:
            out.append('\\x%04x' % code)
        else:
            out.append(ch)
    return ''.join(out)


def format_value(value):
    type_code, data = value
    if type_code == 's':
        return '"%s"' % quote(data)
    if type_code == 'e':
        return 'str(2):"%s"' % quote(data)
    if type_code == 'd':
        number = int(data[2:], 16) if data.lower().startswith('&h') else int(data, 0)
        return 'dword:%08x' % (number & 0xffffffff)
    if type_code == 'b':
        return 'hex:' + ','.join('%02x' % b for b in bytes.fromhex(data))
    die('unsupported registry value type ' + type_code)


class Registry:
    """keys by lower-cased path; values by lower-cased name, kept as their text form"""

    def __init__(self):
        self.keys = {}
        self.conflicts = []

    def key(self, path):
        lower = tuple(p.lower() for p in path)
        if lower not in self.keys:
            if len(path) > 1:
                path = self.key(path[:-1])[0] + [path[-1]]
            else:
                path = [ROOT_KEYS.get(lower[0], path[0])]
            self.keys[lower] = (list(path), {})
        return self.keys[lower]

    def set(self, path, name, text, source=None):
        values = self.key(path)[1]
        old = values.get(name.lower())
        if old and old[1] != text and source:
            self.conflicts.append('%s [%s] %s -> %s' % (source, '\\'.join(path), old[1], text))
        values[name.lower()] = (name, text)


def read_reg(path):
    """A Wine registry text file -> {key path tuple: (path, {name.lower(): (name, value text)})}"""
    out = {}
    current = None
    pending = ''
    if not path.exists():
        return out
    for line in path.read_text(encoding='utf-8', errors='surrogateescape').split('\n'):
        if pending:
            line = pending + line.lstrip()
            pending = ''
        if line.endswith('\\') and line.startswith(('"', '@')):
            pending = line[:-1]
            continue
        if line.startswith('['):
            end = line.rindex(']')
            parts = [p.replace('\\[', '[').replace('\\]', ']') for p in line[1:end].split('\\\\')]
            current = out.setdefault(tuple(p.lower() for p in parts), (parts, {}))
        elif current and line.startswith('@='):
            current[1][''] = ('', line[2:])
        elif current and line.startswith('"'):
            match = re.match(r'"((?:\\.|[^"\\])*)"=(.*)$', line)
            if match:
                current[1][match.group(1).lower()] = (match.group(1), match.group(2))
    return out


def reg_text(keys):
    parents = {lower[:-1] for lower in keys}
    lines = []
    for lower in sorted(keys):
        path, values = keys[lower]
        if not values and lower in parents:
            continue
        lines.append('[%s] 0' % '\\\\'.join(quote(p, '[]') for p in path))
        lines.append('#time=0')
        for name_lower in sorted(values):
            name, text = values[name_lower]
            lines.append(('@=%s' % text) if not name else '"%s"=%s' % (name, text))
        lines.append('')
    return '\n'.join(lines)



def class_line(line):
    """a line of [Classes] (file types, web addresses) with its key under HKLM, None for a program that is not there"""
    command = '\\command,' in line
    if 'Windows Media Player' in line or command and (line.startswith('HKCR,wrifile') or any(program in line.lower() for program in NO_PROGRAM)):
        return None
    if command and any(program in line.lower() for program in SHOWN_BY_APP):
        if '\\open\\' not in line:
            return None
        line = line.split(',,2,')[0] + ',,2,"""%11%\\winebrowser.exe"" ""%1"""'
    return 'HKLM,Software\\Classes\\' + line[len('HKCR,'):]



def wine_inf(registry, defaults, modules=None):
    inf = (ROOT / 'vendor/wine/loader/wine.inf.in').read_text(encoding='utf-8')
    nt = 'Software\\Microsoft\\Windows NT\\CurrentVersion'
    strings = dict(re.findall(r'^(\w+)="([^"]*)"\s*$', inf.split('[Strings]')[1], re.M))
    dirs = {'%12%': 'C:\\windows\\system32\\drivers'}
    entries = []
    kept = set()                         # FLG_ADDREG_NOCLOBBER: a value that is there already stays
    section = None
    dirs.update({'%10%': 'C:\\windows', '%11%': 'C:\\windows\\system32', '%16422%': 'C:\\Program Files'})
    for line in inf.split('\n'):
        line = line.strip()
        if section == '[Classes]' and line.startswith('HKCR,'):
            line = class_line(line)
            if not line:
                continue
        if line.startswith('['):
            section = line
        elif (section in INF_SECTIONS or section == '[Classes]') and line.startswith('HKLM,'):
            fields = [f.strip() for f in re.findall(r'(?:"[^"]*"|[^,])*(?:,|$)', line)]
            fields = [f.rstrip(',').strip() for f in fields]
            while fields and not fields[-1]:
                fields.pop()
            fields = [f[1:-1].replace('""', '"') if len(f) > 1 and f[0] == f[-1] == '"' else f for f in fields]
            for i, f in enumerate(fields):
                for key, value in {**{'%' + k + '%': v for k, v in strings.items()}, **dirs}.items():
                    f = f.replace(key, value)
                fields[i] = f
            path = fields[1].split('\\')
            if len(fields) < 3:
                entries.append((path, None, None))
                continue
            name, flags = fields[2], int(fields[3] or '0', 0) if len(fields) > 3 else 0
            data = fields[4:]
            if flags & 0x2:
                kept.add((fields[1].lower(), name.lower()))
            if flags & 0x10000:          # number
                entries.append((path, name, 'dword:%08x' % int(data[0], 0)))
            elif flags & 0x1:            # REG_BINARY
                entries.append((path, name, 'hex:' + ','.join(data)))
            elif flags & 0x10:           # key only
                entries.append((path, None, None))
            else:
                entries.append((path, name, '"%s"' % quote(data[0] if data else '')))
        else:
            match = re.match(r'system\.ini,\s*(drivers32|mci),,"([^;=][^=]*)=([^"]*)"', line)
            if match:
                key = {'drivers32': 'Drivers32', 'mci': 'MCI'}[match.group(1)]
                entries.append(((nt + '\\' + key).split('\\'), match.group(2), '"%s"' % match.group(3)))
    show = '"%s"' % quote('"C:\\windows\\system32\\winebrowser.exe" "%1"')
    for path, values in registry.keys.values():
        if path[-1].lower() == 'command' and 'iexplore.exe' in values.get('', ('', ''))[1].lower():
            values[''] = ('', show)
    for key, value in (('.bmp', '"Paint.Picture"'), ('Paint.Picture\\shell\\open\\command', show)):
        entries.append((('Software\\Classes\\' + key).split('\\'), '', value))
        kept.add((('Software\\Classes\\' + key).lower(), ''))
    if modules is not None:
        entries = [e for e in entries if not (e[2] and re.search(r'\.(dll|acm|drv)"$', e[2])
                                              and e[0][-1] in ('Drivers32', 'MCI32', 'MCI') and e[2][1:-1].lower() not in modules)]
    entries.append(((nt + '\\Drivers32').split('\\'), 'wavemapper', '"msacm32.drv"'))
    entries.append(((nt + '\\Drivers32').split('\\'), 'midimapper', '"midimap.dll"'))
    for path, name, text in entries:
        for wow in (False, True):
            target = defaults if name is not None and ('\\'.join(path).lower(), name.lower()) in kept else registry
            if name is None:
                target.key(view_path(path, wow))
            else:
                target.set(view_path(path, wow), name, text)
    return len(entries)



def wine_mono(registry):
    """What the support package of Wine Mono (support/winemono-support.msi) writes, so that programs and launchers that look
    for the .NET Framework or XNA 4.0 before they start find what share the app ships (stage-runtime.sh, wine/mono).
    Its placeholder files under C:\\windows\\Microsoft.NET are not made."""
    ndp = 'Software\\Microsoft\\NET Framework Setup\\NDP\\'
    one = 'dword:00000001'
    def versions(wow):
        net2 = '2.2.50727.4927' if wow else '2.2.50727.5420'
        keys = [('v2.0.50727', {'Install': one, 'SP': 'dword:00000002', 'Version': net2}),
                ('v3.0', {'Install': one, 'SP': 'dword:00000002', 'Version': '3.0.30729.4926'}),
                ('v3.0\\Setup', {'InstallSuccess': one}),
                ('v3.5', {'Install': one, 'SP': one, 'Version': '3.5.30729.4926'})]
        for profile in ('v4\\Client', 'v4\\Full'):
            keys.append((profile, {'Install': one, 'Release': 'dword:%08x' % 533320, 'Version': '4.7.03190',
                                   'TargetVersion': '4.0.0', 'Servicing': 'dword:00000000'}))
        return keys
    for wow in (False, True):
        entries = [(ndp + key, values) for key, values in versions(wow)]
        root = 'C:\\windows\\Microsoft.NET\\Framework%s\\' % ('' if wow else '64')
        framework = 'Software\\Microsoft\\.NETFramework'
        entries += [(framework, {'InstallRoot': root}),
                    (framework + '\\policy\\v2.0', {'50727': '50727-50727'}),
                    (framework + '\\policy\\v4.0', {'30319': '30319-30319'}),
                    ('Software\\Microsoft\\XNA\\Framework\\v4.0', {'Installed': one})]
        for key, values in entries:
            for name, value in values.items():
                text = value if value.startswith('dword:') else '"%s"' % quote(value)
                registry.set(view_path(key.split('\\'), wow), name, text)



def shared_links():
    """(32-bit key, shared key) of wine.inf's [Wow64] links, without those of the class store (see the note at the top)"""
    inf = (ROOT / 'vendor/wine/loader/wine.inf.in').read_text(encoding='utf-8')
    section = inf[inf.index('\n[Wow64]\n'):]
    section = section[:section.index('\n[', 1)]
    links = re.findall(r'^HKLM,(.*?),"SymbolicLinkValue",0x60000,"\\Registry\\Machine\\(.*?)"$', section, re.M)
    links = [(a, b) for a, b in links if '\\classes' not in a.lower()]
    if len(links) < 40:
        die('the [Wow64] section of wine.inf.in is not as expected')
    return links


SHARED = {tuple(link.lower().split('\\')): target.split('\\') for link, target in shared_links()}


def view_path(path, wow):
    if wow and path and path[0].lower() == 'software':
        path = ['Software', 'Wow6432Node'] + path[1:]
        for count in range(3, len(path) + 1):
            shared = SHARED.get(tuple(p.lower() for p in path[:count]))
            if shared:
                return shared + path[count:]
    return path


def link_seed():
    """The links and, so that a value below one always has a place, their targets. All of it goes before the prefix's own keys:
    the server follows a link while it loads, so what an older prefix has in a 32-bit copy ends up in the shared key."""
    text = ('WINE REGISTRY Version 2\n'
            ';; Generated by scripts/make-com-seed.py from [Wow64] of wine.inf.in. Do not edit.\n'
            ';; All keys relative to \\Machine\n\n#arch=win64\n\n')
    for link, target in shared_links():
        value = ','.join('%02x' % b for b in ('\\Registry\\Machine\\' + target).encode('utf-16-le'))
        text += '[%s] 0\n#time=0\n\n[%s] 0\n#time=0\n#link\n"SymbolicLinkValue"=hex(6):%s\n\n' % (
            target.replace('\\', '\\\\'), link.replace('\\', '\\\\'), value)
    return text + DEFAULTS_END + '\n\n'


def classes_tail(path):
    """the part below HKCR for a path of either view, else None"""
    lower = [p.lower() for p in path]
    for prefix in (['software', 'classes'], ['software', 'wow6432node', 'classes']):
        if lower[:len(prefix)] == prefix:
            return path[len(prefix):]
    return None


def left_out(path, wow):
    tail = classes_tail(path)
    if not tail:
        return False
    if tail[0].lower() in SKIP_PROGIDS:
        return True
    return not wow and len(tail) > 1 and tail[0].lower() == 'clsid' and tail[1].upper() in SKIP_CLSIDS_NATIVE


def resources(wine, registry):
    counts = {}
    for directory, wow in ARCHES:
        folder = wine / directory
        if not folder.is_dir():
            die('missing %s' % folder)
        count = 0
        for module in sorted(folder.iterdir(), key=lambda p: p.name.lower()):
            name = module.name.lower()
            if module.suffix.lower() in SKIP_EXTENSIONS or (wow, name) in SKIP_MODULES or not module.is_file():
                continue
            scripts = registry_scripts(module)
            count += bool(scripts)
            for script in scripts:
                for path, value_name, value in parse_script(script, module.name):
                    path = view_path(path, wow)
                    if not path or left_out(path, wow):
                        continue
                    if value is None:
                        registry.key(path)
                    else:
                        registry.set(path, value_name, format_value(value), '%s/%s' % (directory, name))
        counts[directory] = count
    return counts


def generate(wine):
    registry, defaults = Registry(), Registry()
    counts = resources(wine, registry)
    for path, values in read_reg(SRC / 'com-code-registered.reg').values():
        if left_out(path, len(path) > 1 and path[1].lower() == 'wow6432node'):
            continue
        registry.key(path)
        for name, text in values.values():
            registry.set(path, name, text)
    wine_inf(registry, defaults, {p.name.lower() for p in (wine / 'i386-windows').iterdir()})
    wine_mono(registry)
    return registry, defaults, counts


def capture(pairs, wine):
    """What DllRegisterServer added that the resources do not already give: the keys it writes by code."""
    registry = Registry()
    resources(wine, registry)
    added = {}
    for before, after in pairs:
        old = read_reg(before)
        for lower, (path, values) in read_reg(after).items():
            if classes_tail(path) is None:
                continue
            have = registry.keys.get(lower, (None, {}))[1]
            was = old.get(lower, (None, {}))[1]
            fresh = {n: v for n, v in values.items() if n not in have and was.get(n) != v}
            if fresh or (lower not in old and lower not in registry.keys and not values):
                added.setdefault(lower, (path, {}))[1].update(fresh)
    SRC.mkdir(parents=True, exist_ok=True)
    target = SRC / 'com-code-registered.reg'
    header = ('WINE REGISTRY Version 2\n'
              ';; Keys DllRegisterServer writes by code (not from WINE_REGISTRY resources): DirectShow filters and\n'
              ';; categories, DMOs, Media Foundation transforms, WIC codecs. Captured 2026-12-22 from this Wine with\n'
              ';; tests/com-classes/register_all.c and scripts/make-com-seed.py --capture; capture again after changing\n'
              ';; those DllRegisterServer functions (from a prefix without com-classes.reg).\n'
              ';; All keys relative to \\Machine\n\n#arch=win64\n\n')
    target.write_text(header + reg_text(added), encoding='utf-8')
    print('captured %d keys -> %s' % (len(added), target))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('wine', type=pathlib.Path, help='staged wine directory')
    parser.add_argument('--out', type=pathlib.Path, default=ROOT / 'config/wine-seed/com-classes.reg')
    parser.add_argument('--capture', nargs=2, type=pathlib.Path, action='append', metavar=('BEFORE', 'AFTER'),
                        help='system.reg copies at the two markers of a register_all run; once per run')
    parser.add_argument('--conflicts', action='store_true', help='list values two modules register differently')
    args = parser.parse_args()
    if args.capture:
        capture(args.capture, args.wine)
        return
    registry, defaults, counts = generate(args.wine)
    first, body = reg_text(defaults.keys) + '\n' + DEFAULTS_END + '\n\n', reg_text(registry.keys)
    version = hashlib.sha256((first + body).encode()).hexdigest()[:16]
    header = ('WINE REGISTRY Version 2\n'
              ';; Generated by scripts/make-com-seed.py from the staged Wine modules (2026-12-22). Do not edit.\n'
              ';; All keys relative to \\Machine\n\n#arch=win64\n\n' + first +
              '[Software\\\\iGameCX\\\\Seed] 0\n#time=0\n"ComClasses"="%s"\n\n' % version)
    args.out.write_text(header + body, encoding='utf-8')
    (args.out.parent / 'wow64-links.reg').write_text(link_seed(), encoding='utf-8')
    print('%s: %d keys, %d bytes, version %s; modules with scripts %s; %d conflicting values'
          % (args.out, len(registry.keys), args.out.stat().st_size, version, counts, len(registry.conflicts)))
    if skipped_roots:
        print('per-user (HKCU) parts left out of:', ', '.join(sorted(skipped_roots)))
    if args.conflicts:
        print('\n'.join(registry.conflicts))


if __name__ == '__main__':
    main()
