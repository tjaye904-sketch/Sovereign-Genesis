"""Portable, dependency-free protocol checks for the Sovereign trusted-device companion."""

from __future__ import annotations

import hashlib
import hmac
import json
import re
import time
from dataclasses import dataclass
from typing import Any


DOMAIN = b"sovereign-owner-trusted-device-v1\n"
MAX_CHALLENGE_BYTES = 8192
MAX_SIGNING_PAYLOAD_BYTES = 1024
_CHALLENGE_ID = re.compile(r"^[A-Za-z0-9._:-]{1,64}$")
_OWNER_PRINCIPAL_ID = re.compile(r"^[A-Za-z0-9._:-]{1,128}$")
_HEX_32 = re.compile(r"^[0-9a-fA-F]{64}$")
_HEX_64 = re.compile(r"^[0-9a-fA-F]{128}$")
_CREDENTIAL_ID = re.compile(r"^[A-Za-z0-9._-]{1,64}$")


class ProtocolError(ValueError):
    """A challenge is malformed, expired, mismatched, or unsafe to sign."""


@dataclass(frozen=True)
class Challenge:
    challenge_id: str
    credential_id: str
    owner_principal_id: str
    public_key_fingerprint: str
    nonce: str
    issued_at: int
    expires_at: int
    purpose: str
    signing_payload: bytes

    @property
    def proof_operation(self) -> str:
        return "enrollment-proof" if self.purpose == "enrollment" else "verification-proof"


def public_key_fingerprint(raw_public_key: bytes) -> str:
    if len(raw_public_key) != 32:
        raise ProtocolError("Ed25519 public key must be exactly 32 bytes")
    return hashlib.sha256(raw_public_key).hexdigest()


def _ascii_string(record: dict[str, Any], field: str, maximum: int) -> str:
    value = record.get(field)
    if not isinstance(value, str) or not value or len(value) > maximum:
        raise ProtocolError(f"invalid {field}")
    try:
        value.encode("ascii")
    except UnicodeEncodeError as exc:
        raise ProtocolError(f"{field} must be ASCII") from exc
    return value


def _integer(record: dict[str, Any], field: str) -> int:
    value = record.get(field)
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise ProtocolError(f"invalid {field}")
    return value


def _decode_hex(value: str, field: str, maximum_bytes: int) -> bytes:
    if len(value) == 0 or len(value) % 2 or len(value) > maximum_bytes * 2:
        raise ProtocolError(f"invalid {field} length")
    if not re.fullmatch(r"[0-9a-fA-F]+", value):
        raise ProtocolError(f"invalid {field} hexadecimal data")
    try:
        return bytes.fromhex(value)
    except ValueError as exc:
        raise ProtocolError(f"invalid {field}") from exc


