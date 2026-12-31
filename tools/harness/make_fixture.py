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


def ncz(nca_bytes):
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
    out.write(struct.pack("<QQQ", NCA_HEADER, len(plain), 1))  # crypto=none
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


def build(path, packed, meta_type="Application", meta_id_text=META_ID, version=65536, seed=100):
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
            stored = ncz(plain)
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
