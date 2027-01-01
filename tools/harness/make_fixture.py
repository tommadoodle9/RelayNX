#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the packages the harness installs, without a console or a game.

A PFS0 is all a package is: an index, then the files. The one thing that has
to be true is the content meta: the XML beside the contents names every
content id, its size and its SHA-256, and install.cpp checks the hash of what
it wrote against it. So the fixture builds the contents first and writes the
XML from what it built.

Two packages are made:

  plain   three uncompressed NCAs (one 6 MB program, a data content, a control)
  packed  the same, with the data content stored as a .ncz — the block-compressed
          shape, which is the branch of install.cpp that decompresses straight
          into the placeholder

Both carry a ticket and a certificate, so the ticket path runs too. Nothing
here is encrypted with a real key: the loader never reads an NCA header.
"""

import argparse
import hashlib
import io
import os
import random
import struct
import sys

try:
    from compression import zstd  # Python 3.14+
except ImportError:  # pragma: no cover
    zstd = None

NCA_HEADER = 0x4000
BLOCK = 0x10000


def body(seed, size, compressible=True):
    """Deterministic bytes: half a pattern, half noise, so zstd has something
    to win and nothing about the file is a guess."""
    rng = random.Random(seed)
    out = bytearray()
    while len(out) < size:
        if compressible:
            out += bytes([rng.randrange(0, 7)]) * rng.randrange(4096, 20000)
        else:
            out += rng.randbytes(rng.randrange(1024, 4096))
    return bytes(out[:size])


def nca(name, size, seed):
    """A stand-in NCA: the header bytes an NCZ carries, then a body."""
    head = b"NCA3" + bytes([0]) * (NCA_HEADER - 4)
    head = head[:3] + b"3" + struct.pack("<I", 0) + name.encode()[:24].ljust(24, b"\0") + head[31:]
    return head + body(seed, size - NCA_HEADER)


def ncz(nca_bytes, section_at=NCA_HEADER):
    """A .ncz around an NCA, in the block shape relay::ncz::plan() reads:
    the NCA header, NCZSECTN with one section over the whole body, NCZBLOCK
    with one zstd frame per 64 KiB block (stored as it is when zstd cannot
    win, which is what the format says)."""
    head = nca_bytes[:NCA_HEADER]
    plain = nca_bytes[NCA_HEADER:]

    out = io.BytesIO()
    out.write(head)
    out.write(b"NCZSECTN")
    out.write(struct.pack("<Q", 1))                       # one section
    # One 0x40 record: offset, size, crypto, then the key at +0x20 and the
    # counter at +0x30
    out.write(struct.pack("<QQQ", section_at, len(nca_bytes) - section_at, 1))  # crypto=none
    out.write(b"\0" * 8)                                  # padding to +0x20
    out.write(b"\0" * 16)                                 # key
    out.write(b"\0" * 16)                                 # counter

    blocks = [plain[i:i + BLOCK] for i in range(0, len(plain), BLOCK)]
    packed = []
    for index, block in enumerate(blocks):
        room = len(block)
        packed_block = None
        if zstd is not None:
            squeezed = zstd.compress(block, level=3)
            if len(squeezed) < room:
                packed_block = squeezed
        if packed_block is None:
            packed_block = block  # stored as it is: the format's own answer
        packed.append(packed_block)

    out.write(b"NCZBLOCK")
    fixed = bytearray(16)
    fixed[3] = 16                                          # 1 << 16 block size
    fixed[4:8] = struct.pack("<I", len(blocks))
    fixed[8:16] = struct.pack("<Q", len(plain))
    out.write(bytes(fixed))
    for packed_block in packed:
        out.write(struct.pack("<I", len(packed_block)))
    for packed_block in packed:
        out.write(packed_block)
    return out.getvalue()


META_ID = "0100000000010000"


# ---- just enough AES to seal an NCA header, with keys made up here

def _tables():
    sbox, p, q = [0] * 256, 1, 1
    while True:
        p = p ^ ((p << 1) & 0xFF) ^ (0x1B if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        x = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4)
        sbox[p] = (x ^ 0x63) & 0xFF
        if p == 1:
            break
    sbox[0] = 0x63
    return sbox


SBOX = _tables()


def aes(key, block):
    double = lambda v: ((v << 1) ^ (0x1B if v & 0x80 else 0)) & 0xFF
    keys, rcon = list(key), 1
    for i in range(16, 176, 4):
        word = keys[i - 4:i]
        if i % 16 == 0:
            word = [SBOX[b] for b in word[1:] + word[:1]]
            word[0] ^= rcon
            rcon = double(rcon)
        keys += [a ^ b for a, b in zip(keys[i - 16:i - 12], word)]
    state = [a ^ b for a, b in zip(block, keys)]
    for turn in range(1, 11):
        state = [SBOX[state[((c + r) % 4) * 4 + r]] for c in range(4) for r in range(4)]
        if turn < 10:
            mixed = []
            for c in range(0, 16, 4):
                col = state[c:c + 4]
                every = col[0] ^ col[1] ^ col[2] ^ col[3]
                mixed += [col[r] ^ every ^ double(col[r] ^ col[(r + 1) % 4]) for r in range(4)]
            state = mixed
        state = [a ^ b for a, b in zip(state, keys[turn * 16:turn * 16 + 16])]
    return bytes(state)


HEADER_KEY = bytes(range(1, 33))


def seal_header(plain):
    out = b""
    for sector in range(0, len(plain), 0x200):
        tweak = int.from_bytes(aes(HEADER_KEY[16:], (sector // 0x200).to_bytes(16, "big")), "little")
        for at in range(sector, sector + 0x200, 16):
            mask = tweak.to_bytes(16, "little")
            block = bytes(a ^ b for a, b in zip(plain[at:at + 16], mask))
            out += bytes(a ^ b for a, b in zip(aes(HEADER_KEY[:16], block), mask))
            tweak = (tweak << 1) ^ ((1 << 128 | 0x87) if tweak >> 127 else 0)
    return out


def pfs0(files):
    names, rows, data = b"", b"", b""
    for name, payload in files:
        rows += struct.pack("<QQII", len(data), len(payload), len(names), 0)
        names += name.encode() + b"\0"
        data += payload
    return b"PFS0" + struct.pack("<III", len(files), len(names), 0) + rows + names + data


def build_sealed(path, table):
    """A package with no XML: its meta only in the .cnmt.nca, whose hash table
    takes up `table` bytes before the archive."""
    plain = nca("program.nca", 300000, 77)
    digest = hashlib.sha256(plain).hexdigest()
    cnmt = struct.pack("<QIBBHHH", int(META_ID, 16), 65536, 0x80, 0, 0x10, 1, 0).ljust(0x20, b"\0")
    cnmt += struct.pack("<QII", int(META_ID, 16) + 0x800, 0, 0)
    cnmt += bytes.fromhex(digest) + bytes.fromhex(digest[:32]) + struct.pack("<IBBBB", len(plain), 0, 0, 1, 0)
    section = b"\x11" * table + pfs0([("Application.cnmt", cnmt)])
    section += b"\0" * (-len(section) % 0x200)
    head = bytearray(0xC00)
    head[0x200:0x204] = b"NCA3"
    head[0x240:0x248] = struct.pack("<II", 6, 6 + len(section) // 0x200)
    head[0x403], head[0x404] = 2, 1
    head[0x428:0x450] = struct.pack("<IIQQQQ", 0x1000, 2, 0, 0x20, table, len(section) - table)
    sealed = seal_header(bytes(head)) + section
    with open(path, "wb") as out:
        out.write(pfs0([(hashlib.sha256(sealed).hexdigest()[:32] + ".cnmt.nca", sealed), (digest[:32] + ".nca", plain)]))
    return {"meta": META_ID, "content": digest}


def build(path, packed, meta_type="Application", meta_id_text=META_ID, version=65536, seed=100, section_at=NCA_HEADER):
    contents = [
        # type, name, size
        ("Program", "program.nca", 6 * 1024 * 1024 + 12345),
        ("Data", "data.nca", 3 * 1024 * 1024 + 777),
        ("Control", "control.nca", 0x8000 + 33),
    ]

    files = []  # (name, bytes)
    rows = []   # (type, id, size, hash)

    for index, (kind, name, size) in enumerate(contents):
        plain = nca(name, size, seed + index)
        digest = hashlib.sha256(plain).hexdigest()

        # A content's id is the first 16 bytes of its digest — the format's
        # own rule, and what the package's file name carries
        cid = digest[:32]
        if packed and kind == "Data":
            stored = ncz(plain, section_at)
            files.append((cid + ".ncz", stored))
        else:
            stored = plain
            files.append((cid + ".nca", stored))

        rows.append((kind, cid, len(plain), digest))

    meta_bytes = (b"\0" * 0x3FFF) + bytes([seed - 100])
    meta_digest = hashlib.sha256(meta_bytes).hexdigest()
    meta_id = meta_digest[:32]
    files.insert(0, (meta_id + ".cnmt.nca", meta_bytes))

    xml = ["<ContentMeta>", f"  <Type>{meta_type}</Type>", f"  <Id>{meta_id_text}</Id>", f"  <Version>{version}</Version>",
           "  <RequiredSystemVersion>0</RequiredSystemVersion>"]
    for kind, cid, size, digest in rows:
        xml += ["  <Content>", f"    <Type>{kind}</Type>", f"    <Id>{cid}</Id>", f"    <Size>{size}</Size>",
                f"    <Hash>{digest}</Hash>", "    <KeyGeneration>0</KeyGeneration>", "  </Content>"]
    xml += ["</ContentMeta>", ""]
    files.append((meta_id_text + ".cnmt.xml", "\n".join(xml).encode()))

    files.append((meta_id_text + ".tik", bytes(range(256)) * 3))
    files.append((meta_id_text + ".cert", b"CERT" + bytes([7]) * 0x6FC))

    # A PFS0: header, one 24-byte row per file, the names, then the data
    names = b""
    name_at = []
    for name, _ in files:
        name_at.append(len(names))
        names += name.encode() + b"\0"

    index = 16 + 24 * len(files) + len(names)
    rows_out = b""
    data = b""
    for (name, payload), at in zip(files, name_at):
        rows_out += struct.pack("<QQII", len(data), len(payload), at, 0)
        data += payload

    with open(path, "wb") as out:
        out.write(b"PFS0")
        out.write(struct.pack("<III", len(files), len(names), 0))
        out.write(rows_out)
        out.write(names)
        out.write(data)

    report = {
        "path": path,
        "meta": meta_id_text,
        "contents": [
            {"type": kind, "id": cid, "size": size, "sha256": digest}
            for kind, cid, size, digest in rows
        ],
        "meta_content": {"id": meta_id, "size": len(meta_bytes), "sha256": meta_digest},
        "size": index + len(data),
        "packed": packed,
    }
    return report


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("folder")
    args = parser.parse_args()
    os.makedirs(args.folder, exist_ok=True)

    manifest = {}
    for packed in (False, True):
        name = "packed.nsp" if packed else "plain.nsp"
        made = build(os.path.join(args.folder, name), packed)
        manifest[name] = made
        print(f"{made['path']}: {made['size']} bytes, {len(made['contents'])} contents, meta {made['meta']}")
        for row in made["contents"]:
            print(f"  {row['type']:8} {row['id']} {row['size']} {row['sha256'][:16]}…")

    # The same game's update and an add-on, as a catalogue hands them over
    manifest["update.nsp"] = build(os.path.join(args.folder, "update.nsp"), False, "Patch", "0100000000010800", 196608, 110)
    manifest["addon.nsp"] = build(os.path.join(args.folder, "addon.nsp"), False, "AddOnContent", "0100000000011001", 0, 120)

    # Sections that start before, and after, the part that is compressed
    manifest["early.nsp"] = build(os.path.join(args.folder, "early.nsp"), True, section_at=0xC00)
    manifest["late.nsp"] = build(os.path.join(args.folder, "late.nsp"), True, section_at=0x4200)

    assert aes(bytes(range(16)), bytes.fromhex("00112233445566778899aabbccddeeff")).hex() == "69c4e0d86a7b0430d8cdb78070b4c55a"
    for table in (0x200, 0x4000):
        manifest[f"sealed-{table:x}.nsp"] = build_sealed(os.path.join(args.folder, f"sealed-{table:x}.nsp"), table)
    with open(os.path.join(args.folder, "made-up.keys"), "w") as out:
        out.write("header_key = " + HEADER_KEY.hex() + "\n")

    # Longer than one stretch of a streaming read, twice over
    big = os.path.join(args.folder, "big.nsp")
    data = [("a.nca", body(7, 71 * 1024 * 1024 + 13, False)), ("b.tik", body(8, 704, False)), ("c.nca", body(9, 5 * 1024 * 1024, False))]
    names, rows, at = b"", b"", 0
    for name, payload in data:
        rows += struct.pack("<QQII", at, len(payload), len(names), 0)
        names += name.encode() + b"\0"
        at += len(payload)
    with open(big, "wb") as out:
        out.write(b"PFS0" + struct.pack("<III", len(data), len(names), 0) + rows + names)
        for _, payload in data:
            out.write(payload)
    manifest["big.nsp"] = {"sha256": hashlib.sha256(b"".join(payload for _, payload in data)).hexdigest()}

    # What the tests assert against, rather than re-deriving it from the file
    import json
    with open(os.path.join(args.folder, "manifest.json"), "w") as out:
        json.dump(manifest, out, indent=2)


if __name__ == "__main__":
    sys.exit(main())
