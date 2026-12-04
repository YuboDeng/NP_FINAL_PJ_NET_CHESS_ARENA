#!/usr/bin/env python3
"""TCP transport regression tests. Builds an isolated C++ echo fixture.
Run from server/: python3 tests/test_tcpserv.py
No application, JSON protocol, or database required.
"""
import argparse
import contextlib
import os
from pathlib import Path
import select
import socket
import subprocess
import tempfile
import time

CPP = r'''
#include "tcp_serv.hpp"
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <optional>

class test_server : public tcp_serv {
    std::unordered_map<connid, unsigned> disconnected;
    unsigned marks = 0;
    std::optional<connid> tick_target;
    static void check(bool ok) {
        if (!ok) throw std::runtime_error("fixture invariant failed");
    }
protected:
    void handle_msg(connid id, const std::string &msg) override {
        if (msg == "ID\n") {
            check(prepare_msg(id, std::to_string(id) + "\n"));
        } else if (msg == "CLOSE_SELF\n") {
            check(request_disconnect(id));
            check(request_disconnect(id));
            check(!prepare_msg(id, "MUST_NOT_SEND\n"));
        } else if (msg == "MARK\n") {
            ++marks;
            check(prepare_msg(id, "MARKED\n"));
        } else if (msg == "MARKS\n") {
            check(prepare_msg(id, std::to_string(marks) + "\n"));
        } else if (msg.rfind("CLOSE ", 0) == 0) {
            connid target = std::stoull(msg.substr(6));
            bool ok = request_disconnect(target);
            if (ok) check(!prepare_msg(target, "MUST_NOT_SEND\n"));
            check(prepare_msg(id, ok ? "OK\n" : "MISSING\n"));
        } else if (msg.rfind("COUNT ", 0) == 0) {
            connid target = std::stoull(msg.substr(6));
            check(prepare_msg(id, std::to_string(disconnected[target]) + "\n"));
        } else if (msg.rfind("TICK_CLOSE ", 0) == 0) {
            tick_target = std::stoull(msg.substr(11));
            check(prepare_msg(id, "OK\n"));
        } else {
            check(prepare_msg(id, msg));
        }
    }
    void handle_disconnect(connid id) override {
        ++disconnected[id];
        check(!prepare_msg(id, "MUST_NOT_SEND\n"));
        check(!request_disconnect(id));
    }
    void handle_tick() override {
        if (tick_target) {
            check(request_disconnect(*tick_target));
            tick_target.reset();
        }
    }
public:
    explicit test_server(std::uint16_t port) : tcp_serv(port) {}
};
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        test_server server(static_cast<std::uint16_t>(std::stoul(argv[1])));
        server.run();
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
'''

TIMEOUT = 5
PORT = None


def check(condition, message):
    if not condition:
        raise AssertionError(message)


@contextlib.contextmanager
def client():
    with socket.create_connection(('127.0.0.1', PORT), timeout=TIMEOUT) as s:
        with s.makefile('rb') as r:
            yield s, r


def expect(r, expected):
    actual = r.readline()
    check(actual == expected, f'Expected {expected!r}, received {actual!r}')


def ask(c, msg):
    s, r = c
    s.sendall(msg)
    answer = r.readline()
    check(bool(answer), f'Unexpected EOF for {msg!r}')
    return answer


def cid(c):
    return int(ask(c, b'ID\n'))


def count(c, target):
    return int(ask(c, f'COUNT {target}\n'.encode()))


def closed(c):
    # Peer may report EOF or reset if it closed with unread inbound data.
    try:
        data = c[1].readline()
    except ConnectionResetError:
        return
    check(data == b'', f'Unexpected data before disconnect: {data!r}')


def test_single_client():
    with client() as c:
        check(ask(c, b'HELLO\n') == b'HELLO\n', 'echo mismatch')


def test_multiple_clients():
    with client() as a, client() as b:
        a[0].sendall(b'CLIENT_1\n')
        b[0].sendall(b'CLIENT_2\n')
        expect(b[1], b'CLIENT_2\n')
        expect(a[1], b'CLIENT_1\n')
        check(ask(a, b'FIRST\n') == b'FIRST\n', 'client A mismatch')
        check(ask(b, b'SECOND\n') == b'SECOND\n', 'client B mismatch')


def test_fragmentation():
    with client() as c:
        c[0].sendall(b'HEL')
        check(not select.select([c[0]], [], [], .2)[0], 'Premature echo')
        c[0].sendall(b'LO\n')
        expect(c[1], b'HELLO\n')


def test_coalescing():
    with client() as c:
        c[0].sendall(b'FIRST\nSECOND\nTHIRD\n')
        for msg in (b'FIRST\n', b'SECOND\n', b'THIRD\n'):
            expect(c[1], msg)


def test_mixed_messages():
    with client() as c:
        c[0].sendall(b'AAA\nBBB\nCC')
        expect(c[1], b'AAA\n')
        expect(c[1], b'BBB\n')
        c[0].sendall(b'C\n')
        expect(c[1], b'CCC\n')


def test_large_message():
    with client() as c:
        msg = b'A' * 16384 + b'\n'
        check(ask(c, msg) == msg, 'large message mismatch')


