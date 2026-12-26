package org.sovereign.companion;

import android.content.Context;
import android.content.SharedPreferences;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyInfo;
import android.security.keystore.KeyProperties;

import java.nio.charset.StandardCharsets;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.Signature;
import java.security.spec.NamedParameterSpec;
import java.security.cert.Certificate;
import java.util.UUID;

import java.security.KeyFactory;

final class TrustedDeviceKeyStore {
    private static final String PROVIDER = "AndroidKeyStore";
    private static final String ALIAS_PREFIX = "sovereign-owner-device-";
    private static final String PREFS = "trusted_device_identity";
    private static final String PREF_ALIAS = "active_alias";
    private static final String PREF_CREDENTIAL = "active_credential_id";
    private static final String PREF_PREVIOUS_ALIAS = "previous_alias";
    private static final String PREF_PREVIOUS_CREDENTIAL = "previous_credential_id";
    private final Context context;

    static final class Identity {
        final String alias;
        final String credentialId;
        final PrivateKey privateKey;
        final PublicKey publicKey;
        final byte[] rawPublicKey;
        final String fingerprint;
        final String securityLevel;

        Identity(String alias, String credentialId, PrivateKey privateKey,
                 PublicKey publicKey, byte[] rawPublicKey, String fingerprint,
                 String securityLevel) {
            this.alias = alias;
            this.credentialId = credentialId;
            this.privateKey = privateKey;
            this.publicKey = publicKey;
            this.rawPublicKey = rawPublicKey.clone();
            this.fingerprint = fingerprint;
            this.securityLevel = securityLevel;
        }
    }

    TrustedDeviceKeyStore(Context context) {
        this.context = context.getApplicationContext();
    }

    Identity createPendingIdentity() throws Exception {
        String suffix = UUID.randomUUID().toString().replace("-", "").substring(0, 24);
        String alias = ALIAS_PREFIX + suffix;
        String credentialId = "android-" + suffix;

        KeyPairGenerator generator = KeyPairGenerator.getInstance("Ed25519", PROVIDER);
        KeyGenParameterSpec spec = new KeyGenParameterSpec.Builder(
                alias, KeyProperties.PURPOSE_SIGN)
                .setAlgorithmParameterSpec(NamedParameterSpec.ED25519)
                .setDigests(KeyProperties.DIGEST_NONE)
                .setUserAuthenticationRequired(true)
                .setUserAuthenticationParameters(
                        0, KeyProperties.AUTH_BIOMETRIC_STRONG)
                .setInvalidatedByBiometricEnrollment(true)
                .build();
        generator.initialize(spec);
        generator.generateKeyPair();

        // Reload and revalidate the key from Android Keystore; never trust the transient object.
        try {
            return loadIdentity(alias, credentialId);
        } catch (Exception exception) {
            try {
                deleteAlias(alias);
            } catch (Exception cleanupException) {
                exception.addSuppressed(cleanupException);
            }
            throw exception;
        }
    }

    Identity loadActiveIdentity() throws Exception {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String alias = preferences.getString(PREF_ALIAS, "");
        String credentialId = preferences.getString(PREF_CREDENTIAL, "");
        if (alias == null || alias.isEmpty() || credentialId == null || credentialId.isEmpty()) {
            return null;
        }
        if (!alias.startsWith(ALIAS_PREFIX)) {
            throw new IllegalStateException("Invalid local key alias");
        }
        try {
            return loadIdentity(alias, credentialId);
        } catch (Exception exception) {
            throw new IllegalStateException(
                    "The saved Android Keystore key cannot be reloaded; it must not be enrolled", exception);
        }
    }

    static final class CredentialReference {
        final String alias;
        final String credentialId;

        CredentialReference(String alias, String credentialId) {
            this.alias = alias;
            this.credentialId = credentialId;
        }
    }

    CredentialReference loadActiveCredentialReference() {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String alias = preferences.getString(PREF_ALIAS, "");
        String credentialId = preferences.getString(PREF_CREDENTIAL, "");
        boolean hasAlias = alias != null && !alias.isEmpty();
        boolean hasCredential = credentialId != null && !credentialId.isEmpty();
        if (hasAlias != hasCredential) {
            throw new IllegalStateException("Active trusted-device metadata is incomplete");
        }
        if (!hasAlias) {
            return null;
        }
        if (!alias.startsWith(ALIAS_PREFIX)) {
            throw new IllegalStateException("Invalid active Android Keystore alias");
        }
        return new CredentialReference(alias, credentialId);
    }

