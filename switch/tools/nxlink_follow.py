#!/usr/bin/env python3
"""Launch an NRO via nxlink -s and keep streaming stdout across HalReturnToFirmware(2) relaunches."""
import argparse
import socket
import subprocess
import sys
import time

NXLINK = "/opt/devkitpro/tools/bin/nxlink"
NXLINK_PORT = 28771


def listen(log_fp=None):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    for _ in range(20):
        try:
            s.bind(("0.0.0.0", NXLINK_PORT))
            break
        except OSError:
            time.sleep(0.05)
    else:
        s.bind(("0.0.0.0", NXLINK_PORT))
    s.listen(4)
    print(f"[nxlink-follow] listening on :{NXLINK_PORT} for relaunch...", flush=True)
    try:
        while True:
            conn, addr = s.accept()
            print(f"[nxlink-follow] connected from {addr[0]}:{addr[1]}", flush=True)
            with conn:
                while True:
                    data = conn.recv(4096)
                    if not data:
                        break
                    sys.stdout.buffer.write(data)
                    sys.stdout.buffer.flush()
                    if log_fp:
                        log_fp.write(data)
                        log_fp.flush()
            print("[nxlink-follow] disconnected, waiting for next relaunch...", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-a", "--address", default="10.0.0.119")
    ap.add_argument("-p", "--path", default="crimsonskies/crimsonskies.nro")
    ap.add_argument("--log", default=None)
    ap.add_argument("--listen-only", action="store_true")
    ap.add_argument("nro", nargs="?", default="out/switch/crimsonskies.nro")
    ap.add_argument("args", nargs="*")
    ns = ap.parse_args()

    log_fp = open(ns.log, "wb") if ns.log else None
    try:
        if not ns.listen_only:
            cmd = [NXLINK, "-s", "-a", ns.address, "-p", ns.path, ns.nro]
            if ns.args:
                cmd += ["--args", " ".join(ns.args)]
            p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            assert p.stdout is not None
            for chunk in iter(lambda: p.stdout.read(4096), b""):
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
                if log_fp:
                    log_fp.write(chunk)
                    log_fp.flush()
            rc = p.wait()
            if rc != 0:
                sys.exit(rc)
        listen(log_fp)
    finally:
        if log_fp:
            log_fp.close()


if __name__ == "__main__":
    main()