def test_disconnect():
    with client() as observer:
        with client() as victim:
            target = cid(victim)
        deadline = time.monotonic() + TIMEOUT
        while count(observer, target) == 0:
            check(time.monotonic() < deadline, 'Missing passive disconnect callback')
            time.sleep(.02)
        check(count(observer, target) == 1, 'Duplicate passive callback')
        check(ask(observer, b'STILL_ALIVE\n') == b'STILL_ALIVE\n', 'observer failed')


def test_repeated_connections():
    for i in range(100):
        with client() as c:
            msg = f'CLIENT_{i}\n'.encode()
            check(ask(c, msg) == msg, 'repeated echo mismatch')


def test_self_disconnect():
    with client() as observer, client() as victim:
        target = cid(victim)
        victim[0].sendall(b'CLOSE_SELF\n')
        closed(victim)
        check(count(observer, target) == 1, 'Expected one disconnect callback')
        check(ask(observer, f'CLOSE {target}\n'.encode()) == b'MISSING\n', 'Removed CID accepted')


def test_stop_buffered_requests():
    with client() as observer, client() as victim:
        before = int(ask(observer, b'MARKS\n'))
        target = cid(victim)
        victim[0].sendall(b'CLOSE_SELF\nMARK\nMARK\n')
        closed(victim)
        check(count(observer, target) == 1, 'Expected one callback')
        check(int(ask(observer, b'MARKS\n')) == before, 'Post-close requests executed')


def test_close_other():
    with client() as controller, client() as victim, client() as survivor:
        target = cid(victim)
        check(ask(controller, f'CLOSE {target}\n'.encode()) == b'OK\n', 'Close failed')
        closed(victim)
        check(count(controller, target) == 1, 'Expected one callback')
        check(ask(survivor, b'UNAFFECTED\n') == b'UNAFFECTED\n', 'Unrelated client affected')
        check(ask(controller, f'CLOSE {target}\n'.encode()) == b'MISSING\n', 'Stale CID accepted')
        with client() as replacement:
            check(cid(replacement) != target, 'CID reused')
            check(ask(replacement, b'NEW\n') == b'NEW\n', 'New connection failed')


def test_tick_disconnect():
    with client() as controller, client() as victim:
        target = cid(victim)
        check(ask(controller, f'TICK_CLOSE {target}\n'.encode()) == b'OK\n', 'Tick request failed')
        closed(victim)
        check(count(controller, target) == 1, 'Expected one tick disconnect callback')


TESTS = {fn.__name__[5:]: fn for fn in (
    test_single_client, test_multiple_clients, test_fragmentation,
    test_coalescing, test_mixed_messages, test_large_message,
    test_disconnect, test_repeated_connections, test_self_disconnect,
    test_stop_buffered_requests, test_close_other, test_tick_disconnect,
)}


def main():
    global PORT
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--server', type=Path, default=Path(__file__).resolve().parents[1])
    p.add_argument('--case', choices=TESTS)
    p.add_argument('--sanitize', action='store_true')
    args = p.parse_args()
    root = args.server.resolve()
    with tempfile.TemporaryDirectory(prefix='netchess-tcp-') as tmp:
        tmp = Path(tmp)
        fixture = tmp / 'fixture.cpp'
        fixture.write_text(CPP, encoding='utf-8')
        binary = tmp / 'fixture'
        cmd = [os.environ.get('CXX', 'g++'), '-std=c++17', '-Wall', '-Wextra', '-g',
               '-I' + str(root / 'include'), str(fixture), str(root / 'src/tcp_serv.cpp'), '-o', str(binary)]
        if args.sanitize:
            cmd += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        print(f'Building TCP server tests: {root}', flush=True)
        try:
            subprocess.run(cmd, check=True, timeout=120)
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as e:
            print(f'Build failed: {e}')
            return 1
        with socket.socket() as reservation:
            reservation.bind(('127.0.0.1', 0))
            PORT = reservation.getsockname()[1]
        logpath = tmp / 'server.log'
        failed = 0
        cases = [args.case] if args.case else list(TESTS)
        with logpath.open('w+b') as log:
            proc = subprocess.Popen([str(binary), str(PORT)], stdout=log, stderr=log)
            try:
                deadline = time.monotonic() + TIMEOUT
                while True:
                    check(proc.poll() is None, 'Fixture exited during startup')
                    try:
                        with socket.create_connection(('127.0.0.1', PORT), timeout=.2):
                            break
                    except OSError:
                        check(time.monotonic() < deadline, 'Fixture startup timeout')
                        time.sleep(.03)
                for name in cases:
                    try:
                        TESTS[name]()
                        check(proc.poll() is None, 'Fixture exited unexpectedly')
                        print(f'[PASS] {name}', flush=True)
                    except Exception as e:
                        failed += 1
                        print(f'[FAIL] {name}: {e}', flush=True)
            except Exception as e:
                print(f'Fixture error: {e}')
                failed = len(cases)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
                log.seek(0)
                output = log.read().decode(errors='replace')
                if output:
                    print('Fixture output:\n' + output)
        print(f'\nResult: {len(cases)-failed}/{len(cases)} test groups passed')
        return int(failed != 0)


if __name__ == '__main__':
    raise SystemExit(main())
