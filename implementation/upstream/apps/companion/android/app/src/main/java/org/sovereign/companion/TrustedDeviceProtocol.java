package org.sovereign.companion;

import org.json.JSONException;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.net.ProtocolException;
import java.util.Arrays;
import java.util.Locale;
import java.util.regex.Pattern;

final class TrustedDeviceProtocol {
    static final String DOMAIN = "sovereign-owner-trusted-device-v1\n";
    static final int MAX_CHALLENGE_BYTES = 8192;
    private static final Pattern CHALLENGE_ID = Pattern.compile("^[A-Za-z0-9._:-]{1,64}$");
    private static final Pattern OWNER_PRINCIPAL_ID = Pattern.compile("^[A-Za-z0-9._:-]{1,128}$");
    private static final Pattern HEX_32 = Pattern.compile("^[0-9a-fA-F]{64}$");
    private static final Pattern CREDENTIAL_ID = Pattern.compile("^[A-Za-z0-9._-]{1,64}$");

    static final class Challenge {
        final String purpose;
        final String credentialId;
        final String challengeId;
        final String ownerPrincipalId;
        final String fingerprint;
        final long issuedAt;
        final long expiresAt;
        final byte[] signingPayload;

        Challenge(String purpose, String credentialId, String challengeId,
                  String ownerPrincipalId, String fingerprint, long issuedAt,
                  long expiresAt, byte[] signingPayload) {
            this.purpose = purpose;
            this.credentialId = credentialId;
            this.challengeId = challengeId;
            this.ownerPrincipalId = ownerPrincipalId;
            this.fingerprint = fingerprint;
            this.issuedAt = issuedAt;
            this.expiresAt = expiresAt;
            this.signingPayload = signingPayload.clone();
        }

        String proofOperation() {
            return purpose.equals("enrollment") ? "enrollment-proof" : "verification-proof";
        }
    }

    static String fingerprint(byte[] rawPublicKey) throws Exception {
        if (rawPublicKey.length != 32) {
            throw new ProtocolException("Ed25519 public key must be exactly 32 bytes");
        }
        return toHex(MessageDigest.getInstance("SHA-256").digest(rawPublicKey));
    }

    static Challenge parseChallenge(
            String json,
            String expectedPurpose,
            String expectedCredentialId,
            byte[] localPublicKey,
            long nowSeconds) throws Exception {
        if (!expectedPurpose.equals("enrollment") && !expectedPurpose.equals("verification")) {
            throw new ProtocolException("Unsupported challenge purpose");
        }
        if (!CREDENTIAL_ID.matcher(expectedCredentialId).matches()) {
            throw new ProtocolException("Invalid local credential ID");
        }
        if (json == null || json.isEmpty()
                || json.getBytes(StandardCharsets.UTF_8).length > MAX_CHALLENGE_BYTES) {
            throw new ProtocolException("Challenge is empty or exceeds the size limit");
        }

        JSONObject record;
        try {
            record = new JSONObject(json);
        } catch (JSONException exception) {
            throw new ProtocolException("Challenge is not valid JSON");
        }
        if (!Boolean.TRUE.equals(record.opt("ok"))) {
            throw new ProtocolException("Core did not return a successful challenge");
        }

        String purpose = ascii(record, "purpose", 16);
        String credentialId = ascii(record, "credential_id", 64);
        String challengeId = ascii(record, "challenge_id", 64);
        String ownerId = ascii(record, "owner_principal_id", 128);
        String fingerprint = ascii(record, "public_key_fingerprint", 64);
        String nonce = ascii(record, "nonce", 64);
        String payloadHex = ascii(record, "signing_payload_hex", 2048);
        long issuedAt = integer(record, "issued_at");
        long expiresAt = integer(record, "expires_at");

        if (!CHALLENGE_ID.matcher(challengeId).matches()
                || !OWNER_PRINCIPAL_ID.matcher(ownerId).matches()
                || !HEX_32.matcher(fingerprint).matches() || !HEX_32.matcher(nonce).matches()) {
            throw new ProtocolException("Invalid challenge identifiers or nonce");
        }
        if (!purpose.equals(expectedPurpose) || !credentialId.equals(expectedCredentialId)) {
            throw new ProtocolException("Challenge purpose or credential does not match the selected key");
        }
        if (!MessageDigest.isEqual(
                fingerprint.toLowerCase(Locale.ROOT).getBytes(StandardCharsets.US_ASCII),
                fingerprint(localPublicKey).getBytes(StandardCharsets.US_ASCII))) {
            throw new ProtocolException("Challenge fingerprint does not match this device");
        }
        if (expiresAt <= issuedAt || expiresAt - issuedAt > 120
                || issuedAt > nowSeconds + 30 || expiresAt <= nowSeconds) {
            throw new ProtocolException("Challenge has expired or has an invalid lifetime");
        }

        byte[] payload = fromHex(payloadHex, 1024);
        String canonical = DOMAIN + purpose + "\n" + credentialId + "\n" + ownerId + "\n"
                + challengeId + "\n" + nonce + "\n" + issuedAt + "\n" + expiresAt + "\n"
                + fingerprint + "\n";
        byte[] canonicalBytes = canonical.getBytes(StandardCharsets.US_ASCII);
        if (!MessageDigest.isEqual(payload, canonicalBytes)) {
            throw new ProtocolException("Signing payload does not match canonical challenge fields");
        }

        return new Challenge(purpose, credentialId, challengeId, ownerId, fingerprint,
                issuedAt, expiresAt, payload);
    }

