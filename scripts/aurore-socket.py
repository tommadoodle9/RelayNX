#!/usr/bin/env python3
"""Give Aurore's Switch entry point the socket configuration Relay NX wants.

Aurore sizes its socket pools for a menu, not for a download: 2 BSD sessions in
applet mode and a 256 KiB window, which caps a transfer around 1-2 MB/s. This
raises them, and exposes relaySocketBuffers() so the app can say in its log
whether the console accepted the larger buffers or refused them.

Idempotent: running it twice changes nothing.
"""
import pathlib
import sys

WRAPPER = pathlib.Path("extern/aurore/library/lib/platforms/switch/switch_wrapper.c")
NEW_LAYOUT = pathlib.Path("extern/aurore/platforms/switch/src/switch_wrapper.c")

MARK = "relay_socket_buffers"
DECL = """static int nxlink_sock = -1;

/// 1 when the oversized socket buffers were accepted, 0 when they were refused
/// and the defaults kept
int relay_socket_buffers = 0;
int relaySocketBuffers(void) { return relay_socket_buffers; }"""

TITLE_OLD = """        cfg.num_bsd_sessions = AURORE_BSD_SESSIONS; // libnx's default is 3
        cfg.sb_efficiency    = 8; // default is 4
        socketInitialize(&cfg);"""
TITLE_NEW = """        cfg.num_bsd_sessions    = AURORE_BSD_SESSIONS;
        cfg.sb_efficiency       = 8;
        cfg.tcp_rx_buf_max_size = 1024 * 1024;
        cfg.tcp_tx_buf_max_size = 1024 * 1024;
        relay_socket_buffers    = 1;
        if (R_FAILED(socketInitialize(&cfg)))
        {
            relay_socket_buffers = 0;
            cfg                  = *(socketGetDefaultInitConfig());
            cfg.num_bsd_sessions = AURORE_BSD_SESSIONS;
            cfg.sb_efficiency    = 8;
            socketInitialize(&cfg);
        }"""

APPLET_OLD = """        cfg.num_bsd_sessions = AURORE_BSD_SESSIONS_APPLET;
        cfg.sb_efficiency    = 1;
        socketInitialize(&cfg);"""
APPLET_NEW = """        cfg.num_bsd_sessions    = AURORE_BSD_SESSIONS_APPLET;
        cfg.sb_efficiency       = 4;
        cfg.tcp_rx_buf_max_size = 1024 * 1024;
        cfg.tcp_tx_buf_max_size = 1024 * 1024;
        relay_socket_buffers    = 1;
        if (R_FAILED(socketInitialize(&cfg)))
        {
            relay_socket_buffers = 0;
            cfg                  = *(socketGetDefaultInitConfig());
            cfg.num_bsd_sessions = AURORE_BSD_SESSIONS_APPLET;
            socketInitialize(&cfg);
        }"""


def patch(path: pathlib.Path) -> int:
    text = path.read_text(encoding="utf-8")
    if MARK in text:
        return 0
    text = text.replace("static int nxlink_sock = -1;", DECL, 1)
    text = text.replace("#define AURORE_BSD_SESSIONS_APPLET 2", "#define AURORE_BSD_SESSIONS_APPLET 8", 1)
    text = text.replace(TITLE_OLD, TITLE_NEW, 1)
    text = text.replace(APPLET_OLD, APPLET_NEW, 1)
    path.write_text(text, encoding="utf-8")
    return 1


def main() -> int:
    for candidate in (WRAPPER, NEW_LAYOUT):
        if candidate.exists():
            changed = patch(candidate)
            print(f"{candidate}: {'patched' if changed else 'already patched'}")
            return 0
    print("no switch_wrapper.c: run this after fetching Aurore", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
