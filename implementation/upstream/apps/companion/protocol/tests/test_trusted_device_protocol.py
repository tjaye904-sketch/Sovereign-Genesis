from __future__ import annotations

import json
import subprocess
import tempfile
import unittest
from pathlib import Path

from trusted_device_protocol import (
    DOMAIN,
    ProtocolError,
    build_proof_json,
    parse_challenge,
    parse_proof_json,
    public_key_fingerprint,
)


CREDENTIAL_ID = "android-owner-device-01"
CHALLENGE_ID = "00112233445566778899aabbccddeeff"
OWNER_ID = "ffeeddccbbaa99887766554433221100"
NONCE = "102132435465768798a9bacbdcedfe0f00112233445566778899aabbccddeeff"
ISSUED_AT = 1_700_000_000
EXPIRES_AT = ISSUED_AT + 60


class TrustedDeviceProtocolTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.private_key = self.root / "private.pem"
        self.public_key_der = self.root / "public.der"
        self.payload_file = self.root / "payload.bin"
        self.signature_file = self.root / "signature.bin"
        self._openssl("genpkey", "-algorithm", "ED25519", "-out", str(self.private_key))
        self._openssl("pkey", "-in", str(self.private_key), "-pubout", "-outform", "DER",
                      "-out", str(self.public_key_der))
        self.raw_public_key = self.public_key_der.read_bytes()[-32:]
        self.fingerprint = public_key_fingerprint(self.raw_public_key)
        self.challenge_json = self.make_challenge()

    def tearDown(self) -> None:
        self.temp.cleanup()

    def _openssl(self, *args: str) -> bytes:
        result = subprocess.run(
            ["openssl", *args],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        return result.stdout

    def make_challenge(self, **changes: object) -> bytes:
        fields: dict[str, object] = {
            "ok": True,
            "challenge_id": CHALLENGE_ID,
            "credential_id": CREDENTIAL_ID,
            "owner_principal_id": OWNER_ID,
            "public_key_fingerprint": self.fingerprint,
            "nonce": NONCE,
            "issued_at": ISSUED_AT,
            "expires_at": EXPIRES_AT,
            "purpose": "enrollment",
        }
        fields.update(changes)
        purpose = str(fields["purpose"])
        canonical = (
            DOMAIN + purpose.encode("ascii") + b"\n"
            + str(fields["credential_id"]).encode("ascii") + b"\n"
            + str(fields["owner_principal_id"]).encode("ascii") + b"\n"
            + str(fields["challenge_id"]).encode("ascii") + b"\n"
            + str(fields["nonce"]).encode("ascii") + b"\n"
            + str(fields["issued_at"]).encode("ascii") + b"\n"
            + str(fields["expires_at"]).encode("ascii") + b"\n"
            + str(fields["public_key_fingerprint"]).encode("ascii") + b"\n"
        )
        if "signing_payload_hex" not in changes:
            fields["signing_payload_hex"] = canonical.hex()
        return json.dumps(fields).encode("utf-8")

    def parse(
        self,
        document: bytes | None = None,
        purpose: str = "enrollment",
        now: int = ISSUED_AT + 30,
    ):
        return parse_challenge(
            document if document is not None else self.challenge_json,
            expected_purpose=purpose,
            expected_credential_id=CREDENTIAL_ID,
            expected_public_key=self.raw_public_key,
            now_unix_seconds=now,
        )

    def test_matches_core_domain_separated_payload_byte_for_byte(self) -> None:
        challenge = self.parse()
        self.assertEqual(challenge.signing_payload.splitlines()[0], b"sovereign-owner-trusted-device-v1")
        self.assertEqual(challenge.signing_payload, bytes.fromhex(
            json.loads(self.challenge_json)["signing_payload_hex"]
        ))

    def test_accepts_core_maximum_identifier_lengths(self) -> None:
        challenge_id = "c" * 64
        owner_id = "owner:" + "x" * 122
        challenge = self.parse(self.make_challenge(
            challenge_id=challenge_id,
            owner_principal_id=owner_id,
        ))
        self.assertEqual(challenge.challenge_id, challenge_id)
        self.assertEqual(challenge.owner_principal_id, owner_id)

    def test_rejects_non_string_identity_fields(self) -> None:
        document = self.make_challenge(challenge_id=123)
        with self.assertRaises(ProtocolError):
            self.parse(document)

    def test_enrollment_challenge_accepts_matching_public_key(self) -> None:
        challenge = self.parse()
        self.assertEqual(challenge.purpose, "enrollment")
        self.assertEqual(challenge.credential_id, CREDENTIAL_ID)

    def test_verification_challenge_accepts_matching_purpose(self) -> None:
        document = self.make_challenge(purpose="verification")
        challenge = self.parse(document, "verification")
        self.assertEqual(challenge.proof_operation, "verification-proof")

    def test_accepts_opaque_owner_principal_and_uuid_challenge_id(self) -> None:
        challenge_id = "00112233-4455-6677-8899-aabbccddeeff"
        owner_id = "owner-core:main"
        challenge = self.parse(self.make_challenge(
            challenge_id=challenge_id,
            owner_principal_id=owner_id,
        ))
        self.assertEqual(challenge.challenge_id, challenge_id)
        self.assertEqual(challenge.owner_principal_id, owner_id)

    def test_rejects_purpose_substitution(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(purpose="verification"), "enrollment")

    def test_rejects_credential_substitution(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(credential_id="another-device"))

    def test_rejects_public_key_fingerprint_mismatch(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(public_key_fingerprint="00" * 32))

    def test_rejects_canonical_payload_tampering(self) -> None:
        document = json.loads(self.challenge_json)
        payload = bytearray.fromhex(document["signing_payload_hex"])
        payload[-2] ^= 0x01
        document["signing_payload_hex"] = payload.hex()
        with self.assertRaises(ProtocolError):
            self.parse(json.dumps(document).encode())

    def test_rejects_modified_identity_field(self) -> None:
        document = json.loads(self.challenge_json)
        document["owner_principal_id"] = "00" * 16
        with self.assertRaises(ProtocolError):
            self.parse(json.dumps(document).encode())

    def test_rejects_expired_challenge(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(now=EXPIRES_AT)

    def test_rejects_future_issued_challenge(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(
                issued_at=ISSUED_AT + 1000,
                expires_at=ISSUED_AT + 1060,
            ))

    def test_rejects_excessive_lifetime(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(expires_at=ISSUED_AT + 121))

    def test_rejects_non_ascii_fields(self) -> None:
        document = json.loads(self.challenge_json)
        document["credential_id"] = "dévïce"
        with self.assertRaises(ProtocolError):
            self.parse(json.dumps(document).encode())

    def test_rejects_boolean_timestamps(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(issued_at=True))

    def test_rejects_oversized_input(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(b" " * 8193)

    def test_rejects_unknown_signing_payload_bytes(self) -> None:
        with self.assertRaises(ProtocolError):
            self.parse(self.make_challenge(signing_payload_hex="00" * 20))

    def test_ed25519_signature_interoperates_with_openssl(self) -> None:
        challenge = self.parse()
        self.payload_file.write_bytes(challenge.signing_payload)
        self._openssl(
            "pkeyutl", "-sign", "-rawin", "-inkey", str(self.private_key),
            "-in", str(self.payload_file), "-out", str(self.signature_file)
        )
        signature = self.signature_file.read_bytes()
        self.assertEqual(len(signature), 64)
        public_pem = self.root / "public.pem"
        self._openssl("pkey", "-in", str(self.private_key), "-pubout", "-out", str(public_pem))
        self._openssl(
            "pkeyutl", "-verify", "-pubin", "-inkey", str(public_pem),
            "-sigfile", str(self.signature_file), "-rawin", "-in", str(self.payload_file)
        )

    def test_proof_export_is_cli_compatible(self) -> None:
        challenge = self.parse()
        signature = bytes(range(64))
        proof = build_proof_json(challenge, signature)
        decoded = parse_proof_json(proof)
        self.assertEqual(decoded["cli_operation"], "enrollment-proof")
        self.assertEqual(decoded["challenge_id"], CHALLENGE_ID)
        self.assertEqual(decoded["signature_hex"], signature.hex())

    def test_proof_rejects_wrong_signature_size(self) -> None:
        challenge = self.parse()
        with self.assertRaises(ProtocolError):
            build_proof_json(challenge, b"short")

    def test_proof_rejects_wrong_operation(self) -> None:
        proof = json.loads(build_proof_json(self.parse(), bytes(range(64))))
        proof["cli_operation"] = "verification-proof"
        with self.assertRaises(ProtocolError):
            parse_proof_json(json.dumps(proof))

    def test_proof_rejects_wrong_hex_length(self) -> None:
        proof = json.loads(build_proof_json(self.parse(), bytes(range(64))))
        proof["signature_hex"] = "ab"
        with self.assertRaises(ProtocolError):
            parse_proof_json(json.dumps(proof))


if __name__ == "__main__":
    unittest.main(verbosity=2)