    static String proofJson(Challenge challenge, byte[] signature) throws Exception {
        if (signature.length != 64) {
            throw new ProtocolException("Ed25519 signature must be exactly 64 bytes");
        }
        JSONObject proof = new JSONObject();
        proof.put("ok", true);
        proof.put("purpose", challenge.purpose);
        proof.put("credential_id", challenge.credentialId);
        proof.put("challenge_id", challenge.challengeId);
        proof.put("signature_hex", toHex(signature));
        proof.put("cli_operation", challenge.proofOperation());
        return proof.toString();
    }

    static String cliCommand(Challenge challenge, String signatureHex) {
        return "sovereign-owner-trusted-device " + challenge.proofOperation() + " "
                + challenge.credentialId + " " + challenge.challengeId + " " + signatureHex;
    }

    static byte[] fromHex(String value, int maximumBytes) throws ProtocolException {
        if (value == null || value.isEmpty() || (value.length() & 1) != 0
                || value.length() > maximumBytes * 2
                || !Pattern.matches("^[0-9a-fA-F]+$", value)) {
            throw new ProtocolException("Invalid hexadecimal field");
        }
        byte[] bytes = new byte[value.length() / 2];
        for (int index = 0; index < bytes.length; index++) {
            int high = Character.digit(value.charAt(index * 2), 16);
            int low = Character.digit(value.charAt(index * 2 + 1), 16);
            bytes[index] = (byte) ((high << 4) | low);
        }
        return bytes;
    }

    static String toHex(byte[] bytes) {
        StringBuilder output = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) {
            output.append(String.format(Locale.ROOT, "%02x", value & 0xff));
        }
        return output.toString();
    }

    private static String ascii(JSONObject record, String name, int maximumLength)
            throws ProtocolException {
        Object raw = record.opt(name);
        if (!(raw instanceof String)) {
            throw new ProtocolException("Invalid " + name);
        }
        String value = (String) raw;
        if (value.isEmpty() || value.length() > maximumLength) {
            throw new ProtocolException("Invalid " + name);
        }
        for (int index = 0; index < value.length(); index++) {
            if (value.charAt(index) < 0x20 || value.charAt(index) > 0x7e) {
                throw new ProtocolException(name + " must be printable ASCII");
            }
        }
        return value;
    }

    private static long integer(JSONObject record, String name) throws ProtocolException {
        Object value = record.opt(name);
        if (!(value instanceof Number)) {
            throw new ProtocolException("Invalid " + name);
        }
        double number = ((Number) value).doubleValue();
        long integer = ((Number) value).longValue();
        if (number != (double) integer || integer < 0) {
            throw new ProtocolException("Invalid " + name);
        }
        return integer;
    }

    private TrustedDeviceProtocol() { }
}
