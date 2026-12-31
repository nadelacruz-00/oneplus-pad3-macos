# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Write ShadowHashSamples.h: local user records as image/seed_settings.py and opendirectoryd write them.

Fixed salts keep the output reproducible; keystore.cpp pins each sample's SHA-256.
Run: python3 make-shadowhash-samples.py > ShadowHashSamples.h
"""
import hashlib
import plistlib
import struct

UID = 501


def shadow(password, key_salt, rounds, srp=False, **override):
    entry = dict(entropy=hashlib.pbkdf2_hmac('sha512', password, key_salt, rounds, 128), iterations=rounds,
                 salt=key_salt)
    entry.update(override)
    data = {'SALTED-SHA512-PBKDF2': entry}
    if srp:
        data['SRP-RFC5054-4096-SHA512-PBKDF2'] = dict(iterations=rounds, salt=bytes(reversed(key_salt)),
                                                      verifier=hashlib.shake_256(key_salt).digest(512))
    return plistlib.dumps(data, fmt=plistlib.FMT_BINARY)


def record(name, uid, shadow_data=None, extra=None):
    values = dict(name=[name], realname=[name], uid=[str(uid)], gid=['20'], home=['/Users/' + name],
                  shell=['/bin/zsh'], generateduid=['8A1C1C5E-0000-4000-8000-%012X' % uid], passwd=['********'],
                  authentication_authority=[';ShadowHash;HASHLIST:<SALTED-SHA512-PBKDF2>',
                                            ';DisabledTags;SecureToken'])
    if shadow_data is not None:
        values['ShadowHashData'] = [shadow_data]
    values.update(extra or {})
    return plistlib.dumps(values, fmt=plistlib.FMT_BINARY)


def trailer(data):
    offset_size, ref_size, count, top, table = struct.unpack('>6xBBQQQ', data[-32:])
    return offset_size, ref_size, count, top, table


def patch_trailer(data, **fields):
    offset_size, ref_size, count, top, table = trailer(data)
    values = dict(offset_size=offset_size, ref_size=ref_size, count=count, top=top, table=table)
    values.update(fields)
    return data[:-32] + struct.pack('>6xBBQQQ', values['offset_size'], values['ref_size'], values['count'],
                                    values['top'], values['table'])


def patch_offset(data, ref, value):
    offset_size, _, _, _, table = trailer(data)
    at = table + ref * offset_size
    return data[:at] + value.to_bytes(offset_size, 'big') + data[at + offset_size:]


SALT = bytes(range(32))
PICTURE = hashlib.shake_256(b'jpegphoto').digest(3000)
USER = shadow(b'secret', SALT, 1000)
samples = {
    # The image's account as image/seed_settings.py writes it: 100000 rounds.
    'Seed': record('erhai', UID, shadow(b'secret', SALT, 100000)),
    'User': record('erhai', UID, USER),
    # After an administrator reset ("changed"): opendirectoryd's two entries and a picture.
    'Reset': record('erhai', UID, shadow(b'changed', bytes(range(32, 64)), 1000, srp=True),
                    dict(jpegphoto=[PICTURE], passwordpolicyoptions=[plistlib.dumps({}, fmt=plistlib.FMT_BINARY)])),
    'Other': record('other', 502, shadow(b'other', bytes(range(64, 96)), 1000)),
    'Root': plistlib.dumps(dict(name=['root'], uid=['0'], passwd=['*'], home=['/var/root']), fmt=plistlib.FMT_BINARY),
    'NoShadow': record('erhai', UID),
    # An account without a password: the hash of the empty one.
    'Empty': record('erhai', UID, shadow(b'', bytes(range(96, 128)), 1000)),
}
good = samples['User']
offset_size, ref_size, count, top, table = trailer(good)
# The ShadowHashData data object: marker 0x4F, a two-byte length integer (0x11), then the nested list.
inner_marker = good.index(USER) - 4
assert good[inner_marker:inner_marker + 4] == bytes([0x4F, 0x11]) + len(USER).to_bytes(2, 'big')
bad = {
    'Truncated': good[:-1],
    'Magic': b'bplist01' + good[8:],
    'OffsetWidth': patch_trailer(good, offset_size=3),
    'RefWidth': patch_trailer(good, ref_size=0),
    'Top': patch_trailer(good, top=count),
    'Count': patch_trailer(good, count=2 ** 62),
    'Table': patch_trailer(good, table=len(good)),
    'ObjectPastTable': patch_offset(good, top, table),
    'DataLength': good[:inner_marker + 2] + b'\xff\xff' + good[inner_marker + 4:],
    'ShadowNotArray': record('erhai', UID, extra=dict(ShadowHashData=USER)),
    'ShadowTwo': record('erhai', UID, extra=dict(ShadowHashData=[USER, USER])),
    'ShadowString': record('erhai', UID, extra=dict(ShadowHashData=['not a list'])),
    'InnerTruncated': record('erhai', UID, USER[:-1]),
    'InnerTooLarge': record('erhai', UID, plistlib.dumps(
        {'SALTED-SHA512-PBKDF2': plistlib.loads(USER)['SALTED-SHA512-PBKDF2'], 'padding': bytes(4096)},
        fmt=plistlib.FMT_BINARY)),
    'EntryArray': record('erhai', UID, plistlib.dumps(
        {'SALTED-SHA512-PBKDF2': [plistlib.loads(USER)['SALTED-SHA512-PBKDF2']]}, fmt=plistlib.FMT_BINARY)),
    'NoEntry': record('erhai', UID, plistlib.dumps({'SALTED-SHA512': bytes(68)}, fmt=plistlib.FMT_BINARY)),
    'Entropy127': record('erhai', UID, shadow(b'secret', SALT, 1000, entropy=bytes(127))),
    'Entropy129': record('erhai', UID, shadow(b'secret', SALT, 1000, entropy=bytes(129))),
    'Salt31': record('erhai', UID, shadow(b'secret', SALT, 1000, salt=SALT[:31])),
    'Iterations0': record('erhai', UID, shadow(b'secret', SALT, 1000, iterations=0)),
    'IterationsHigh': record('erhai', UID, shadow(b'secret', SALT, 1000, iterations=10000001)),
    'IterationsWide': record('erhai', UID, shadow(b'secret', SALT, 1000, iterations=2 ** 63)),
    'IterationsString': record('erhai', UID, shadow(b'secret', SALT, 1000, iterations='1000')),
    'UidArray': record('erhai', UID, USER, dict(uid=[str(UID), '0'])),
}

print('// SPDX-License-Identifier: BSD-2-Clause-Patent')
print('// Generated by make-shadowhash-samples.py; do not edit. Each sample is hex; keystore.cpp pins its SHA-256.')
print('#pragma once')
print('')
print('namespace shadowhash_samples {')
print('struct Sample {')
print('    const char *name, *hex;')
print('};')
print('const Sample kSamples[] = {')
for name, data in list(samples.items()) + list(bad.items()):
    hexed = data.hex()
    print('    {"%s",' % name)
    for at in range(0, len(hexed), 108):
        print('     "%s"' % hexed[at:at + 108] + ('},' if at + 108 >= len(hexed) else ''))
print('};')
print('const char *const kMalformed[] = {')
for name in bad:
    print('    "%s",' % name)
print('};')
print('}  // namespace shadowhash_samples')
