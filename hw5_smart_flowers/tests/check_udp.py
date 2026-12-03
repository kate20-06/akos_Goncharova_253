"""Functional checks for the UDP flower simulation."""

import os
import signal
import socket
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ENV = dict(os.environ, SMART_FLOWERS_TICK_MS="10")


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def start(name, port, *args):
    return subprocess.Popen(
        [str(ROOT / "build" / name), "127.0.0.1", str(port), *map(str, args)],
        cwd=ROOT, env=ENV, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, text=True,
    )


def finish(proc, expected=0, timeout=25):
    try:
        out, err = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.communicate()
        raise AssertionError(f"Process did not finish: {proc.args}")
    assert proc.returncode == expected, (proc.args, proc.returncode, err)
    return out


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
    try:
        proc.communicate(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.communicate()


def check_workers():
    port = free_port()
    server = start("server", port, ROOT / "tests/one_flower.cfg")
    flower = gardener = observer = None
    try:
        time.sleep(0.25)
        assert server.poll() is None, "Server started without workers"
        observer = start("observer", port)
        flower = start("flower", port, 1)
        time.sleep(0.25)
        assert server.poll() is None, "Server started without gardener"
        gardener = start("gardener", port, 1)
        assert "FINISH" in finish(flower)
        assert "FINISH" in finish(gardener)
        assert "SNAPSHOT" in finish(observer)
        assert "ИТОГОВАЯ СТАТИСТИКА" in finish(server)
        print("PASS workers and observer")
    finally:
        for p in (observer, flower, gardener, server):
            if p is not None:
                stop(p)


def check_reconnect():
    port = free_port()
    server = start("server", port, ROOT / "tests/one_flower.cfg")
    flower = gardener = first = second = None
    try:
        time.sleep(0.1)
        flower = start("flower", port, 1)
        first = start("observer", port)
        second = start("observer", port)
        time.sleep(0.3)
        duplicate = start("flower", port, 1)
        assert "ERROR" in finish(duplicate, expected=1)
        invalid = start("gardener", port, 99)
        assert "ERROR" in finish(invalid, expected=1)
        stop(flower)
        stop(first)
        time.sleep(0.15)
        assert server.poll() is None
        flower = start("flower", port, 1)
        first = start("observer", port)
        gardener = start("gardener", port, 1)
        assert "FINISH" in finish(flower)
        assert "FINISH" in finish(gardener)
        assert "SNAPSHOT" in finish(first)
        assert "SNAPSHOT" in finish(second)
        finish(server)
        print("PASS reconnect and duplicate registrations")
    finally:
        for p in (first, second, flower, gardener, server):
            if p is not None:
                stop(p)


def check_scenarios():
    for config in sorted((ROOT / "tests").glob("*.cfg")):
        with open(os.devnull, "w") as sink:
            proc = subprocess.run(
                ["bash", "scripts/run_demo.sh", str(config), str(free_port())],
                cwd=ROOT, env=ENV, stdout=sink, stderr=subprocess.PIPE,
                text=True, timeout=90,
            )
        assert proc.returncode == 0, (config.name, proc.stderr)
        print("PASS", config.name)


if __name__ == "__main__":
    check_workers()
    check_reconnect()
    check_scenarios()
