"""The event loop with replies from other threads. Needs tests/test_server.c."""

import socket
import time

import pytest

from conftest import IS_TEST_SERVER, SPORE, read_response, request
from test_http import get

pytestmark = pytest.mark.skipif(not IS_TEST_SERVER, reason="needs the test server")


def test_reply_from_another_thread_wakes_the_loop(srv):
    t = time.time()
    assert request(srv, get("/late?ms=200"))[2] == bytes(4)
    assert 0.15 < time.time() - t < 1


def test_late_reply_after_half_close(srv):
    with srv.connect() as s:
        s.sendall(get("/late?ms=300"))
        s.shutdown(socket.SHUT_WR)
        assert read_response(s)[2] == bytes(4)


def test_large_reply_to_slow_half_closed_client(srv):
    size = 16 << 20
    with srv.connect() as s:
        s.sendall(get(f"/late?size={size}"))
        s.shutdown(socket.SHUT_WR)
        time.sleep(0.5)  # the reply fills the socket buffers
        assert len(read_response(s)[2]) == size


def test_stalled_reader_closed(spawn):
    srv = spawn("--idle-ms", "300")
    with socket.socket() as s:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        s.connect(("127.0.0.1", srv.port))
        s.sendall(get("/late?size=33554432"))
        time.sleep(1.5)
        s.settimeout(5)
        got = 0
        try:
            while chunk := s.recv(1 << 20):
                got += len(chunk)
        except ConnectionResetError:
            pass
        assert got < 32 << 20


def test_port_in_use_is_reported(srv):
    with pytest.raises(RuntimeError, match="EADDRINUSE|EACCES"):
        type(srv)("--port", str(srv.port))
    assert request(srv, get())[0] == 200


def test_restart_on_the_same_port(spawn):
    first = spawn()
    assert request(first, get(extra="Connection: close\r\n"))[0] == 200
    assert first.stop() == 0
    assert request(spawn("--port", str(first.port)), get())[0] == 200
