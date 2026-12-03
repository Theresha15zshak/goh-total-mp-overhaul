"""REA replay fix (xvidcore.dll proxy) carried to GoH 1.069: the rngfn pattern masks its TLS slot constant, and the
1.067 addresses it checks by hand are moved. Writes a new file; the input stays as it is.
    python tools/rea_port.py third_party/rea/xvidcore_rea_1067.dll <out>
tools/build.py runs it and puts the result into the mod (dll/rea.c starts it from memory); the result's SHA-256 starts
8f60628635cf. The 1.067 REA file is not in git (*.dll): it is the xvidcore.dll of the archives up to 2026.12.02."""
import struct, sys
src, out = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
pe = struct.unpack_from('<I', d, 0x3c)[0]
nsec = struct.unpack_from('<H', d, pe + 6)[0]
optsz = struct.unpack_from('<H', d, pe + 20)[0]
base = struct.unpack_from('<Q', d, pe + 24 + 24)[0]
secs = []
for i in range(nsec):
    n, vs, va, rs, ra = struct.unpack_from('<8sIIII', d, pe + 24 + optsz + 40 * i)
    secs.append((n.rstrip(b'\0'), va, vs, ra, rs))
def off(rva):
    for n, va, vs, ra, rs in secs:
        if va <= rva < va + max(vs, rs): return ra + rva - va
text = [s for s in secs if s[0] == b'.text'][0]

# 1. rngfn (entry 10 of the client table): mask the mov eax, imm32 TLS slot (bytes 26..29)
for tab, count in ((0xb8a0, 15), (0xbe80, 12)):
    for i in range(count):
        o = off(tab + 40 * i)
        name_p, idx, _, pat_p, mask_p, ln = struct.unpack_from('<QiiQQi', d, o)
        if not (base <= name_p < base + 0x100000): continue
        no = off(name_p - base); name = bytes(d[no:d.index(b'\0', no)]).decode()
        if name == 'crep':
            # our iphlpapi.dll NOPs the je at +0x16 (force_replay, SITE_CREATE_REPLAY): 74 06 -> 90 90
            po, mo = off(pat_p - base), off(mask_p - base)
            assert d[po + 20:po + 24] == bytes.fromhex('84c07406'), d[po + 16:po + 24].hex()
            d[mo + 22] = d[mo + 23] = 1
            print('crep mask in table %x entry %d' % (tab, i))
            continue
        if name != 'rngfn': continue
        po, mo = off(pat_p - base), off(mask_p - base)
        assert d[po + 25:po + 30] == bytes.fromhex('b8dc440000'), d[po + 20:po + 32].hex()
        for k in range(26, 30): d[mo + k] = 1
        print('rngfn mask in table %x entry %d' % (tab, i))

# 2. the 1.067 addresses, imm32 in the code: each exactly once in .text
MOVES = [(0xb77f9a, 0xb9842a), (0xb77f9b, 0xb9842b), (0xb77f9f, 0xb9842f), (0xb80740, 0xba0d50), (0x148c540, 0x14b3a00),
         (0x10e2b78, 0x1105e80), (0x10e3a38, 0x1106a78)]     # vtables eChassisTrack / eChassisVehicle
t0, t1 = text[3], text[3] + text[4]
for old, new in MOVES:
    k = struct.pack('<I', old)
    hits = [i for i in range(t0, t1 - 3) if d[i:i + 4] == k]
    assert 1 <= len(hits) <= 2, (hex(old), [hex(h) for h in hits])
    for h in hits:
        d[h:h + 4] = struct.pack('<I', new)
        print('%x -> %x at file %x' % (old, new, h))
# the actor's chassis component: +0xde0 in 1.067, +0xdd8 in 1.069 (the type 3 handler ba0d50 reads [obj+0xdd8]);
# REA's own type 3 handler: add rdi, 0xde0 (48 81 c7 e0 0d 00 00) at rva 0x1093
o = off(0x1093)
assert d[o:o + 7] == bytes.fromhex('4881c7e00d0000'), d[o:o + 7].hex()
d[o + 3:o + 7] = struct.pack('<I', 0xdd8)
print('chassis +0xde0 -> +0xdd8')
# 3. return addresses it knows (two lists of 5), each moved exactly by port.py (1.067 -> 1.068 -> 1.069)
RET = {0xc1929: 0xc4699, 0xc19c0: 0xc4730, 0xbe5cb: 0xc133b, 0x99566b: 0x9b3b9b, 0x7f39ee: 0x80872e,
       0x6fcfa9: 0x7101b9, 0x47ffc0: 0x48e770, 0x873a00: 0x889190, 0x99570e: 0x9b3c3e, 0xa5a4a5: 0xa79005}
for tab in (0xb000, 0xb020):
    o = off(tab)
    vals = struct.unpack_from('<5I', d, o)
    assert all(v in RET for v in vals), [hex(v) for v in vals]
    struct.pack_into('<5I', d, o, *[RET[v] for v in vals])
    print('table %x moved' % tab)
open(out, 'wb').write(d)
print('written', out)
