#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Genoxd
"""Finds the two refusals of a 32-bit DXVK release build and keeps the engine's table of builds, src/dxvk_builds.h.

    python3 tools/dxvk_rules.py add VERSION [FOLDER]   put the release's entry into the table (FOLDER: where its
                                                       32-bit d3d8.dll and d3d9.dll are; without it the release is
                                                       downloaded from its GitHub page)
    python3 tools/dxvk_rules.py get VERSION            download the release and print the folder of its two files;
                                                       the table is not touched
    python3 tools/dxvk_rules.py remove VERSION         take the release's entry out of the table
    python3 tools/dxvk_rules.py show FOLDER            what is found in the two files of a folder; writes nothing
    python3 tools/dxvk_rules.py check                  every entry of the table against the files downloaded earlier

VERSION: a release of DXVK (3.2), or of its fork DXVK-Sarek with the fork's name before it (sarek-1.14.1).
A release is downloaded into out/dxvk/ under LAGB_BUILD_DIR (default: this repository's folder), as build.sh's output.

The two refusals (src/dxvk_rules.cpp says why the engine lifts them):
  the shader test   a Direct3D 8 game's pixel shader above version 1.4 is refused. From 2.6 on, d3d9.dll asks "a
                    Direct3D 8 game?" and jumps past its stricter test when not: that jump is made unconditional.
                    2.5.2 and 2.5.3 test the version in d3d8.dll with two jumps to the error: both are taken out.
  the depth test    from 2.7 on, d3d8.dll's CreateTexture refuses the formats of Direct3D 9 alone, INTZ among them:
                    its compare with INTZ is made a compare with DF24, which the same list refuses already.
DXVK-Sarek 1.14.1 has both tests, the shader test in d3d9.dll.

An entry holds the exact place and bytes of one build, so the engine changes nothing in a build it has not been given.
Each release compiles the tests anew: the forms this script knows are those of the releases in the table, and it
says so when a file has a test in none of them.
"""
import os
import re
import shutil
import struct
import sys
import tarfile
import urllib.request

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
TABLE = os.path.join(HERE, '..', 'src', 'dxvk_builds.h')
ENGINE = os.path.join(HERE, '..', 'src', 'dxvk_rules.cpp')
# By what a release's name begins with: its archive (the version goes in twice), and the archive's folder of the
# 32-bit files (the version goes in once).
SOURCES = (
    ('sarek-', 'https://github.com/pythonlover02/dxvk-sarek/releases/download/v%s/dxvk-sarek-%s.tar.gz',
     'dxvk-sarek-%s/build/x32/'),
    ('', 'https://github.com/doitsujin/dxvk/releases/download/v%s/dxvk-%s.tar.gz', 'dxvk-%s/x32/'),
)
FILES = ('d3d8.dll', 'd3d9.dll')
ROW_WIDTH = 120


class NoRoom(Exception):
    """A rule the engine could not hold."""


class NotFound(Exception):
    """A test is not in a file in a form this script knows."""