def parse_challenge(
    raw_json: str | bytes,
    *,
    expected_purpose: str,
    expected_credential_id: str,
    expected_public_key: bytes,
    now_unix_seconds: int | None = None,
) -> Challenge:
    """Validate the Core response and retain its exact payload bytes for signing.

    The payload is never normalized or reconstructed for signing. A separate
    canonical-field comparison detects clipboard/transport tampering.
    """
    if expected_purpose not in {"enrollment", "verification"}:
        raise ProtocolError("unsupported expected challenge purpose")
    if not _CREDENTIAL_ID.fullmatch(expected_credential_id):
        raise ProtocolError("invalid expected credential ID")
    if len(expected_public_key) != 32:
        raise ProtocolError("invalid local Ed25519 public key")
    encoded = raw_json.encode("utf-8") if isinstance(raw_json, str) else raw_json
    if not isinstance(encoded, bytes) or not encoded or len(encoded) > MAX_CHALLENGE_BYTES:
        raise ProtocolError("challenge JSON is empty or exceeds the size limit")
    try:
        record = json.loads(encoded.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise ProtocolError("challenge is not valid UTF-8 JSON") from exc
    if not isinstance(record, dict) or record.get("ok") is not True:
        raise ProtocolError("Core did not return a successful challenge")

    challenge_id = _ascii_string(record, "challenge_id", 64)
    credential_id = _ascii_string(record, "credential_id", 64)
    owner_id = _ascii_string(record, "owner_principal_id", 128)
    fingerprint = _ascii_string(record, "public_key_fingerprint", 64)
    nonce = _ascii_string(record, "nonce", 64)
    purpose = _ascii_string(record, "purpose", 16)
    issued_at = _integer(record, "issued_at")
    expires_at = _integer(record, "expires_at")
    payload_hex = _ascii_string(record, "signing_payload_hex", MAX_SIGNING_PAYLOAD_BYTES * 2)

    if not _CHALLENGE_ID.fullmatch(challenge_id) or not _OWNER_PRINCIPAL_ID.fullmatch(owner_id):
        raise ProtocolError("invalid challenge or Owner principal identifier")
    if not _HEX_32.fullmatch(nonce) or not _HEX_32.fullmatch(fingerprint):
        raise ProtocolError("invalid challenge nonce or public-key fingerprint")
    if purpose != expected_purpose:
        raise ProtocolError("challenge purpose does not match the selected operation")
    if credential_id != expected_credential_id:
        raise ProtocolError("challenge credential does not match the selected device key")

    expected_fingerprint = public_key_fingerprint(expected_public_key)
    if not hmac.compare_digest(fingerprint.lower(), expected_fingerprint):
        raise ProtocolError("challenge public-key fingerprint does not match this device")

    now = int(time.time()) if now_unix_seconds is None else now_unix_seconds
    if isinstance(now, bool) or not isinstance(now, int) or now < 0:
        raise ProtocolError("invalid local clock")
    if expires_at <= issued_at or expires_at - issued_at > 120:
        raise ProtocolError("challenge lifetime is invalid")
    if issued_at > now + 30:
        raise ProtocolError("challenge issue time is in the future")
    if expires_at <= now:
        raise ProtocolError("challenge has expired")

    payload = _decode_hex(payload_hex, "signing payload", MAX_SIGNING_PAYLOAD_BYTES)
    canonical = (
        DOMAIN
        + purpose.encode("ascii") + b"\n"
        + credential_id.encode("ascii") + b"\n"
        + owner_id.encode("ascii") + b"\n"
        + challenge_id.encode("ascii") + b"\n"
        + nonce.encode("ascii") + b"\n"
        + str(issued_at).encode("ascii") + b"\n"
        + str(expires_at).encode("ascii") + b"\n"
        + fingerprint.encode("ascii") + b"\n"
    )
    if not hmac.compare_digest(payload, canonical):
        raise ProtocolError("signing payload does not match its canonical challenge fields")

    return Challenge(
        challenge_id=challenge_id,
        credential_id=credential_id,
        owner_principal_id=owner_id,
        public_key_fingerprint=fingerprint,
        nonce=nonce,
        issued_at=issued_at,
        expires_at=expires_at,
        purpose=purpose,
        signing_payload=payload,
    )


def build_proof_json(challenge: Challenge, signature: bytes) -> str:
    if len(signature) != 64:
        raise ProtocolError("Ed25519 signature must be exactly 64 bytes")
    response = {
        "ok": True,
        "purpose": challenge.purpose,
        "credential_id": challenge.credential_id,
        "challenge_id": challenge.challenge_id,
        "signature_hex": signature.hex(),
        "cli_operation": challenge.proof_operation,
    }
    return json.dumps(response, separators=(",", ":"), ensure_ascii=True)


def parse_proof_json(raw_json: str | bytes) -> dict[str, str]:
    encoded = raw_json.encode("utf-8") if isinstance(raw_json, str) else raw_json
    if not isinstance(encoded, bytes) or not encoded or len(encoded) > 1024:
        raise ProtocolError("proof JSON is empty or too large")
    try:
        record = json.loads(encoded.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise ProtocolError("proof is not valid JSON") from exc
    if not isinstance(record, dict) or record.get("ok") is not True:
        raise ProtocolError("invalid proof object")
    purpose = _ascii_string(record, "purpose", 16)
    credential_id = _ascii_string(record, "credential_id", 64)
    challenge_id = _ascii_string(record, "challenge_id", 32)
    signature_hex = _ascii_string(record, "signature_hex", 128)
    operation = _ascii_string(record, "cli_operation", 32)
    if purpose not in {"enrollment", "verification"}:
        raise ProtocolError("invalid proof purpose")
    if not _CREDENTIAL_ID.fullmatch(credential_id) or not _CHALLENGE_ID.fullmatch(challenge_id):
        raise ProtocolError("invalid proof identifiers")
    if not _HEX_64.fullmatch(signature_hex) or len(_decode_hex(signature_hex, "signature", 64)) != 64:
        raise ProtocolError("invalid Ed25519 signature")
    expected_operation = "enrollment-proof" if purpose == "enrollment" else "verification-proof"
    if operation != expected_operation:
        raise ProtocolError("proof operation does not match purpose")
    return {
        "purpose": purpose,
        "credential_id": credential_id,
        "challenge_id": challenge_id,
        "signature_hex": signature_hex.lower(),
        "cli_operation": operation,
    }
