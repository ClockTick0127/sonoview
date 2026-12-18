"""Compare two Release builds to their v1.0 rebuilds. Read-only for binaries."""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import zipfile
from pathlib import Path


if not __debug__:
    raise SystemExit("Run without -O to keep verification checks enabled")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def describe(data):
    # Compare the complete image after masking only verified metadata in memory.
    u32 = lambda pos: struct.unpack_from("<I", data, pos)[0]
    pe = u32(60)
    assert data[pe:pe+4] == b"PE\0\0"
    count = struct.unpack_from("<H", data, pe + 6)[0]
    opt = pe + 24
    assert struct.unpack_from("<H", data, opt)[0] == 0x20b
    start = opt + struct.unpack_from("<H", data, pe + 20)[0]
    sections = {}
    for j in range(count):
        pos = start + 40*j
        name = data[pos:pos+8].strip(b"\0").decode()
        sections[name] = struct.unpack_from("<IIII", data, pos+8)
    def offset(rva):
        for _, base, size, addr in sections.values():
            if base <= rva < base+size:
                return rva-base+addr
        raise ValueError("Unmapped RVA")

    _, _, n, code = sections[".text"]
    debug = opt + 112 + 6*8
    drva, length = struct.unpack_from("<II", data, debug)
    assert length == 28
    stamps = [pe+8, offset(drva)+4]
    assert u32(stamps[0]) == u32(stamps[1])
    normalized = bytearray(data)
    for pos in stamps:
        normalized[pos:pos+4] = bytes(4)
    _, _, size, ptr = sections[".data"]
    names = list(re.finditer(rb"@\?A0x([a-f0-9]{8})@", data[ptr:ptr+size]))
    assert len(names) == 11 and len({m[1] for m in names}) == 1
    for m in names:
        normalized[ptr+m.start(1):ptr+m.end(1)] = b"00000000"
    return dict(size=len(data), sha256=sha(data), text_sha256=sha(data[code:code+n]),
                timestamp_offsets=stamps, anonymous_namespace=names[0][1].decode(),
                replacements=len(names), normalized_sha256=sha(normalized))


def compare(original, rebuilt):
    a, b = describe(original), describe(rebuilt)
    assert len(original) == len(rebuilt)
    assert a["text_sha256"] == b["text_sha256"]
    assert a["normalized_sha256"] == b["normalized_sha256"]
    return dict(original=a, rebuilt=b, different_bytes=sum(x != y for x, y in zip(original, rebuilt)))


args = argparse.ArgumentParser()
for name in ("repo", "archive_build", "new_ninja", "new_vs"):
    args.add_argument(name, type=Path)
p = args.parse_args()
repo = p.repo
tag = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "v1.0^{commit}"]).decode().strip()
assert tag == "a6d61140ffe8e2c1e63316d26b698230f71e0fb8"
archive = repo / "build/v1.0/SonoView-v1.0-win-x64.zip"
digest = sha(archive.read_bytes())
assert digest == "78f735ebf78cf377d762603563fc0f6542b7fa9b97791e83a25367c43488ea68"
assert sha((p.archive_build / "release" / archive.name).read_bytes()) == digest
with zipfile.ZipFile(archive) as z:
    exe = z.read("SonoView-v1.0-win-x64/sonoview.exe")
assert exe == (p.archive_build / "sonoview.exe").read_bytes()
assert sha(exe) == "7c9cef8f553c274681c1b2a275f9c1eafd8121a7827d513efb1e99d2c91b0d9a"
result = dict(tag=tag, published_zip_sha256=digest, archived_ninja_matches=True,
              ninja=compare(exe, p.new_ninja.read_bytes()),
              visual_studio=compare((repo / "build/x64/Release/sonoview.exe").read_bytes(), p.new_vs.read_bytes()))
print(json.dumps(result, indent=2))
