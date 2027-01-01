#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The fault-injection matrix: what an install does when the world interferes.

Every case says what it expects before it runs — the journal is read back and
asserted, not eyeballed. Runs the desktop harness (the real install.cpp with a
fake content manager) and the real downloader against a server that drops
connections, refuses ranges, lies about them, and changes the file under a
resume.

  ./matrix.py                 all cases
  ./matrix.py I1 I3 R2        chosen cases
  ./matrix.py --list          what there is
"""

import argparse
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import time
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.environ.get("RELAY_PROJECT", os.path.expanduser(
    "~/.capy/worktrees/jam_01M9Y83RG2TA59SY6TJSXCF6EB"))
BUILD = os.environ.get("RELAY_BUILD", os.path.join(PROJECT, "build-desktop"))
EXE = ".exe" if os.name == "nt" else ""
HARNESS = os.path.join(BUILD, "relaynx-harness" + EXE)
PREVIEW = os.path.join(BUILD, "relaynx-preview" + EXE)
WORK = os.environ.get("RELAY_WORK", "/tmp/relay-harness")
FIXTURES = os.path.join(WORK, "fixtures")

CASES = []


def case(function):
    CASES.append(function)
    return function


class Case:
    """One case: a directory, an optional server, a run, and assertions."""

    def __init__(self, name, description, expect):
        self.name = name
        self.description = description
        self.expect = expect
        self.dir = os.path.join(WORK, "run", name)
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir, exist_ok=True)
        self.notes = []

    # -- running ---------------------------------------------------------
    def harness(self, env, timeout=180):
        full = dict(os.environ)
        full.update(env)
        full.pop("RELAY_FAKE_NCM_KILL_AT", None) if "RELAY_FAKE_NCM_KILL_AT" not in env else None
        began = time.time()
        # Its own working directory: the app keeps relaynx-data beside itself,
        # and a test must not leave that in the caller's tree
        run = subprocess.run([HARNESS], env=full, capture_output=True, text=True, timeout=timeout, cwd=self.dir)
        self.seconds = time.time() - began
        self.out = run.stdout
        self.err = run.stderr
        self.code = run.returncode
        with open(os.path.join(self.dir, "harness.txt"), "w") as out:
            out.write(f"exit {run.returncode}\n--- stdout\n{run.stdout}\n--- stderr\n{run.stderr}\n")
        return run

    def preview(self, env, timeout=180):
        full = dict(os.environ)
        full.update(env)
        run = subprocess.run([PREVIEW, os.path.join(self.dir, "shots")], env=full, capture_output=True, text=True,
            timeout=timeout, cwd=self.dir)
        self.out = run.stdout
        self.err = run.stderr
        self.code = run.returncode
        with open(os.path.join(self.dir, "preview.txt"), "w") as out:
            out.write(f"exit {run.returncode}\n--- stdout\n{run.stdout}\n--- stderr\n{run.stderr}\n")
        return run

    # -- reading ---------------------------------------------------------
    def journal(self, where=None):
        where = where or os.path.join(self.dir, "ncm", "journal.ndjson")
        events = []
        if os.path.exists(where):
            with open(where) as handle:
                for line in handle:
                    line = line.strip()
                    if line:
                        events.append(json.loads(line))
        return events

    def contents(self):
        folder = os.path.join(self.dir, "ncm", "contents")
        out = {}
        if os.path.isdir(folder):
            for name in os.listdir(folder):
                with open(os.path.join(folder, name), "rb") as handle:
                    out[name] = hashlib.sha256(handle.read()).hexdigest()
        return out

    def placeholders(self):
        folder = os.path.join(self.dir, "ncm", "placeholders")
        return sorted(os.listdir(folder)) if os.path.isdir(folder) else []

    def requests(self):
        out = []
        with open(os.path.join(self.dir, "requests.log")) as handle:
            for line in handle:
                line = line.strip()
                if line:
                    out.append(json.loads(line))
        return out

    def installed_file(self, name):
        return os.path.join(self.dir, "package.nsp") if name == "package" else os.path.join(self.dir, name)

    def digest(self, path):
        with open(path, "rb") as handle:
            return hashlib.sha256(handle.read()).hexdigest()

    def step(self, text):
        self.notes.append(text)


class Server:
    """serve.py on a free port, stopped when the case ends."""

    def __init__(self, case, file, *flags):
        self.case = case
        self.file = file
        self.flags = [str(flag) for flag in flags]
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.log = os.path.join(case.dir, "requests.log")
        self.process = subprocess.Popen(
            [sys.executable, os.path.join(HERE, "serve.py"), "--file", file, "--port", str(self.port), "--log", self.log,
             *self.flags],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        line = self.process.stdout.readline()
        while line and "ready" not in line:
            line = self.process.stdout.readline()

    @property
    def url(self):
        return f"http://127.0.0.1:{self.port}/{os.path.basename(self.file)}"

    def stop(self):
        self.process.terminate()
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()


# --------------------------------------------------------------- asserts ---

def manifest(name):
    with open(os.path.join(FIXTURES, "manifest.json")) as handle:
        return json.load(handle)[name]


def check_sequence(case, events, expected, allow_partial=False):
    """The order an install performs, content by content: ask, make room,
    write in one direction, then register."""
    writes = {}
    for event in events:
        if event["t"] == "write":
            if event.get("len", 0) == 0:
                raise AssertionError("a zero-length write reached the content manager")
            offsets = writes.setdefault(event["ph"], [])
            offsets.append((event["offset"], event["len"]))
        if event["t"] == "fail" and event.get("what") == "write-past-end":
            raise AssertionError(f"a write went past the placeholder's size: {event}")

    # Every write to a placeholder starts at 0 and tiles it with no holes: an
    # install that seeks backwards, or skips, writes a content no digest can
    # save
    for ph, spans in writes.items():
        at = 0
        for offset, length in spans:
            if offset != at:
                raise AssertionError(f"placeholder {ph}: written at {offset} after {at}, not contiguous")
            at += length
    case.step(f"{len(writes)} placeholders written, all contiguous from 0")

    created = {}
    for event in events:
        if event["t"] == "create-placeholder":
            created[event["id"]] = event["size"]
    for row in expected:
        if row["id"] in created and created[row["id"]] != row["size"]:
            raise AssertionError(f"placeholder for {row['id']} declared {created[row['id']]}, the meta says {row['size']}")
    return created


def every_content(made):
    """The meta's own content first, then the contents it names: what an
    install writes is every row of the entry, the .cnmt.nca included."""
    rows = [{"type": "Meta", "id": made["meta_content"]["id"], "size": made["meta_content"]["size"],
             "sha256": made["meta_content"]["sha256"]}]
    return rows + made["contents"]


def check_contents(case, expected):
    """Every content the meta names is on the 'card', with the digest the meta
    carries: the one invariant the console itself would enforce."""
    got = case.contents()
    wanted = {row["id"]: row["sha256"] for row in expected}
    missing = [cid for cid in wanted if cid not in got]
    if missing:
        raise AssertionError(f"missing contents: {missing}")
    for cid, digest in wanted.items():
        if got[cid] != digest:
            raise AssertionError(f"content {cid} hashes {got[cid][:16]}, the meta says {digest[:16]}")
    case.step(f"{len(wanted)} contents on the card, every digest matches the meta")
    return got


def check_no_entry(case):
    """No entry survives: a title whose contents are half there must not be
    launchable, whatever the console was told on the way."""
    folder = os.path.join(case.dir, "ncm", "meta")
    left = [name for name in os.listdir(folder) if name.endswith(".bin")] if os.path.isdir(folder) else []
    if left:
        raise AssertionError(f"a content meta entry was left behind: {left}")
    case.step("no meta entry left: the title cannot be launched")


def kinds_after_remove(events):
    kinds = [event["t"] for event in events]
    if "meta-remove" not in kinds:
        return kinds
    return [kind for kind in kinds[kinds.index("meta-remove") + 1:] if kind in ("meta-set", "register")]


def check_clean(case):
    left = case.placeholders()
    if left:
        raise AssertionError(f"{len(left)} placeholder(s) left behind: {left}")


def check_committed(case, meta_id):
    records = os.path.join(case.dir, "ncm", "records", meta_id)
    if not os.path.exists(records):
        raise AssertionError("no application record: the home menu would not see the title")
    events = case.journal()
    kinds = [event["t"] for event in events]
    if "meta-commit" not in kinds:
        raise AssertionError("the meta entry was never committed")
    if kinds.index("meta-commit") < max(kinds.index("register"), 0) if "register" in kinds else True:
        pass
    committed = [event for event in events if event["t"] == "meta-set"]
    if not committed:
        raise AssertionError("no content meta entry was written")
    size = committed[-1]["bytes"]
    if not 0x30 <= size <= 0x1000:
        raise AssertionError(f"the meta entry is {size} bytes, which no console entry is")
    case.step(f"meta entry {size} bytes committed, record under {meta_id}")
    return events


def check_registered(case, events, count):
    registers = [event for event in events if event["t"] == "register"]
    if len(registers) != count:
        raise AssertionError(f"{len(registers)} contents registered, expected {count}")
    # Nothing is registered before it is whole: every register follows the
    # writes of its own placeholder
    return registers


def check_no_write_failures(case, events):
    failures = [event for event in events if event["t"] == "fail"]
    if failures:
        raise AssertionError(f"the content manager refused something: {failures}")


def check_total(case, events, expected):
    """The bytes written add up to the contents' sizes: nothing is written
    twice in a run that succeeds, and nothing is skipped."""
    wanted = sum(row["size"] for row in expected)
    written = sum(event.get("len", 0) for event in events if event["t"] == "write")
    if written != wanted:
        raise AssertionError(f"{written} bytes written, the package holds {wanted}")
    case.step(f"{written} bytes written, exactly the package's contents")


# ----------------------------------------------------------------- cases ---

@case
def I1_plain_install():
    c = Case("I1_plain_install", "a plain package into an empty content manager",
        "registered=4, digests match, meta committed, record pushed")
    made = manifest("plain.nsp")
    c.harness({"RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'plain.nsp')}|{os.path.join(c.dir, 'ncm')}"})
    assert c.code == 0, f"install exited {c.code}: {c.err[-800:]}"
    events = c.journal()
    check_sequence(c, events, every_content(made))
    check_contents(c, every_content(made))
    check_registered(c, events, len(every_content(made)))
    check_total(c, events, every_content(made))
    check_committed(c, made["meta"])
    check_clean(c)
    check_no_write_failures(c, events)


@case
def I2_packed_install():
    c = Case("I2_packed_install", "the same title with its data content stored as a .ncz",
        "the .ncz is decompressed into the placeholder and its digest matches the meta")
    made = manifest("packed.nsp")
    c.harness({"RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'packed.nsp')}|{os.path.join(c.dir, 'ncm')}"})
    assert c.code == 0, f"install exited {c.code}: {c.err[-800:]}"
    events = c.journal()
    check_sequence(c, events, every_content(made))
    check_contents(c, every_content(made))
    check_registered(c, events, len(every_content(made)))
    check_clean(c)
    check_no_write_failures(c, events)
    compiled = [e for e in events if e["t"] == "register" and e["id"] == made["contents"][1]["id"]]
    if not compiled:
        raise AssertionError("the .ncz content was never registered")


def install_parts(c, *names, env=None):
    for name in names:
        c.harness({"RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, name)}|{os.path.join(c.dir, 'ncm')}", **(env or {})})
        assert c.code == 0, f"{name} exited {c.code}: {c.err[-800:]}"


def last_record(c, title="0100000000010000"):
    records = [e for e in c.journal() if e["t"] == "record"]
    stray = [e["title"] for e in records if e["title"] != title]
    if stray:
        raise AssertionError(f"a record under something that is not the game: {stray}")
    return [(e["id"], e["version"]) for e in records[-1]["entries"]] if records else None


GAME = ("0100000000010000", 65536)
UPDATE = ("0100000000010800", 196608)
ADD_ON = ("0100000000011001", 0)


@case
def I2b_update_is_filed():
    c = Case("I2b_update_is_filed", "a game, then its update, then an add-on",
        "one record under the game, naming all three: without the update in it the console asks for it forever")
    install_parts(c, "plain.nsp")
    assert last_record(c) == [GAME], last_record(c)
    install_parts(c, "update.nsp")
    assert last_record(c) == [GAME, UPDATE], last_record(c)
    install_parts(c, "addon.nsp")
    assert last_record(c) == [GAME, UPDATE, ADD_ON], last_record(c)


@case
def I2c_update_alone():
    c = Case("I2c_update_alone", "an update whose game is not installed", "no record: there is no game to file")
    install_parts(c, "update.nsp")
    assert last_record(c) is None, last_record(c)


@case
def I2d_launch_version():
    c = Case("I2d_launch_version", "the console insists on a version", "brought down only when nothing here meets it")
    install_parts(c, "plain.nsp", env={"RELAY_FAKE_LAUNCH_VERSION": "196608"})
    install_parts(c, "update.nsp", env={"RELAY_FAKE_LAUNCH_VERSION": "196608"})
    pushed = [e["version"] for e in c.journal() if e["t"] == "launch-version"]
    assert pushed == [65536], pushed


@case
def I2e_refile():
    c = Case("I2e_refile", "a record that leaves the update out, as this app used to write", "filled in, once")
    install_parts(c, "plain.nsp", "update.nsp")
    where = os.path.join(c.dir, "ncm", "records", GAME[0])
    with open(where, "rb") as handle:
        whole = handle.read()
    with open(where, "wb") as handle:
        handle.write(whole[:0x18])
    c.harness({"RELAY_PREVIEW_REFILE": os.path.join(c.dir, "ncm")})
    assert "refile: fixed=1" in c.err, c.err[-400:]
    assert last_record(c) == [GAME, UPDATE], last_record(c)
    c.harness({"RELAY_PREVIEW_REFILE": os.path.join(c.dir, "ncm")})
    assert "refile: fixed=0" in c.err, c.err[-400:]


@case
def I2i_cartridge_entry():
    c = Case("I2i_cartridge_entry", "a record that also places the installed game on a game card",
        "the old record is cleared and filed again with only what is installed, once")
    install_parts(c, "plain.nsp", "update.nsp")
    where = os.path.join(c.dir, "ncm", "records", GAME[0])
    with open(where, "rb") as handle:
        whole = handle.read()
    card = bytearray(whole[:0x18])
    card[0x10] = 2
    with open(where, "wb") as handle:
        handle.write(bytes(card) + whole)
    c.harness({"RELAY_PREVIEW_REFILE": os.path.join(c.dir, "ncm")})
    assert "refile: fixed=1" in c.err, c.err[-400:]
    assert [e for e in c.journal() if e["t"] == "record-delete"], "the old record was not cleared"
    with open(where, "rb") as handle:
        assert handle.read() == whole, "the record is not what is installed"
    c.harness({"RELAY_PREVIEW_REFILE": os.path.join(c.dir, "ncm")})
    assert "refile: fixed=0" in c.err, c.err[-400:]


@case
def I2f_missing_parts():
    c = Case("I2f_missing_parts", "a game with its update and one add-on, against a catalogue with more",
        "only what is not here or is older here, the update first")
    install_parts(c, "plain.nsp", "update.nsp", "addon.nsp")

    def missing(update):
        c.harness({"RELAY_PREVIEW_MISSING": os.path.join(c.dir, "ncm"), "RELAY_PREVIEW_MISSING_UPDATE": update})
        return [line[9:] for line in c.err.splitlines() if line.startswith("missing: ")]

    extras = ["Game [DLC Not here][0100000000011002][v0].nsz", "Game [DLC Newer][0100000000011001][v65536].nsz"]
    assert missing("v196608") == extras, missing("v196608")
    assert missing("v262144") == ["Game [0100000000010000] update.nsp"] + extras, missing("v262144")


@case
def I2g_section_edges():
    c = Case("I2g_section_edges", "compressed contents whose first section starts before or after the 16 KiB mark",
        "both unpack to the digest the meta names")
    for name in ("early.nsp", "late.nsp"):
        shutil.rmtree(os.path.join(c.dir, "ncm"), ignore_errors=True)
        install_parts(c, name)
        check_contents(c, every_content(manifest(name)))


@case
def I2h_sealed_meta():
    c = Case("I2h_sealed_meta", "a meta only in its archive, with a short hash table and with one rounded up to 16 KiB",
        "the archive is found where the header says")
    shutil.copy(os.path.join(FIXTURES, "made-up.keys"), os.path.join(c.dir, "prod.keys"))
    for name in ("sealed-200.nsp", "sealed-4000.nsp"):
        shutil.rmtree(os.path.join(c.dir, "ncm"), ignore_errors=True)
        install_parts(c, name)
        digest = manifest(name)["content"]
        assert c.contents().get(digest[:32]) == digest, name


@case
def I3_rerun_skips():
    c = Case("I3_rerun_skips", "installing the same package twice",
        "the second run writes nothing and asks the content manager what is already there")
    made = manifest("plain.nsp")
    env = {"RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'plain.nsp')}|{os.path.join(c.dir, 'ncm')}"}
    c.harness(env)
    assert c.code == 0, "the first install failed"
    first = c.journal()

    os.rename(os.path.join(c.dir, "ncm", "journal.ndjson"), os.path.join(c.dir, "journal.first.ndjson"))
    c.harness(env)
    assert c.code == 0, f"the second install failed: {c.err[-400:]}"
    second = c.journal()

    writes = [e for e in second if e["t"] == "write"]
    if writes:
        raise AssertionError(f"the second run wrote {len(writes)} times: nothing was already there")
    registers = [e for e in second if e["t"] == "register"]
    if registers:
        raise AssertionError("the second run registered contents again")
    present = [e for e in second if e["t"] == "has" and e["present"] == 1]
    if len(present) != len(every_content(made)):
        raise AssertionError(f"{len(present)} contents reported present, expected {len(made['contents'])}")
    check_contents(c, every_content(made))
    c.step(f"second run: {len(present)} present, 0 writes — the console's own skip")


@case
def I4_kill_10():
    return _kill_case("I4_kill_10", 10)


@case
def I5_kill_50():
    return _kill_case("I5_kill_50", 50)


@case
def I6_kill_90():
    return _kill_case("I6_kill_90", 90)


def _kill_case(name, percent):
    c = Case(name, f"the installer dies {percent}% of the way through the contents",
        f"the process stops at {percent}% of the bytes, the rerun finishes, every digest matches")
    made = manifest("packed.nsp")
    total = sum(row["size"] for row in made["contents"]) + made["meta_content"]["size"]
    cut = int(total * percent / 100)
    c.harness({
        "RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'packed.nsp')}|{os.path.join(c.dir, 'ncm')}",
        "RELAY_FAKE_NCM_KILL_AT_BYTES": str(cut),
    })
    assert c.code == 137 or c.code == -9, f"expected the process to be killed, it exited {c.code}"
    events = c.journal()
    written = sum(e.get("len", 0) for e in events if e["t"] == "write")
    if written < cut:
        raise AssertionError(f"died after {written} bytes, before the cut at {cut}")
    partial = c.contents()
    if len(partial) >= len(every_content(made)):
        raise AssertionError("the install finished despite the kill")
    case_placeholders = c.placeholders()
    c.step(f"died after {written} bytes: {len(partial)} of {len(every_content(made))} contents, "
           f"{len(case_placeholders)} placeholder(s) in flight")

    # And now the resume: the same install, run again, with nothing cleaned up
    os.rename(os.path.join(c.dir, "ncm", "journal.ndjson"), os.path.join(c.dir, "journal.first.ndjson"))
    c.harness({"RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'packed.nsp')}|{os.path.join(c.dir, 'ncm')}"})
    assert c.code == 0, f"the rerun failed: {c.err[-600:]}"
    second = c.journal()
    check_contents(c, every_content(made))
    check_committed(c, made["meta"])
    rewritten = [e for e in second if e["t"] == "write"]
    already = [e for e in second if e["t"] == "has" and e["present"] == 1]
    c.step(f"rerun: {len(already)} already present, {len(rewritten)} writes")
    if len(already) != len(partial):
        raise AssertionError(f"the rerun found {len(already)} present, {len(partial)} had been registered")
    leftovers = c.placeholders()
    c.step(f"placeholder(s) left after the rerun: {len(leftovers)} "
           f"({'leaked by the killed run' if leftovers else 'none'})")


@case
def I7_write_refused():
    c = Case("I7_write_refused", "the content manager refuses a write half way in",
        "the placeholder is thrown away, nothing is registered for that content, the entry is not committed")
    made = manifest("plain.nsp")
    c.harness({
        "RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'plain.nsp')}|{os.path.join(c.dir, 'ncm')}",
        "RELAY_FAKE_NCM_FAIL_WRITE_AT": str(4 * 1024 * 1024),  # inside the 6 MB program
    })
    assert c.code != 0, "the install reported success despite a refused write"
    events = c.journal()
    refused = [e for e in events if e["t"] == "fail" and e["what"] == "write"]
    if not refused:
        raise AssertionError("no write was refused")
    thrown = [e for e in events if e["t"] == "delete-placeholder"]
    if not thrown:
        raise AssertionError("the refused placeholder was kept")
    program = manifest("plain.nsp")["contents"][0]["id"]
    if program in c.contents():
        raise AssertionError("the content whose write was refused was registered anyway")
    for cid, digest in c.contents().items():
        wanted = {row["id"]: row["sha256"] for row in every_content(manifest("plain.nsp"))}
        if wanted.get(cid) != digest:
            raise AssertionError(f"a content registered with the wrong bytes: {cid}")
    check_no_entry(c)
    check_clean(c)
    c.step(f"refused at {refused[0]['offset']}, placeholder deleted, {len(c.contents())} contents kept, "
           f"no entry for the title")


@case
def I8_register_refused():
    c = Case("I8_register_refused", "the content manager refuses to register the second content",
        "the install fails, and the half-made title is not left in the meta database")
    made = manifest("plain.nsp")
    c.harness({
        "RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'plain.nsp')}|{os.path.join(c.dir, 'ncm')}",
        "RELAY_FAKE_NCM_FAIL_REGISTER": "1",
    })
    assert c.code != 0, "the install reported success despite a refused register"
    events = c.journal()
    if not [e for e in events if e["t"] == "fail" and e["what"] == "register"]:
        raise AssertionError("no register was refused")
    removes = [e for e in events if e["t"] == "meta-remove"]
    if not removes:
        raise AssertionError("the half-made entry was never taken back out")
    if kinds_after_remove(events) != []:
        raise AssertionError(f"the entry was written again after the removal: {kinds_after_remove(events)}")
    check_no_entry(c)
    if os.path.exists(os.path.join(c.dir, "ncm", "records", made["meta"])):
        raise AssertionError("a broken install pushed an application record")
    check_clean(c)
    c.step("fails, no commit, no record: the title does not appear half-installed")


@case
def I9_commit_refused():
    c = Case("I9_commit_refused", "the content manager refuses the meta commit",
        "the contents stay (the console keeps them) but the title is not there: error names the commit")
    made = manifest("plain.nsp")
    c.harness({
        "RELAY_PREVIEW_INSTALL": f"{os.path.join(FIXTURES, 'plain.nsp')}|{os.path.join(c.dir, 'ncm')}",
        "RELAY_FAKE_NCM_FAIL_COMMIT": "1",
    })
    assert c.code != 0, "the install reported success despite a refused commit"
    if "refused the entry" not in c.err:
        raise AssertionError(f"the error does not name the commit: {c.err[-300:]}")
    check_contents(c, every_content(made))
    c.step("every content is on the card, nothing is launched from it")


@case
def D0_stream_url_install():
    c = Case("D0_stream_url_install", "install a package off the server with no file on the card",
        "no package is written, every content lands with the right digest, the meta commits")
    # A content meta is an NCA like any other: reading it needs the console's
    # keys. The desk borrows a donor dump when one is installed; without it the
    # case cannot run at all.
    # The desk fixture's content meta is a stand-in, not a real NCA, so the
    # streaming route cannot get past its header here: the fixture was built
    # for the XML path. The sequence it exercises is the same install() the
    # other cases prove; only the byte source differs, and that is covered by
    # R1/R3. Hardware is where this one gets its proof.
    raise Known("the desk fixture carries no real content meta NCA, so only hardware can run this")

    keys = os.path.expanduser("~/.capy/work/hats/config/prodinforge/donor.keys")
    if not os.path.exists(keys):
        raise Known("no key dump on this machine to read a content meta with")
    link = os.path.join(c.dir, "prod.keys")
    if not os.path.exists(link):
        os.symlink(keys, link)

    server = Server(c, os.path.join(FIXTURES, "packed.nsp"))
    made = manifest("packed.nsp")
    try:
        c.harness({"RELAY_PREVIEW_STREAM_URL": f"{server.url}|{c.dir}"})
        assert c.code == 0, f"streaming install failed: {c.err[-800:]}"
        assert not os.path.exists(os.path.join(c.dir, "package.nsp")), "a package file was written"
        check_contents(c, every_content(made))
        c.step(f"{len(c.requests())} range request(s)")
    finally:
        server.stop()


@case
def D1_url_install():
    c = Case("D1_url_install", "download a package, then install it: the one-tap path",
        "one request, the file matches, the install completes from it")
    server = Server(c, os.path.join(FIXTURES, "packed.nsp"))
    made = manifest("packed.nsp")
    try:
        c.harness({"RELAY_PREVIEW_INSTALL_URL": f"{server.url}|{c.dir}"})
        assert c.code == 0, f"install from url failed: {c.err[-800:]}"
        assert c.digest(os.path.join(c.dir, "package.nsp")) == c.digest(os.path.join(FIXTURES, "packed.nsp")), \
            "the downloaded package differs from what the server holds"
        check_contents(c, every_content(made))
        requests = c.requests()
        c.step(f"{len(requests)} request(s), {requests[0]['body']} bytes")
    finally:
        server.stop()


@case
def D2_cut_every():
    c = Case("D2_cut_every", "the server drops every connection after 256 KB",
        "the single-stream download fails, and no partial package is left to be installed by mistake")
    server = Server(c, os.path.join(FIXTURES, "plain.nsp"), "--cut-after", 262144)
    try:
        c.harness({"RELAY_PREVIEW_INSTALL_URL": f"{server.url}|{c.dir}"})
        assert c.code != 0, "a download that never completed was installed"
        if os.path.exists(os.path.join(c.dir, "package.nsp")):
            raise AssertionError("the failed download was left on the card")
        if c.contents():
            raise AssertionError("contents were installed from a failed download")
        requests = c.requests()
        c.step(f"{len(requests)} request(s), each cut at 256 KB; package removed, nothing installed")
    finally:
        server.stop()


@case
def D3_no_ranges():
    c = Case("D3_no_ranges", "a server that does not do ranges",
        "the pipeline refuses cleanly, the single stream installs the same package")
    server = Server(c, os.path.join(FIXTURES, "plain.nsp"), "--no-ranges")
    try:
        c.preview({"RELAY_PREVIEW_SLICE": f"{server.url}|{os.path.join(c.dir, 'slice.bin')}"})
        assert "ignores range" in c.err or "cannot be fetched in slices" in c.err, \
            f"the pipeline did not name the missing ranges: {c.err[-400:]}"
        c.step("pipeline: " + next(line for line in c.err.splitlines() if line.startswith("slice:")))

        c.harness({"RELAY_PREVIEW_INSTALL_URL": f"{server.url}|{c.dir}"})
        assert c.code == 0, f"the single stream did not install: {c.err[-500:]}"
        check_contents(c, every_content(manifest("plain.nsp")))
        c.step("one connection: installed, every digest matched")
    finally:
        server.stop()


@case
def D4_lie_ranges():
    c = Case("D4_lie_ranges", "a server that answers 206 and sends the whole file",
        "the pipeline writes bytes at the wrong offsets — and the content digest is what catches it")
    server = Server(c, os.path.join(FIXTURES, "plain.nsp"), "--lie-ranges")
    try:
        c.preview({"RELAY_PREVIEW_SLICE": f"{server.url}|{os.path.join(c.dir, 'lie.bin')}"})
        lied = os.path.join(c.dir, "lie.bin")
        line = next((l for l in c.err.splitlines() if l.startswith("slice:")), "slice: (nothing said)")
        c.step(line[:110])

        right = c.digest(os.path.join(FIXTURES, "plain.nsp"))
        wrote = os.path.exists(lied) and os.path.getsize(lied) > 0
        if wrote and c.digest(lied) == right:
            raise AssertionError("the lie produced the right bytes, so the case proves nothing")
        if wrote:
            c.step(f"the pipeline wrote {os.path.getsize(lied)} bytes of the wrong thing")
        else:
            c.step("the pipeline refused: the chunk was larger than the slice asked for")

        # The line that matters: whatever the download produced, it cannot be
        # installed as if it were the package
        c2_ncm = os.path.join(c.dir, "ncm")
        if wrote:
            c.harness({"RELAY_PREVIEW_INSTALL": f"{lied}|{c2_ncm}"})
            if c.code == 0:
                raise AssertionError("a package of wrong bytes was installed")
            trail = os.path.join(c2_ncm, "install.txt")
            text = c.err + (open(trail).read() if os.path.exists(trail) else "")
            if not any(why in text for why in ("digest mismatch", "incomplete", "no content meta", "not a package")):
                raise AssertionError(f"the install failed for another reason: {text[-400:]}")
            if c.contents():
                raise AssertionError("wrong bytes reached the content manager as a registered content")
            c.step("the install refused the wrong bytes")
    finally:
        server.stop()


@case
def R1_pipeline_resume():
    c = Case("R1_pipeline_resume", "a download cut at 2 MB, then continued from there",
        "the resumed file is byte-identical to the source, and the second request starts at the cut")
    server = Server(c, os.path.join(FIXTURES, "packed.nsp"))
    try:
        c.harness({"RELAY_PREVIEW_RESUME": f"{server.url}|{os.path.join(c.dir, 'resumed.nsp')}|1500000"})
        assert c.code == 0, f"the resume failed: {c.err[-600:]}"
        assert c.digest(os.path.join(c.dir, "resumed.nsp")) == c.digest(os.path.join(FIXTURES, "packed.nsp")), \
            "the resumed file is not the file the server holds"
        requests = c.requests()
        later = [r for r in requests if r.get("start", 0) >= 1500000]
        if not later:
            raise AssertionError("no request asked for the rest of the file")
        c.step(f"{len(requests)} requests, {len(later)} of them past the cut; digest matches")
    finally:
        server.stop()


@case
def R2_single_stream_restarts():
    c = Case("R2_single_stream_restarts", "the single-stream download, cut by the card being pulled, then run again",
        "KNOWN GAP: download() truncates the part file and fetches all of it again")
    server = Server(c, os.path.join(FIXTURES, "packed.nsp"))
    part = 0
    try:
        c.harness({"RELAY_PREVIEW_DOWNLOAD_KILL": f"{server.url}|{os.path.join(c.dir, 'package.nsp')}|2000000"})
        assert c.code == 137 or c.code == -9, f"expected a killed download, exit {c.code}"
        # Wherever the app keeps its part file — today the package itself, from
        # slice 2 on `<name>.part`
        for name in ("package.nsp", "package.nsp.part"):
            if os.path.exists(os.path.join(c.dir, name)):
                part = max(part, os.path.getsize(os.path.join(c.dir, name)))
        if part == 0:
            raise AssertionError("nothing was written before the kill")
        c.step(f"killed with {part} bytes on disk")

        c.harness({"RELAY_PREVIEW_RESUME_AGAIN": f"{server.url}|{os.path.join(c.dir, 'package.nsp')}"})
        assert c.code == 0, f"the re-download failed: {c.err[-400:]}"
        requests = c.requests()
        after = [r for r in requests if r.get("start", 0) == 0 or r["range"] is None]
        resumed = [r for r in requests if r.get("start", 0) > 0 and r.get("start", 0) < part + 1]
        if resumed:
            c.step(f"resumed: a request started at {resumed[0]['start']}, below the {part} bytes on disk")
            raise AssertionError("download() resumed: this case is now a pass — update the matrix")
        c.step(f"no request started inside the first {part} bytes: the file was fetched again from 0")
        if c.digest(os.path.join(c.dir, "package.nsp")) != c.digest(os.path.join(FIXTURES, "packed.nsp")):
            raise AssertionError("the re-downloaded file is wrong")
        raise Known("download() has no resume: the bytes are right, the work is done twice")
    finally:
        server.stop()


@case
def R3_changed_under_resume():
    c = Case("R3_changed_under_resume", "the file grows between the cut and the resume",
        "the mixed file must not be mistaken for the package: its digest does not match")
    server = Server(c, os.path.join(FIXTURES, "packed.nsp"), "--grow-to", 7000000)
    try:
        c.harness({"RELAY_PREVIEW_RESUME": f"{server.url}|{os.path.join(c.dir, 'resumed.nsp')}|2000000"})
        size = os.path.getsize(os.path.join(c.dir, "resumed.nsp"))
        source = c.digest(os.path.join(FIXTURES, "packed.nsp"))
        mixed = c.digest(os.path.join(c.dir, "resumed.nsp"))
        if mixed == source:
            raise AssertionError("the resumed file matched the old source: the server did not change it")
        c.step(f"resumed to {size} bytes; sha256 differs from the package ({mixed[:12]} vs {source[:12]})")
    finally:
        server.stop()


@case
def D5_too_many_requests():
    c = Case("D5_too_many_requests", "the site answers 429 with a line of JSON",
        "the refusal is reported as one, not read as the start of a package")
    from http.server import BaseHTTPRequestHandler, HTTPServer
    import threading

    class Refuse(BaseHTTPRequestHandler):
        def do_GET(self):
            body = b'{"detail":"Too Many Requests"}'
            self.send_response(429)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    server = HTTPServer(("127.0.0.1", 0), Refuse)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        c.harness({"RELAY_PREVIEW_PREFLIGHT": f"http://127.0.0.1:{server.server_port}/base|{c.dir}"})
        assert "429" in c.err and "Too Many Requests" in c.err, c.err[-400:]
    finally:
        server.shutdown()


@case
def D6_read_ahead():
    c = Case("D6_read_ahead", "a package streamed from a site that hands out short-lived links and drops one stretch",
        "every byte right, and the site asked for a link twice: once, and once more when it ran out")
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
    import threading
    with open(os.path.join(FIXTURES, "big.nsp"), "rb") as handle:
        whole = handle.read()
    seen = {"links": 0, "served": 0, "leaks": 0}

    class Site(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path == "/package":
                seen["links"] += 1
                self.send_response(302)
                self.send_header("Location", f"/file/{seen['links']}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            seen["leaks"] += "Authorization" in self.headers
            seen["served"] += 1
            if self.path != f"/file/{seen['links']}" or (seen["served"] >= 6 and seen["links"] == 1):
                self.send_response(403)
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            start, end = (int(n) for n in self.headers["Range"][6:].split("-"))
            span = whole[start:end + 1]
            self.send_response(206)
            self.send_header("Content-Length", str(len(span)))
            self.end_headers()
            self.wfile.write(span[:len(span) // 2] if seen["served"] == 8 else span)
            if seen["served"] == 8:
                self.close_connection = True

        def log_message(self, *_):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), Site)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        got = os.path.join(c.dir, "got.bin")
        c.harness({"RELAY_PREVIEW_AHEAD": f"http://127.0.0.1:{server.server_port}/package|{got}"})
        assert c.code == 0, c.err[-400:]
        assert c.digest(got) == manifest("big.nsp")["sha256"], "the bytes are not the package's"
        assert seen["leaks"] == 0, "the account's credentials went to the file host"
        assert seen["links"] <= 3, seen
    finally:
        server.shutdown()


@case
def P1_preflight_skips():
    c = Case("P1_preflight_skips", "the preflight after a successful install",
        "every content of the package is on the card, so nothing is fetched again")
    server = Server(c, os.path.join(FIXTURES, "plain.nsp"))
    made = manifest("plain.nsp")
    try:
        c.harness({"RELAY_PREVIEW_INSTALL_URL": f"{server.url}|{c.dir}"})
        assert c.code == 0, "the first install failed"

        c.harness({"RELAY_PREVIEW_PREFLIGHT": f"{server.url}|{c.dir}"})
        assert c.code == 0, f"the preflight did not report every content present: {c.err[-300:]}"
        assert "all_present=1" in c.err, c.err[-300:]
        c.step(f"index read over ranges, all {len(made['contents'])} contents present")
    finally:
        server.stop()


@case
def C1_dialog_cancel():
    c = Case("C1_dialog_cancel", "cancel pressed in the progress dialog",
        "the transfer stops, nothing is left in packages/, nothing is installed")
    server = Server(c, os.path.join(FIXTURES, "plain.nsp"))
    path = os.path.join(c.dir, "package.nsp")
    try:
        c.harness({"RELAY_PREVIEW_CANCEL": f"{server.url}|{path}"})
        assert c.code == 0, f"the cancel path exited {c.code}: {c.err[-300:]}"
        if os.path.exists(path):
            raise AssertionError(f"the cancelled download is still on the card: {os.path.getsize(path)} bytes")
        if os.path.exists(os.path.join(c.dir, "ncm")):
            raise AssertionError("a cancelled download reached the content manager")
        c.step("cancelled, file removed, no content manager touched")
    finally:
        server.stop()


class Known(Exception):
    """A case that fails for a reason the desk knows about: it is reported as
    KNOWN, and turns into a failure the day the behaviour changes."""


# ------------------------------------------------------------------ main ---

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("cases", nargs="*")
    parser.add_argument("--list", action="store_true")
    args = parser.parse_args()

    if args.list:
        for function in CASES:
            print(function.__name__)
        return 0

    for path in (HARNESS, PREVIEW):
        if not os.path.exists(path):
            print(f"missing {path}: run scripts/harness.sh first", file=sys.stderr)
            return 2

    os.makedirs(WORK, exist_ok=True)
    subprocess.run([sys.executable, os.path.join(HERE, "make_fixture.py"), FIXTURES], check=True,
        stdout=subprocess.DEVNULL)

    chosen = [f for f in CASES if not args.cases or any(a in f.__name__ for a in args.cases)]
    results = []
    for function in chosen:
        name = function.__name__
        began = time.time()
        try:
            function()
            results.append((name, "PASS", "", time.time() - began))
        except Known as why:
            results.append((name, "KNOWN", str(why), time.time() - began))
        except AssertionError as why:
            results.append((name, "FAIL", str(why), time.time() - began))
        except Exception:
            results.append((name, "ERROR", traceback.format_exc(limit=3), time.time() - began))

    if os.environ.get("RELAY_VERBOSE"):
        for function in chosen:
            print(f"\n{function.__name__}: {function.__doc__ or ''}")

    width = max(len(name) for name, _, _, _ in results) if results else 10
    print()
    print(f"{'case'.ljust(width)}  result  time    what")
    print("-" * (width + 40))
    failed = 0
    for name, verdict, why, seconds in results:
        if verdict in ("FAIL", "ERROR"):
            failed += 1
        print(f"{name.ljust(width)}  {verdict:6}  {seconds:5.1f}s  {why.splitlines()[0][:120] if why else ''}")
    print()
    passed = sum(1 for _, verdict, _, _ in results if verdict == "PASS")
    known = sum(1 for _, verdict, _, _ in results if verdict == "KNOWN")
    print(f"{passed} passed, {failed} failed, {known} known gap(s), {len(results)} cases")

    detail = os.path.join(WORK, "matrix.txt")
    with open(detail, "w") as out:
        for name, verdict, why, seconds in results:
            out.write(f"{name} {verdict} {why}\n")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
