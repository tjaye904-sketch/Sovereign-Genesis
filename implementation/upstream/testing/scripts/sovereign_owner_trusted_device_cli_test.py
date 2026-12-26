#!/usr/bin/env python3
"""Exercise the trusted-device CLI's restricted IPC and Owner-session FIFO contract."""

from __future__ import annotations

import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time


def read_request(connection: socket.socket) -> str:
    chunks = bytearray()
    while len(chunks) <= 8192:
        part = connection.recv(1024)
        if not part:
            break
        chunks.extend(part)
        if b"\n" in chunks:
            break
    assert chunks.endswith(b"\n"), "request must be one newline-terminated frame"
    assert chunks.count(b"\n") == 1, "request must contain exactly one frame"
    return chunks[:-1].decode("ascii")


def mock_core(socket_path: Path, response: dict, requests: list[str]) -> threading.Thread:
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(str(socket_path))
    listener.listen(1)
    listener.settimeout(10)

    def serve() -> None:
        try:
            connection, _ = listener.accept()
            with connection:
                requests.append(read_request(connection))
                connection.sendall(json.dumps(response, separators=(",", ":")).encode() + b"\n")
        finally:
            listener.close()

    worker = threading.Thread(target=serve, daemon=True)
    worker.start()
    return worker


def run_help(binary: str) -> None:
    result = subprocess.run([binary, "--help"], capture_output=True, text=True, check=False)
    assert result.returncode == 0, result.stderr
    for command in (
        "enrollment-challenge",
        "enrollment-proof",
        "verification-challenge",
        "verification-proof",
        "revoke",
    ):
        assert command in result.stdout
    assert "private key" in result.stdout.lower()


def run_verification_fifo(binary: str, root: Path) -> None:
    socket_path = root / "owner.sock"
    output_fifo = root / "owner-session.fifo"
    os.mkfifo(output_fifo, 0o600)
    output_fd = os.open(output_fifo, os.O_RDONLY | os.O_NONBLOCK)
    session_id = "0123456789abcdef0123456789abcdef"
    requests: list[str] = []
    worker = mock_core(socket_path, {"ok": True, "session_id": session_id, "expires_at": 9999999999}, requests)

    env = os.environ.copy()
    env["SOVEREIGN_OWNER_TRUSTED_DEVICE_SOCKET"] = str(socket_path)
    env["SOVEREIGN_OWNER_SESSION_OUTPUT_FD"] = str(
        os.open(output_fifo, os.O_WRONLY | os.O_NONBLOCK)
    )
    output_write_fd = int(env["SOVEREIGN_OWNER_SESSION_OUTPUT_FD"])
    try:
        result = subprocess.run(
            [binary, "verification-proof", "owner-device-primary", "a" * 32, "b" * 128],
            env=env,
            pass_fds=(output_write_fd,),
            capture_output=True,
            text=True,
            timeout=15,
            check=False,
        )
    finally:
        os.close(output_write_fd)

    worker.join(timeout=3)
    assert not worker.is_alive(), "mock Core did not receive the request"
    assert result.returncode == 0, (result.stdout, result.stderr)
    assert requests == [
        "owner-trusted-device-verification-proof owner-device-primary " + "a" * 32 + " " + "b" * 128
    ]
    assert session_id not in result.stdout
    assert session_id not in result.stderr
    assert "delivered through protected FIFO" in result.stdout

    payload = bytearray()
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline and b"\n" not in payload:
        try:
            part = os.read(output_fd, 64)
        except BlockingIOError:
            part = b""
        if part:
            payload.extend(part)
        else:
            time.sleep(0.01)
    os.close(output_fd)
    assert payload == (session_id + "\n").encode("ascii"), payload


def run_owner_input_fifo(binary: str, root: Path) -> None:
    socket_path = root / "enroll.sock"
    input_fifo = root / "owner-input.fifo"
    os.mkfifo(input_fifo, 0o600)
    input_fd = os.open(input_fifo, os.O_RDONLY | os.O_NONBLOCK)
    writer = os.open(input_fifo, os.O_WRONLY | os.O_NONBLOCK)
    owner_session = "fedcba9876543210fedcba9876543210"
    os.write(writer, (owner_session + "\n").encode("ascii"))
    os.close(writer)

    requests: list[str] = []
    challenge = {
        "ok": True,
        "challenge_id": "00112233445566778899aabbccddeeff",
        "credential_id": "owner-device-enroll",
        "owner_principal_id": "00" * 16,
        "public_key_fingerprint": "11" * 32,
        "nonce": "22" * 32,
        "issued_at": 10,
        "expires_at": 20,
        "purpose": "enrollment",
        "signing_payload_hex": "414243",
    }
    worker = mock_core(socket_path, challenge, requests)
    env = os.environ.copy()
    env["SOVEREIGN_OWNER_TRUSTED_DEVICE_SOCKET"] = str(socket_path)
    env["SOVEREIGN_OWNER_SESSION_INPUT_FD"] = str(input_fd)
    try:
        result = subprocess.run(
            [binary, "enrollment-challenge", "owner-device-enroll", "c" * 64],
            env=env,
            pass_fds=(input_fd,),
            capture_output=True,
            text=True,
            timeout=15,
            check=False,
        )
    finally:
        os.close(input_fd)

    worker.join(timeout=3)
    assert not worker.is_alive(), "mock Core did not receive enrollment challenge"
    assert result.returncode == 0, (result.stdout, result.stderr)
    assert requests == [
        "owner-trusted-device-enrollment-challenge " + owner_session + " owner-device-enroll " + "c" * 64
    ]
    assert owner_session not in result.stdout
    assert owner_session not in result.stderr
    assert challenge["challenge_id"] in result.stdout
    assert challenge["signing_payload_hex"] in result.stdout