    CredentialReference loadPreviousCredential() {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String alias = preferences.getString(PREF_PREVIOUS_ALIAS, "");
        String credentialId = preferences.getString(PREF_PREVIOUS_CREDENTIAL, "");
        boolean hasAlias = alias != null && !alias.isEmpty();
        boolean hasCredential = credentialId != null && !credentialId.isEmpty();
        if (hasAlias != hasCredential) {
            throw new IllegalStateException("Previous trusted-device metadata is incomplete");
        }
        if (!hasAlias) {
            return null;
        }
        if (!alias.startsWith(ALIAS_PREFIX)) {
            throw new IllegalStateException("Invalid previous Android Keystore alias");
        }
        return new CredentialReference(alias, credentialId);
    }

    void activateIdentity(Identity identity) throws Exception {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String activeAlias = preferences.getString(PREF_ALIAS, "");
        String activeCredential = preferences.getString(PREF_CREDENTIAL, "");
        String previousAlias = preferences.getString(PREF_PREVIOUS_ALIAS, "");
        String previousCredential = preferences.getString(PREF_PREVIOUS_CREDENTIAL, "");
        boolean hasPreviousAlias = previousAlias != null && !previousAlias.isEmpty();
        boolean hasPreviousCredential = previousCredential != null && !previousCredential.isEmpty();
        if (hasPreviousAlias != hasPreviousCredential) {
            throw new IllegalStateException("Previous trusted-device metadata is incomplete");
        }
        if (hasPreviousAlias) {
            throw new IllegalStateException(
                    "The previous trusted-device credential must be revoked and deleted before another rotation");
        }
        boolean hasActiveAlias = activeAlias != null && !activeAlias.isEmpty();
        boolean hasActiveCredential = activeCredential != null && !activeCredential.isEmpty();
        if (hasActiveAlias != hasActiveCredential) {
            throw new IllegalStateException("Existing active trusted-device metadata is incomplete");
        }
        SharedPreferences.Editor editor = preferences.edit();
        if (hasActiveAlias) {
            if (!activeAlias.startsWith(ALIAS_PREFIX)) {
                throw new IllegalStateException("Existing active trusted-device metadata is invalid");
            }
            editor.putString(PREF_PREVIOUS_ALIAS, activeAlias)
                    .putString(PREF_PREVIOUS_CREDENTIAL, activeCredential);
        }
        boolean stored = editor.putString(PREF_ALIAS, identity.alias)
                .putString(PREF_CREDENTIAL, identity.credentialId)
                .commit();
        if (!stored) {
            throw new IllegalStateException("Trusted-device identity metadata could not be committed");
        }
    }

    void swapActiveAndPrevious() throws Exception {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String activeAlias = preferences.getString(PREF_ALIAS, "");
        String activeCredential = preferences.getString(PREF_CREDENTIAL, "");
        String previousAlias = preferences.getString(PREF_PREVIOUS_ALIAS, "");
        String previousCredential = preferences.getString(PREF_PREVIOUS_CREDENTIAL, "");
        boolean hasActiveAlias = activeAlias != null && !activeAlias.isEmpty();
        boolean hasActiveCredential = activeCredential != null && !activeCredential.isEmpty();
        boolean hasPreviousAlias = previousAlias != null && !previousAlias.isEmpty();
        boolean hasPreviousCredential = previousCredential != null && !previousCredential.isEmpty();
        if (hasActiveAlias != hasActiveCredential || hasPreviousAlias != hasPreviousCredential
                || !hasPreviousAlias || !previousAlias.startsWith(ALIAS_PREFIX)
                || (hasActiveAlias && !activeAlias.startsWith(ALIAS_PREFIX))) {
            throw new IllegalStateException("Trusted-device credential metadata is incomplete or invalid");
        }
        SharedPreferences.Editor editor = preferences.edit()
                .putString(PREF_ALIAS, previousAlias)
                .putString(PREF_CREDENTIAL, previousCredential);
        if (!hasActiveAlias) {
            editor.remove(PREF_PREVIOUS_ALIAS).remove(PREF_PREVIOUS_CREDENTIAL);
        } else {
            editor.putString(PREF_PREVIOUS_ALIAS, activeAlias)
                    .putString(PREF_PREVIOUS_CREDENTIAL, activeCredential);
        }
        if (!editor.commit()) {
            throw new IllegalStateException("Trusted-device key selection could not be switched");
        }
    }

