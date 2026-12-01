
import socket
import time
import select

HOST = "127.0.0.1"
PORT = 8080
TIMEOUT = 5


def connect():
    return socket.create_connection(
        (HOST, PORT),
        timeout=TIMEOUT
    )


def expect(reader, expected):
    received = reader.readline()

    assert received == expected, (
        f"Expected: {expected!r}, "
        f"Received: {received!r}"
    )


def test_single_client():
    with connect() as sock:
        with sock.makefile("rb") as reader:
            sock.sendall(b"HELLO\n")

            expect(reader, b"HELLO\n")

    print("[PASS] Single Client Echo")


def test_multiple_clients():
    with connect() as client1, connect() as client2:
        with client1.makefile("rb") as reader1, \
             client2.makefile("rb") as reader2:

            client1.sendall(b"CLIENT_1\n")
            client2.sendall(b"CLIENT_2\n")

            expect(reader1, b"CLIENT_1\n")
            expect(reader2, b"CLIENT_2\n")

            client1.sendall(b"FIRST\n")
            client2.sendall(b"SECOND\n")

            expect(reader2, b"SECOND\n")
            expect(reader1, b"FIRST\n")

    print("[PASS] Multiple Clients")


def test_fragmentation():
    with connect() as sock:
        with sock.makefile("rb") as reader:

            sock.sendall(b"HEL")

            # Server should not respond to an incomplete frame.
            readable, _, _ = select.select(
                [sock], [], [], 0.2
            )

            assert not readable, (
                "Server responded before frame completion"
            )

            sock.sendall(b"LO\n")

            expect(reader, b"HELLO\n")

    print("[PASS] TCP Fragmentation")


def test_coalescing():
    with connect() as sock:
        with sock.makefile("rb") as reader:

            sock.sendall(b"FIRST\nSECOND\nTHIRD\n")

            expect(reader, b"FIRST\n")
            expect(reader, b"SECOND\n")
            expect(reader, b"THIRD\n")

    print("[PASS] TCP Coalescing")


def test_mixed_messages():
    with connect() as sock:
        with sock.makefile("rb") as reader:

            sock.sendall(b"AAA\nBBB\nCC")

            expect(reader, b"AAA\n")
            expect(reader, b"BBB\n")

            sock.sendall(b"C\n")

            expect(reader, b"CCC\n")

    print("[PASS] Mixed Messages")


def test_large_message():
    with connect() as sock:
        with sock.makefile("rb") as reader:

            # Larger than server's 4096-byte read buffer.
            message = b"A" * 16384 + b"\n"

            sock.sendall(message)

            expect(reader, message)

    print("[PASS] Large Message")


def test_disconnect():
    client1 = connect()
    client1.close()

    time.sleep(0.1)

    with connect() as client2:
        with client2.makefile("rb") as reader:

            client2.sendall(b"STILL_ALIVE\n")

            expect(reader, b"STILL_ALIVE\n")

    print("[PASS] Disconnect Recovery")


def test_repeated_connections():
    for i in range(100):
        with connect() as sock:
            with sock.makefile("rb") as reader:

                message = f"CLIENT_{i}\n".encode()

                sock.sendall(message)

                expect(reader, message)

    print("[PASS] Repeated Connections")


def main():
    test_single_client()
    test_multiple_clients()
    test_fragmentation()
    test_coalescing()
    test_mixed_messages()
    test_large_message()
    test_disconnect()
    test_repeated_connections()

    print("\nAll TCP server tests passed.")


if __name__ == "__main__":
    main()
