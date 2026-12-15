"""Replaces the source path, user and computer name in a .pex header (caprica 0.3.0 keeps them despite --anonymize)."""
import struct, sys, pathlib
p = pathlib.Path(sys.argv[1]); b = p.read_bytes()
assert b[:4] == b'\xfaW\xc0\xde', 'not a Skyrim .pex'
i = 16
for _ in range(3):
    i += 2 + struct.unpack_from('>H', b, i)[0]
name = (p.stem + '.psc').encode()
p.write_bytes(b[:16] + struct.pack('>H', len(name)) + name + struct.pack('>H', 0) * 2 + b[i:])