    void deleteActiveIdentityAfterRemoteRevocation() throws Exception {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String alias = preferences.getString(PREF_ALIAS, "");
        String credentialId = preferences.getString(PREF_CREDENTIAL, "");
        boolean hasAlias = alias != null && !alias.isEmpty();
        boolean hasCredential = credentialId != null && !credentialId.isEmpty();
        if (hasAlias != hasCredential || (hasAlias && !alias.startsWith(ALIAS_PREFIX))) {
            throw new IllegalStateException("Active trusted-device metadata is incomplete or invalid");
        }
        if (hasAlias) {
            deleteAlias(alias);
        }
        if (!preferences.edit().remove(PREF_ALIAS).remove(PREF_CREDENTIAL).commit()) {
            throw new IllegalStateException("Active trusted-device metadata could not be cleared");
        }
    }

    void deletePreviousIdentityAfterRemoteRevocation() throws Exception {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String alias = preferences.getString(PREF_PREVIOUS_ALIAS, "");
        String credentialId = preferences.getString(PREF_PREVIOUS_CREDENTIAL, "");
        boolean hasAlias = alias != null && !alias.isEmpty();
        boolean hasCredential = credentialId != null && !credentialId.isEmpty();
        if (hasAlias != hasCredential || (hasAlias && !alias.startsWith(ALIAS_PREFIX))) {
            throw new IllegalStateException("Previous trusted-device metadata is incomplete or invalid");
        }
        if (hasAlias) {
            deleteAlias(alias);
        }
        if (!preferences.edit().remove(PREF_PREVIOUS_ALIAS)
                .remove(PREF_PREVIOUS_CREDENTIAL).commit()) {
            throw new IllegalStateException("Previous trusted-device metadata could not be cleared");
        }
    }

    void deletePendingIdentity(String alias) throws Exception {
        if (alias != null && alias.startsWith(ALIAS_PREFIX)) {
            deleteAlias(alias);
        }
    }

    private Identity loadIdentity(String alias, String credentialId) throws Exception {
        KeyStore keyStore = KeyStore.getInstance(PROVIDER);
        keyStore.load(null);
        PrivateKey privateKey = (PrivateKey) keyStore.getKey(alias, null);
        Certificate certificate = keyStore.getCertificate(alias);
        if (privateKey == null || certificate == null) {
            throw new IllegalStateException("Android Keystore key entry is incomplete");
        }
        PublicKey publicKey = certificate.getPublicKey();
        byte[] encoded = publicKey.getEncoded();
        byte[] prefix = TrustedDeviceProtocol.fromHex("302a300506032b6570032100", 12);
        if (encoded == null || encoded.length != prefix.length + 32
                || !java.util.Arrays.equals(
                        java.util.Arrays.copyOf(encoded, prefix.length), prefix)) {
            throw new IllegalStateException("Unexpected Ed25519 X.509 public-key encoding");
        }
        byte[] raw = java.util.Arrays.copyOfRange(encoded, prefix.length, encoded.length);

        KeyInfo keyInfo = KeyFactory.getInstance("Ed25519", PROVIDER)
                .getKeySpec(privateKey, KeyInfo.class);
        int securityLevel = keyInfo.getSecurityLevel();
        if (privateKey.getEncoded() != null
                || (securityLevel != KeyProperties.SECURITY_LEVEL_STRONGBOX
                    && securityLevel != KeyProperties.SECURITY_LEVEL_TRUSTED_ENVIRONMENT)
                || !keyInfo.isUserAuthenticationRequired()
                || keyInfo.getUserAuthenticationType() != KeyProperties.AUTH_BIOMETRIC_STRONG
                || keyInfo.getUserAuthenticationValidityDurationSeconds() != -1
                || keyInfo.getPurposes() != KeyProperties.PURPOSE_SIGN
                || keyInfo.getOrigin() != KeyProperties.ORIGIN_GENERATED
                || !keyInfo.isInvalidatedByBiometricEnrollment()
                || !keyInfo.isUserAuthenticationRequirementEnforcedBySecureHardware()) {
            throw new IllegalStateException(
                    "Android Keystore key no longer satisfies the hardware-backed per-use biometric signing policy");
        }
        String security = securityLevel == KeyProperties.SECURITY_LEVEL_STRONGBOX
                ? "StrongBox hardware-backed" : "TEE hardware-backed";
        return new Identity(alias, credentialId, privateKey, publicKey, raw,
                TrustedDeviceProtocol.fingerprint(raw), security);
    }

    private void deleteAlias(String alias) throws Exception {
        KeyStore keyStore = KeyStore.getInstance(PROVIDER);
        keyStore.load(null);
        keyStore.deleteEntry(alias);
    }
}
