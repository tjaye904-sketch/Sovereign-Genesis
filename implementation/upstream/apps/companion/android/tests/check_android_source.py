#!/usr/bin/env python3
from __future__ import annotations

import re
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REPO = ROOT.parents[1]
ANDROID = ROOT / "android"
APP = ANDROID / "app"
ANDROID_NS = "{http://schemas.android.com/apk/res/android}"


class AndroidSourcePolicyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.manifest_text = (APP / "src/main/AndroidManifest.xml").read_text(encoding="utf-8")
        cls.manifest = ET.fromstring(cls.manifest_text)
        cls.permissions = {
            item.attrib.get(ANDROID_NS + "name", "")
            for item in cls.manifest.findall("uses-permission")
        }
        cls.java = {
            p.name: p.read_text(encoding="utf-8")
            for p in (APP / "src/main/java/org/sovereign/companion").glob("*.java")
        }
        cls.all_java = "\n".join(cls.java.values())
        cls.gradle = (APP / "build.gradle.kts").read_text(encoding="utf-8")
        cls.root_gradle = (ANDROID / "build.gradle.kts").read_text(encoding="utf-8")
        cls.android_workflow = (REPO / ".github/workflows/android-companion.yml").read_text(encoding="utf-8")
        cls.core_sources = "\n".join(
            path.read_text(encoding="utf-8")
            for path in (
                REPO / "core/identity/owner_trusted_device_verification_provider.cpp",
                REPO / "core/identity/owner_trusted_device_verification_provider.hpp",
                REPO / "apps/cli/owner_trusted_device.cpp",
                REPO / "apps/daemon/mission_control_control.cpp",
            )
        )

    def test_android_gradle_toolchain_is_pinned_and_release_is_unsigned(self) -> None:
        self.assertIn('id("com.android.application") version "8.8.2"', self.root_gradle)
        self.assertIn("isMinifyEnabled = true", self.gradle)
        self.assertNotIn("signingConfig", self.gradle)
        self.assertIn("compileSdk = 35", self.gradle)

    def test_android_ci_builds_and_retains_only_unsigned_qualification_apks(self) -> None:
        workflow = self.android_workflow
        for required in (
            "actions/setup-java@v4",
            "java-version: '17'",
            "gradle/actions/setup-gradle@v4",
            "gradle-version: '8.10.2'",
            "android-actions/setup-android@v3",
            '"platforms;android-35"',
            '"build-tools;35.0.0"',
            ":app:assembleDebug",
            ":app:assembleRelease",
            "app-debug.apk",
            "app-release-unsigned.apk",
            "reactivecircus/android-emulator-runner@v2",
            "api-level: 35",
            "adb install apps/companion/android/app/build/outputs/apk/debug/app-debug.apk",
            "adb shell am start -W -n org.sovereign.companion/.MainActivity",
            "adb shell pidof org.sovereign.companion",
            "actions/upload-artifact@v4",
            "retention-days: 14",
        ):
            self.assertIn(required, workflow)
        self.assertNotIn("apksigner sign", workflow)
        self.assertNotIn("publish", workflow.lower())

    def test_only_biometric_permission_is_declared(self) -> None:
        self.assertEqual(self.permissions, {"android.permission.USE_BIOMETRIC"})
        prohibited = {
            "android.permission.INTERNET",
            "android.permission.CAMERA",
            "android.permission.RECORD_AUDIO",
            "android.permission.READ_CONTACTS",
            "android.permission.WRITE_EXTERNAL_STORAGE",
            "android.permission.READ_EXTERNAL_STORAGE",
        }
        self.assertTrue(self.permissions.isdisjoint(prohibited))

    def test_backup_and_cleartext_are_disabled(self) -> None:
        application = self.manifest.find("application")
        self.assertIsNotNone(application)
        assert application is not None
        self.assertEqual(application.attrib.get(ANDROID_NS + "allowBackup"), "false")
        self.assertEqual(application.attrib.get(ANDROID_NS + "usesCleartextTraffic"), "false")

    def test_android_versions_and_java_target_are_pinned(self) -> None:
        self.assertRegex(self.gradle, r"minSdk\s*=\s*33")
        self.assertRegex(self.gradle, r"compileSdk\s*=\s*35")
        self.assertRegex(self.gradle, r"targetSdk\s*=\s*35")
        self.assertRegex(self.gradle, r"JavaVersion\.VERSION_17")

    def test_private_key_is_hardware_backed_android_keystore_ed25519(self) -> None:
        source = self.java["TrustedDeviceKeyStore.java"]
        self.assertIn('KeyStore.getInstance(PROVIDER)', source)
        self.assertIn('private static final String PROVIDER = "AndroidKeyStore"', source)
        self.assertIn('KeyPairGenerator.getInstance("Ed25519", PROVIDER)', source)
        self.assertIn("setUserAuthenticationRequired(true)", source)
        self.assertIn("setInvalidatedByBiometricEnrollment(true)", source)
        self.assertIn("KeyProperties.AUTH_BIOMETRIC_STRONG", source)
        self.assertIn("privateKey.getEncoded() != null", source)
        self.assertIn("KeyProperties.SECURITY_LEVEL_STRONGBOX", source)
        self.assertIn("KeyProperties.SECURITY_LEVEL_TRUSTED_ENVIRONMENT", source)
        self.assertIn("keyInfo.isUserAuthenticationRequirementEnforcedBySecureHardware()", source)

    def test_reloaded_identity_revalidates_hardware_and_per_use_biometric_policy(self) -> None:
        source = self.java["TrustedDeviceKeyStore.java"]
        load_identity = source.split("private Identity loadIdentity", 1)[1]
        for required in (
            "privateKey.getEncoded() != null",
            "keyInfo.getSecurityLevel()",
            "keyInfo.isUserAuthenticationRequired()",
            "keyInfo.getUserAuthenticationType() != KeyProperties.AUTH_BIOMETRIC_STRONG",
            "keyInfo.getUserAuthenticationValidityDurationSeconds() != -1",
            "keyInfo.getPurposes() != KeyProperties.PURPOSE_SIGN",
            "keyInfo.getOrigin() != KeyProperties.ORIGIN_GENERATED",
            "keyInfo.isInvalidatedByBiometricEnrollment()",
            "keyInfo.isUserAuthenticationRequirementEnforcedBySecureHardware()",
        ):
            self.assertIn(required, load_identity)
        self.assertIn("return loadIdentity(alias, credentialId)", source)

    def test_failed_pending_key_validation_deletes_generated_alias(self) -> None:
        source = self.java["TrustedDeviceKeyStore.java"]
        create_pending = source.split("Identity createPendingIdentity", 1)[1].split(
            "Identity loadActiveIdentity", 1
        )[0]
        self.assertIn("catch (Exception exception)", create_pending)
        self.assertIn("deleteAlias(alias)", create_pending)
        self.assertIn("exception.addSuppressed(cleanupException)", create_pending)

    def test_generated_key_is_reloaded_and_self_tested_before_activation(self) -> None:
        source = self.java["TrustedDeviceKeyStore.java"]
        self.assertIn("loadIdentity(alias, credentialId)", source)
        activity = self.java["MainActivity.java"]
        self.assertIn("approved.sign()", activity)
        self.assertIn("keyStore.activateIdentity(pendingIdentity)", activity)
        self.assertLess(activity.index("approved.sign()"), activity.index("keyStore.activateIdentity(pendingIdentity)"))

    def test_each_signing_operation_requires_strong_biometric_crypto_object(self) -> None:
        source = self.java["MainActivity.java"]
        self.assertIn("BiometricManager.Authenticators.BIOMETRIC_STRONG", source)
        self.assertIn("new BiometricPrompt.CryptoObject(signature)", source)
        self.assertIn("prompt.authenticate(crypto, new CancellationSignal()", source)
        self.assertIn("Signature.getInstance(\"Ed25519\")", source)

    def test_exact_core_payload_is_checked_and_signed_without_reserialization(self) -> None:
        protocol = self.java["TrustedDeviceProtocol.java"]
        self.assertIn("signing_payload_hex", protocol)
        self.assertIn("Boolean.TRUE.equals(record.opt(\"ok\"))", protocol)
        self.assertIn("String challengeId = ascii(record, \"challenge_id\", 64)", protocol)
        self.assertIn("String ownerId = ascii(record, \"owner_principal_id\", 128)", protocol)
        self.assertIn("MessageDigest.isEqual(payload, canonicalBytes)", protocol)
        self.assertIn("Object raw = record.opt(name)", protocol)
        self.assertIn("!(raw instanceof String)", protocol)
        self.assertIn("import java.net.ProtocolException", protocol)
        self.assertNotIn("import java.security.ProtocolException", protocol)
        self.assertIn("signingPayload.clone()", protocol)
        activity = self.java["MainActivity.java"]
        self.assertIn("approved.update(payload)", activity)
        self.assertIn("pendingChallenge.expiresAt", activity)
        self.assertIn("clearPendingChallenge()", activity)
        self.assertIn("sovereign-owner-trusted-device enrollment-challenge", activity)
        self.assertIn("setNegativeButton(\"Cancel\"", activity)

    def test_owner_reviews_binding_before_biometric_signing(self) -> None:
        activity = self.java["MainActivity.java"]
        for field in ("purpose", "credentialId", "ownerPrincipalId", "challengeId", "fingerprint", "expiresAt"):
            self.assertIn("pendingChallenge." + field, activity)
        self.assertIn("Review before signing", activity)
        self.assertIn("setTitle(title)", activity)
        self.assertIn("setDescription(description)", activity)

    def test_host_protocol_fields_and_operations_are_present_in_core(self) -> None:
        for field in (
            "challenge_id", "credential_id", "owner_principal_id",
            "public_key_fingerprint", "nonce", "issued_at", "expires_at",
            "purpose", "signing_payload_hex",
        ):
            self.assertIn(field, self.core_sources, f"Core CLI/provider must expose {field}")
        self.assertIn("sovereign-owner-trusted-device-v1", self.core_sources)
        self.assertIn("enrollment-proof", self.core_sources)
        self.assertIn("verification-proof", self.core_sources)

    def test_rotation_retains_restores_and_revokes_previous_key_safely(self) -> None:
        store = self.java["TrustedDeviceKeyStore.java"]
        activity = self.java["MainActivity.java"]
        self.assertIn('PREF_PREVIOUS_ALIAS = "previous_alias"', store)
        self.assertIn('PREF_PREVIOUS_CREDENTIAL = "previous_credential_id"', store)
        self.assertIn("editor.putString(PREF_PREVIOUS_ALIAS, activeAlias)", store)
        self.assertIn("void swapActiveAndPrevious()", store)
        self.assertIn("void deletePreviousIdentityAfterRemoteRevocation()", store)
        self.assertIn("keyStore.swapActiveAndPrevious()", activity)
        self.assertIn("keyStore.deletePreviousIdentityAfterRemoteRevocation()", activity)
        self.assertIn("Use previous trusted-device key", activity)
        self.assertIn("activeCredentialReference.credentialId", activity)
        self.assertIn("deleteButton.setEnabled(keyManagementIdle && activeCredentialReference != null)", activity)
        self.assertIn("previousCredential == null", activity)
        self.assertIn("Create replacement trusted-device key", activity)
        self.assertIn("keyManagementIdle = !biometricPending && pendingIdentity == null", activity)
        self.assertIn("clearProofOutputs()", activity)

    def test_no_network_or_background_execution_surface(self) -> None:
        self.assertNotIn("android.permission.INTERNET", self.permissions)
        self.assertNotIn("android:foregroundServiceType", self.manifest_text)
        self.assertNotIn("android.permission.RECEIVE_BOOT_COMPLETED", self.permissions)
        self.assertNotIn("android.permission.CAMERA", self.permissions)
        self.assertNotIn("android.permission.RECORD_AUDIO", self.permissions)
        for forbidden in ("HttpURLConnection", "OkHttpClient", "WebSocket", "BluetoothAdapter"):
            self.assertNotIn(forbidden, self.all_java)

    def test_sensitive_window_content_is_protected(self) -> None:
        self.assertIn("WindowManager.LayoutParams.FLAG_SECURE", self.java["MainActivity.java"])

    def test_no_provisioned_identity_or_session_is_bundled(self) -> None:
        for source in self.java.values():
            self.assertNotRegex(source, r"owner[_-]?session[_-]?token\s*=")
            self.assertNotRegex(source, r"BEGIN (?:PRIVATE|OPENSSH PRIVATE) KEY")


if __name__ == "__main__":
    unittest.main(verbosity=2)
