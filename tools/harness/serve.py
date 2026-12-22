#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A server that misbehaves on purpose, for the resume tests.

Serves one file over HTTP/1.1 with what a real package host does — ranges,
Accept-Ranges, Content-Range — and then the things the bad ones do:

  --cut-after N     the connection is dropped after N bytes of every response
                    body (a radio that drops, not a server that says no)
  --cut-at PCT     the same, as a percentage of the whole file
  --no-ranges       Range is ignored: 200 and the whole file, every time
  --lie-ranges      Accept-Ranges: bytes, a 206 with a Content-Range — and the
                    whole file anyway, which is how bytes land in the wrong
                    place without an error anywhere
  --grow-to N       the file this server answers with is N bytes long from the
                    second request on (a release replaced under a download)

Every request is appended to the log file as one JSON line:
  {"n":1,"range":"bytes=0-","status":206,"body":6291456,"cut":false}

Usage: serve.py --file PATH --port 8099 --log PATH [flags]
Printing the bound port on stdout, then "ready", lets a test wait for it.
"""

import argparse
import json
import os
import re
import socket
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CONFIG = argparse.Namespace()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):  # keep the test output readable
        pass

    def handle_one_request(self):
        try:
            super().handle_one_request()
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True

    # ------------------------------------------------------------ helpers --
    def note(self, entry):
        entry["n"] = CONFIG.requests
        with CONFIG.lock:
            with open(CONFIG.log, "a") as out:
                out.write(json.dumps(entry) + "\n")

    def payload(self):
        """The bytes this request is answered with: the file, or the file as
        it is after a release changed it under us."""
        with open(CONFIG.file, "rb") as handle:
            data = handle.read()
        if CONFIG.grow_to and CONFIG.requests > 1:
            if len(data) < CONFIG.grow_to:
                data = data + b"\xa5" * (CONFIG.grow_to - len(data))
            else:
                data = data[: CONFIG.grow_to]
        return data

    def send_body(self, data, start, end, status, headers, cut):
        span = data[start:end + 1]
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(span)))
        if CONFIG.keep_alive:
            self.send_header("Connection", "close")
        self.end_headers()

        sent = 0
        limit = len(span) if cut is None else min(cut, len(span))
        try:
            while sent < limit:
                take = min(65536, limit - sent)
                self.wfile.write(span[sent:sent + take])
                self.wfile.flush()
                sent += take
        except (BrokenPipeError, ConnectionResetError):
            pass
        if cut is not None and cut < len(span):
            # The drop: the socket goes without a finished response, which is
            # what a cut connection looks like to libcurl
            self.close_connection = True
            try:
                self.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            try:
                self.connection.close()
            except OSError:
                pass

    # ----------------------------------------------------------------- get --
    def do_GET(self):
        CONFIG.requests += 1
        data = self.payload()
        total = len(data)
        wanted = self.headers.get("Range")
        entry = {"range": wanted, "file": os.path.basename(CONFIG.file), "size": total}

        cut = None
        if CONFIG.cut_after:
            cut = min(CONFIG.cut_after, total)
        if CONFIG.cut_at:
            cut = max(1, int(total * CONFIG.cut_at / 100.0))

        if wanted and not CONFIG.no_ranges:
            match = re.match(r"bytes=(\d+)-(\d*)", wanted)
            start = int(match.group(1)) if match else 0
            end = int(match.group(2)) if match and match.group(2) else total - 1
            if CONFIG.lie_ranges:
                # "206", a Content-Range for the span that was asked for, and
                # the whole file: the client has no way to tell from headers
                entry.update(status=206, body=total, start=0, end=total - 1, lie=True)
                self.note(entry)
                self.send_body(data, 0, total - 1, 206, [
                    ("Content-Type", "application/octet-stream"),
                    ("Accept-Ranges", "bytes"),
                    ("Content-Range", f"bytes {start}-{end}/{total}"),
                ], cut)
                return

            if start >= total:
                entry.update(status=416, body=0)
                self.note(entry)
                self.send_response(416)
                self.send_header("Content-Range", f"bytes */{total}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return

            end = min(end, total - 1)
            entry.update(status=206, body=end - start + 1, start=start, end=end, cut=cut is not None)
            self.note(entry)
            self.send_body(data, start, end, 206, [
                ("Content-Type", "application/octet-stream"),
                ("Accept-Ranges", "bytes"),
                ("Content-Range", f"bytes {start}-{end}/{total}"),
            ], cut)
            return

        entry.update(status=200, body=total, start=0, end=total - 1, cut=cut is not None,
                     ranges="refused" if CONFIG.no_ranges else "none")
        self.note(entry)
        headers = [("Content-Type", "application/octet-stream")]
        if not CONFIG.no_ranges:
            headers.append(("Accept-Ranges", "bytes"))
        self.send_body(data, 0, total - 1, 200, headers, cut)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--file", required=True)
    parser.add_argument("--port", type=int, default=8099)
    parser.add_argument("--log", required=True)
    parser.add_argument("--cut-after", type=int, default=0)
    parser.add_argument("--cut-at", type=int, default=0)
    parser.add_argument("--no-ranges", action="store_true")
    parser.add_argument("--lie-ranges", action="store_true")
    parser.add_argument("--grow-to", type=int, default=0)
    parser.add_argument("--keep-alive", action="store_true")
    args = parser.parse_args()

    CONFIG.file = args.file
    CONFIG.log = args.log
    CONFIG.cut_after = args.cut_after
    CONFIG.cut_at = args.cut_at
    CONFIG.no_ranges = args.no_ranges
    CONFIG.lie_ranges = args.lie_ranges
    CONFIG.grow_to = args.grow_to
    CONFIG.keep_alive = args.keep_alive
    CONFIG.requests = 0
    CONFIG.lock = threading.Lock()

    open(CONFIG.log, "w").close()
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    server.daemon_threads = True
    print(f"port {server.server_address[1]}", flush=True)
    print("ready", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())