def run_invalid_owner_input(binary: str, root: Path) -> None:
    input_fifo = root / "invalid-owner-input.fifo"
    os.mkfifo(input_fifo, 0o600)
    input_fd = os.open(input_fifo, os.O_RDONLY | os.O_NONBLOCK)
    writer = os.open(input_fifo, os.O_WRONLY | os.O_NONBLOCK)
    os.write(writer, b"0123456789abcdef0123456789abcdef\ninjected\n")
    os.close(writer)

    env = os.environ.copy()
    env["SOVEREIGN_OWNER_SESSION_INPUT_FD"] = str(input_fd)
    try:
        result = subprocess.run(
            [binary, "revoke", "owner-device-primary"],
            env=env,
            pass_fds=(input_fd,),
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
    finally:
        os.close(input_fd)
    assert result.returncode == 2
    assert "0123456789abcdef" not in result.stdout
    assert "0123456789abcdef" not in result.stderr


def run_insecure_owner_input(binary: str, root: Path) -> None:
    input_fifo = root / "insecure-owner-input.fifo"
    os.mkfifo(input_fifo, 0o640)
    # mkfifo applies the process umask; force the intended insecure group-readable
    # mode so the test remains deterministic under restrictive CTest umasks.
    os.chmod(input_fifo, 0o640)
    input_fd = os.open(input_fifo, os.O_RDONLY | os.O_NONBLOCK)
    writer = os.open(input_fifo, os.O_WRONLY | os.O_NONBLOCK)
    os.write(writer, b"0123456789abcdef0123456789abcdef\n")
    os.close(writer)
    env = os.environ.copy()
    env["SOVEREIGN_OWNER_SESSION_INPUT_FD"] = str(input_fd)
    try:
        result = subprocess.run(
            [binary, "revoke", "owner-device-primary"],
            env=env,
            pass_fds=(input_fd,),
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
    finally:
        os.close(input_fd)
    assert result.returncode == 2
    assert "Owner session input FIFO is required" in result.stderr
    assert "0123456789abcdef" not in result.stdout + result.stderr


def run_insecure_owner_output(binary: str, root: Path) -> None:
    socket_path = root / "insecure-output.sock"
    output_fifo = root / "insecure-owner-session.fifo"
    os.mkfifo(output_fifo, 0o640)
    # Preserve the intended insecure mode even when the test process umask is 0077.
    os.chmod(output_fifo, 0o640)
    output_fd = os.open(output_fifo, os.O_RDONLY | os.O_NONBLOCK)
    writer_fd = os.open(output_fifo, os.O_WRONLY | os.O_NONBLOCK)
    session_id = "fedcba9876543210fedcba9876543210"
    requests: list[str] = []
    worker = mock_core(socket_path,
        {"ok": True, "session_id": session_id, "expires_at": 9999999999}, requests)
    env = os.environ.copy()
    env["SOVEREIGN_OWNER_TRUSTED_DEVICE_SOCKET"] = str(socket_path)
    env["SOVEREIGN_OWNER_SESSION_OUTPUT_FD"] = str(writer_fd)
    try:
        result = subprocess.run(
            [binary, "verification-proof", "owner-device-primary", "d" * 32, "e" * 128],
            env=env,
            pass_fds=(writer_fd,),
            capture_output=True,
            text=True,
            timeout=15,
            check=False,
        )
    finally:
        os.close(writer_fd)
    worker.join(timeout=3)
    assert not worker.is_alive(), "mock Core did not receive verification proof"
    assert result.returncode == 4
    assert session_id not in result.stdout + result.stderr
    assert requests and requests[0].startswith("owner-trusted-device-verification-proof ")
    try:
        data = os.read(output_fd, 64)
    except BlockingIOError:
        data = b""
    os.close(output_fd)
    assert data == b"", data


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: sovereign_owner_trusted_device_cli_test.py <binary>", file=sys.stderr)
        return 2
    binary = str(Path(sys.argv[1]).resolve())
    run_help(binary)
    with tempfile.TemporaryDirectory(prefix="sovereign-trusted-device-cli-") as temporary:
        root = Path(temporary)
        run_verification_fifo(binary, root)
        run_owner_input_fifo(binary, root)
        run_invalid_owner_input(binary, root)
        run_insecure_owner_input(binary, root)
        run_insecure_owner_output(binary, root)
    print("OWNER_TRUSTED_DEVICE_CLI_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