class Image:
    """A 32-bit Windows DLL file: its code, where the code is loaded, the header values that name the build, and the
    addresses the loader rewrites when it moves the file."""

    def __init__(self, path):
        self.path = path
        self.data = open(path, 'rb').read()
        header = struct.unpack_from('<I', self.data, 0x3c)[0]
        if self.data[header:header + 4] != b'PE\0\0' or struct.unpack_from('<H', self.data, header + 24)[0] != 0x10b:
            raise NotFound('%s is not a 32-bit Windows DLL' % path)
        section_count = struct.unpack_from('<H', self.data, header + 6)[0]
        self.link_time = struct.unpack_from('<I', self.data, header + 8)[0]
        optional = header + 24
        self.base = struct.unpack_from('<I', self.data, optional + 28)[0]
        self.checksum = struct.unpack_from('<I', self.data, optional + 64)[0]
        table = optional + struct.unpack_from('<H', self.data, header + 20)[0]
        self.sections = []
        for index in range(section_count):
            name, size, rva, file_size, file_at = struct.unpack_from('<8sIIII', self.data, table + 40 * index)
            self.sections.append((name.rstrip(b'\0').decode(), rva, file_at, file_size))
        self.code_rva, code_at, code_size = next(s[1:] for s in self.sections if s[0] == '.text')
        self.code = self.data[code_at:code_at + code_size]
        self.rewritten = set()
        for name, rva, file_at, file_size in self.sections:
            if name != '.reloc':
                continue
            at = file_at
            while at < file_at + file_size:
                page, size = struct.unpack_from('<II', self.data, at)
                if not size:
                    break
                for index in range((size - 8) // 2):
                    entry = struct.unpack_from('<H', self.data, at + 8 + 2 * index)[0]
                    if entry >> 12 == 3:
                        self.rewritten.update(range(page + (entry & 0xfff), page + (entry & 0xfff) + 4))
                at += size

    def data_tables(self):
        """Every section but the code, as (its words, the address of its first)."""
        for name, rva, file_at, file_size in self.sections:
            if name != '.text':
                yield struct.unpack_from('<%dI' % (file_size // 4), self.data, file_at), rva

    def fixed(self, rva, size):
        """Whether the loader leaves these bytes as the file has them."""
        return not self.rewritten.intersection(range(rva, rva + size))


class Rule:
    """One change: the file, where its bytes start in the loaded file, the bytes that must be there, where among them
    the change starts, and what is written."""

    def __init__(self, image, at, expected, offset, replacement, found):
        self.file = os.path.basename(image.path)
        self.rva = image.code_rva + at
        self.expected, self.offset, self.replacement, self.found = expected, offset, replacement, found
        if not image.fixed(self.rva, len(expected)):
            raise NotFound('the loader rewrites an address inside the bytes of %s at %#x' % (self.file, self.rva))
        room = int(re.search(r'kDxvkRuleBytesMost = (\d+);', open(ENGINE).read()).group(1))
        if len(expected) > room:
            raise NoRoom('the rule at %#x of %s has %d bytes and the engine has room for %d: raise kDxvkRuleBytesMost '
                         'in src/dxvk_rules.cpp' % (self.rva, self.file, len(expected), room))

    def text(self):
        return '%s %x %s %d %s' % (self.file[3], self.rva, self.expected.hex(), self.offset, self.replacement.hex())


# ---- the shader test -------------------------------------------------------------------------------------------

NO_OPERATION = b'\x90'
JUMP = b'\xe9'
COMPARE_THEN_JUMP_IF_BELOW = rb'[\x39\x3b](?:[\xc0-\xff]|[\x80-\xbf]....)(?:\x0f\x82|\x72)'
# The forms of the test, by the error text the build has beside it. `jump`: the jump that is changed.
#   in d3d8.dll: mov r,[r]; movzx r,rh; movzx r,rl; cmp r,1; jne error; cmp r,4; ja error
VERSION_TEST = (b'D3D8Device::CreatePixelShader: Unsupported PS version',
                rb'\x8b.\x0f\xb6.\x0f\xb6.\x83[\xf8-\xff]\x01(?P<jump>\x0f\x85....)\x83[\xf8-\xff]\x04\x0f\x87....')
#   in d3d9.dll, by the release's own arrangement: the flag "a Direct3D 8 game", jump if not; then the stricter test,
#   which begins by loading the shader model the configuration allows, testing it for zero, and a far jump
FLAG_TESTS = (
    (b'D3D9DeviceEx::CreatePixelShader: Unsupported PS version',
     rb'\x8b\x02(?:\x80[\xb8-\xbf]....\x00\x0f\xb6.\x0f\xb6.|\x0f\xb6.\x0f\xb6.\x80[\xb8-\xbf]....\x00)'
     rb'(?P<jump>\x0f\x84....)\x8b[\x80-\xbf]....\x85.\x0f\x84....'),
    (b'GetShaderModule: Unsupported PS version',
     rb'\x8b\x85....\x80\xb8....\x00(?P<jump>\x0f\x84....)\x8b\x80....\x85\xc0\x0f\x84....'),
    (b'CreateShaderModule: Unsupported PS version',
     rb'\x8b.\x40(?:\x84.|\xa8.)(?P<jump>\x0f\x84....)\x85.\x0f\x84....'),
    # DXVK-Sarek: the shader's version taken apart and kept, then the flag as a bit of a byte
    (b'D3D9DeviceEx::CreatePixelShader: Unsupported PS version',
     rb'\x8b.\x0f\xb6.\x0f\xb6.\x89[\x80-\xbf]....\xf6[\x80-\x87]....[\x01-\xff]'
     rb'(?P<jump>\x0f\x84....)\x8b[\x80-\xbf]....\x85.\x0f\x84....'),
)


def once(image, shape, what):
    found = list(re.finditer(shape, image.code, re.DOTALL))
    if len(found) != 1:
        raise NotFound('%s: %d places in %s have the form this script knows' % (
            what, len(found), os.path.basename(image.path)))
    return found[0]


def far_jump_target(code, at):
    return at + 6 + struct.unpack_from('<i', code, at + 2)[0]


def shader_rule(d3d8, d3d9):
    """The change that lifts the shader test, or None for a build without the test."""
    if VERSION_TEST[0] in d3d8.data:
        found = once(d3d8, VERSION_TEST[1], 'the version test')
        expected = found.group(0)
        first = found.start('jump') - found.start()
        second = len(expected) - 6
        if far_jump_target(d3d8.code, found.start('jump')) != far_jump_target(d3d8.code, found.start() + second):
            raise NotFound('the version test\'s two jumps do not lead to one place')
        replacement = NO_OPERATION * 6 + expected[first + 6:second] + NO_OPERATION * 6
        return Rule(d3d8, found.start(), expected, first, replacement,
                    'the version test in d3d8.dll: its two jumps to the error are taken out')
    # a file can have its error text in common with another form: every form of that text is tried, and one place in
    # all must have one
    places = [found for text, shape in FLAG_TESTS if text in d3d9.data
              for found in re.finditer(shape, d3d9.code, re.DOTALL)]
    if any(text in d3d9.data for text, _ in FLAG_TESTS):
        if len(places) != 1:
            raise NotFound('the "Direct3D 8 game" test: %d places in d3d9.dll have a form this script knows'
                           % len(places))
        found = places[0]
        jump = found.start('jump')
        # the jump leads to the test every Direct3D 9 program gets, which begins with a compare of two registers, or
        # of a register with a value of the device, and a jump when the shader's version is above the one allowed
        target = far_jump_target(d3d9.code, jump)
        if not re.search(COMPARE_THEN_JUMP_IF_BELOW, d3d9.code[target:target + 24], re.DOTALL):
            raise NotFound('the "Direct3D 8 game" jump does not lead to a compare and a jump-if-below')
        return Rule(d3d9, found.start(), found.group(0), jump - found.start(), NO_OPERATION + JUMP,
                    'the "Direct3D 8 game" test in d3d9.dll: its jump is always taken')
    if any(b'Unsupported PS version' in image.data for image in (d3d8, d3d9)):
        raise NotFound('the shader test is in these files in a form this script does not know')
    return None


# ---- the depth test --------------------------------------------------------------------------------------------

DEVICE_METHODS = 97                    # IDirect3DDevice8's methods
CREATE_TEXTURE = 20                    # and the places of six of them in its table: the six that refuse the formats
FORMAT_METHODS = (20, 21, 22, 25, 26, 27)
METHOD_BYTES_MOST = 0x400
INTZ, DF24 = b'INTZ', b'DF24'


def compares_with_intz(image):
    """Where the code compares a register with the format's code: the places of the code's four bytes."""
    found, at = [], image.code.find(INTZ)
    while at >= 0:
        if not (image.code[at - 1] == 0x3d or (image.code[at - 2] == 0x81 and 0xf8 <= image.code[at - 1] <= 0xff)):
            raise NotFound('INTZ stands in d3d8.dll\'s code where it is not a compare\'s')
        found.append(at)
        at = image.code.find(INTZ, at + 1)
    return found


def depth_rule(d3d8):
    """The change that lifts the depth test in CreateTexture, or None for a build without the test."""
    compares = compares_with_intz(d3d8)
    if not compares:
        return None
    low, high = d3d8.base + d3d8.code_rva, d3d8.base + d3d8.code_rva + len(d3d8.code)
    fits = []
    for words, rva in d3d8.data_tables():
        run = 0
        for index, word in enumerate(words):
            run = run + 1 if low <= word < high else 0
            if run < DEVICE_METHODS:
                continue
            methods = [address - low for address in words[index - DEVICE_METHODS + 1:index + 1]]
            starts = sorted(set(methods))

            def inside(method):
                end = min([start for start in starts if start > method] + [method + METHOD_BYTES_MOST])
                return [at for at in compares if method <= at < end]
            hits = [inside(methods[place]) for place in FORMAT_METHODS]
            if all(len(hit) == 1 for hit in hits) and len({hit[0] for hit in hits}) == len(hits):
                fits.append((methods[CREATE_TEXTURE], hits[0][0]))
    if len(set(fits)) != 1:
        raise NotFound('the depth test: %d compares with INTZ in d3d8.dll, and %d tables of the device\'s methods '
                       'fit' % (len(compares), len(set(fits))))
    method, compare = fits[0]
    # from the method's first byte through the compare and the jump after it
    expected = d3d8.code[method:compare + 4 + 2]
    return Rule(d3d8, method, expected, compare - method, DF24,
                'the depth test in d3d8.dll\'s CreateTexture: INTZ is compared as DF24')


# ---- the table -------------------------------------------------------------------------------------------------

TABLE_HEAD = '''// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// generated by tools/dxvk_rules.py: the 32-bit DXVK release builds whose refusals the engine lifts (dxvk_rules.cpp).
// A build: its release; d3d9.dll's and d3d8.dll's link time and checksum, as their headers hold them; its rules. A
// rule: the file (9: d3d9.dll, 8: d3d8.dll), where its bytes start in the loaded file, the bytes that must be there,
// where among them the change starts, and the bytes written there.
#pragma once
const DxvkBuild kDxvkBuilds[] = {
'''
TABLE_FOOT = '};\n'
ENTRY = re.compile(r'    \{ "([^"]+)", (0x[0-9a-f]{8}), (0x[0-9a-f]{8}), (0x[0-9a-f]{8}), (0x[0-9a-f]{8}), \{\n'
                   r'((?:        .*\n)*?)    \} \},\n')


def version_key(release):
    """A release's place in the table: DXVK's own releases by version, then a fork's by its name and version."""
    fork, _, version = release.rpartition('-')
    return fork, tuple(int(part) for part in version.split('.'))


def read_table():
    """release -> (d3d9 link time, d3d9 checksum, d3d8 link time, d3d8 checksum, [rule texts])"""
    if not os.path.exists(TABLE):
        return {}
    entries = {}
    for found in ENTRY.finditer(open(TABLE).read()):
        rules = []
        for group in re.split(r',\n', found.group(6)):
            text = ''.join(re.findall(r'"([^"]*)"', group))
            if text:
                rules.append(text)
        entries[found.group(1)] = tuple(int(value, 16) for value in found.groups()[1:5]) + (rules,)
    return entries


def rule_lines(text):
    """A rule's text as string literals that keep the table's lines within its width."""
    indent, room = ' ' * 8, ROW_WIDTH - 8 - 3
    if len(text) <= room:
        return ['%s"%s",' % (indent, text)]
    pieces = [text[at:at + room] for at in range(0, len(text), room)]
    return ['%s"%s"' % (indent, piece) for piece in pieces[:-1]] + ['%s"%s",' % (indent, pieces[-1])]


def write_table(entries):
    out = [TABLE_HEAD]
    for release in sorted(entries, key=version_key):
        d3d9_time, d3d9_sum, d3d8_time, d3d8_sum, rules = entries[release]
        out.append('    { "%s", 0x%08x, 0x%08x, 0x%08x, 0x%08x, {\n' % (
            release, d3d9_time, d3d9_sum, d3d8_time, d3d8_sum))
        for rule in rules:
            out.append('\n'.join(rule_lines(rule)) + '\n')
        out.append('    } },\n')
    out.append(TABLE_FOOT)
    open(TABLE, 'w').write(''.join(out))


# ---- the commands ----------------------------------------------------------------------------------------------

def release_folder(release):
    build = os.environ.get('LAGB_BUILD_DIR') or os.path.join(HERE, '..')
    return os.path.join(build, 'out', 'dxvk', 'dxvk-%s' % release, 'x32')


def download(release):
    """The release's two 32-bit files, downloaded once: the folder they are in."""
    folder = release_folder(release)
    if all(os.path.exists(os.path.join(folder, name)) for name in FILES):
        return folder
    begins, address, files_folder = next(source for source in SOURCES if release.startswith(source[0]))
    version = release[len(begins):]
    os.makedirs(folder, exist_ok=True)
    archive = os.path.join(folder, 'release.tar.gz')
    urllib.request.urlretrieve(address % (version, version), archive)
    try:
        with tarfile.open(archive) as packed:
            members = {name: files_folder % version + name for name in FILES}
            missing = sorted(set(members.values()) - set(packed.getnames()))
            if missing:
                raise NotFound('the release\'s archive has no %s' % ' and no '.join(missing))
            for name, member in members.items():
                open(os.path.join(folder, name), 'wb').write(packed.extractfile(member).read())
    finally:
        os.remove(archive)
    return folder


def keep(release, folder):
    """A release's two files, given in a folder, kept where a downloaded release is: the folder they are in."""
    kept = release_folder(release)
    for name in FILES:
        given, there = os.path.join(folder, name), os.path.join(kept, name)
        if os.path.exists(there) and open(there, 'rb').read() != open(given, 'rb').read():
            raise NotFound('%s is another file than %s: one of them is not release %s' % (there, given, release))
    os.makedirs(kept, exist_ok=True)
    for name in FILES:
        if not os.path.exists(os.path.join(kept, name)):
            shutil.copyfile(os.path.join(folder, name), os.path.join(kept, name))
    return kept


def found_in(folder):
    """(d3d8.dll, d3d9.dll, the rules found) of a folder's two files."""
    d3d8, d3d9 = (Image(os.path.join(folder, name)) for name in FILES)
    rules = [rule for rule in (shader_rule(d3d8, d3d9), depth_rule(d3d8)) if rule]
    return d3d8, d3d9, rules


def describe(d3d8, d3d9, rules):
    print('d3d9.dll: link time %08x, checksum %08x' % (d3d9.link_time, d3d9.checksum))
    print('d3d8.dll: link time %08x, checksum %08x' % (d3d8.link_time, d3d8.checksum))
    if not rules:
        print('neither test is in this build: it needs no entry')
    for rule in rules:
        print('%s\n    at %#x of %s, %d bytes, changed from byte %d: %s -> %s' % (
            rule.found, rule.rva, rule.file, len(rule.expected), rule.offset,
            rule.expected[rule.offset:rule.offset + len(rule.replacement)].hex(' '), rule.replacement.hex(' ')))


def add(release, folder=None):
    d3d8, d3d9, rules = found_in(keep(release, folder) if folder else download(release))
    describe(d3d8, d3d9, rules)
    entries = read_table()
    before = [other for other in entries
              if version_key(other)[0] == version_key(release)[0] and version_key(other) < version_key(release)]
    if before and len(entries[max(before, key=version_key)][4]) > len(rules):
        print('NOTE: %s, the release before it in the table, has %d rules. Either DXVK dropped a refusal, or the test '
              'is in this build where this script does not look: a run of the game under this release tells which.' % (
                  max(before, key=version_key), len(entries[max(before, key=version_key)][4])))
    if not rules:
        return 0
    entries[release] = (d3d9.link_time, d3d9.checksum, d3d8.link_time, d3d8.checksum, [rule.text() for rule in rules])
    write_table(entries)
    print('src/dxvk_builds.h: %d builds, %s among them' % (len(entries), release))
    return 0


def remove(release):
    entries = read_table()
    if release not in entries:
        print('src/dxvk_builds.h has no entry for %s' % release)
        return 1
    del entries[release]
    write_table(entries)
    print('src/dxvk_builds.h: %d builds, %s no longer among them' % (len(entries), release))
    return 0


def check():
    """Every entry whose release was downloaded: the files' headers and the bytes at each rule's place."""
    wrong = 0
    for release, (d3d9_time, d3d9_sum, d3d8_time, d3d8_sum, rules) in sorted(read_table().items(),
                                                                           key=lambda item: version_key(item[0])):
        folder = release_folder(release)
        if not all(os.path.exists(os.path.join(folder, name)) for name in FILES):
            print('%-7s not downloaded: not checked' % release)
            continue
        images = {'8': Image(os.path.join(folder, 'd3d8.dll')), '9': Image(os.path.join(folder, 'd3d9.dll'))}
        good = ((images['9'].link_time, images['9'].checksum, images['8'].link_time, images['8'].checksum)
                == (d3d9_time, d3d9_sum, d3d8_time, d3d8_sum))
        for rule in rules:
            name, rva, expected, offset, replacement = rule.split()
            image = images[name]
            at = int(rva, 16) - image.code_rva
            good = good and image.code[at:at + len(expected) // 2] == bytes.fromhex(expected)
        print('%-7s %s (%d rules)' % (release, 'as the files are' if good else 'NOT AS THE FILES ARE', len(rules)))
        wrong += not good
    return 1 if wrong else 0


def main(words):
    try:
        if len(words) in (2, 3) and words[0] == 'add':
            return add(*words[1:])
        if len(words) == 2 and words[0] == 'get':
            print(download(words[1]))
            return 0
        if len(words) == 2 and words[0] == 'remove':
            return remove(words[1])
        if len(words) == 2 and words[0] == 'show':
            describe(*found_in(words[1]))
            return 0
        if words == ['check']:
            return check()
    except NotFound as problem:
        print('NOT FOUND: %s' % problem)
        return 1
    except (NoRoom, OSError) as problem:
        print('NOT DONE: %s' % problem)
        return 1
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
