# Sovereign trusted-device companion

The Android companion is a **signing endpoint**, not a second Sovereign Core and not a host-management client. It stores non-exportable Ed25519 private keys in Android Keystore, displays the active public identity, validates host-issued one-use challenges, asks for strong-biometric confirmation, and returns signature proofs to the Owner-controlled host. It supports one active key plus one previous key during rotation, with an explicit local rollback path.

## Security boundary

- Android 13 / API 33 or newer. Ed25519 key generation and use must succeed on the device's Android Keystore provider.
- Strong biometric confirmation is required for local key activation/self-test and each signature. No device-credential fallback.
- The private key must remain non-exportable; the app reloads the generated alias from Android Keystore and self-tests signing before activating the local identity.
- Core remains the sole identity/session authority. The phone stores no Owner session, daemon credential, capability, policy, audit authority or recovery secret.
- No INTERNET, camera, microphone, contacts, notifications, external-storage or background-service permission. No network listener or auto-connect.
- Backup is disabled because restoring preferences without the original non-exportable hardware-backed key would create a misleading identity.
- Hardware assurance is reported from Android Keystore's security level; software-backed keys are clearly identified. The app does not claim StrongBox or TEE when the device does not provide it.
- Challenges are bounded, short-lived, credential/purpose/fingerprint-bound, and their exact Core-supplied `signing_payload_hex` bytes are signed unchanged after canonical consistency validation.
- Signing is an explicit action and is never triggered by receiving a shared text item. A biometric prompt is shown for every signing operation.
- A signed proof is copied only after explicit Owner action. The app never sends a proof over a network.
- Rotation creates a replacement while the current key remains active, moves the old local key into a single previous-key slot, and retains both local aliases until Core-side revocation is confirmed.
- The previous key can be restored as the active signing key if replacement enrollment/verification fails. Switching local keys never changes Core credential state.
- Active and previous local key deletion are separate explicit confirmations that the corresponding Core credential was already revoked. A key invalidated by biometric-enrollment changes can still be deleted after remote revocation using its stored credential reference.
- Lost-device revocation must occur from another independent Owner method on the host.

## Offline host/phone flow

1. Build/install the app on the intended Android device. Open it and explicitly create a trusted-device key. Complete the strong-biometric prompt. The app reloads and self-tests the key before it displays the credential ID, public-key fingerprint, and raw public key.
2. On the Owner-controlled Dell host, use the trusted-device CLI's enrollment-challenge operation to create a one-use challenge for that credential and public key. The host-side CLI remains subject to its independent Owner-session FIFO.
3. Transfer the complete challenge JSON to the phone using explicit copy/paste or Android's share sheet. Select **Enrollment**, inspect the challenge details, and press **Review and sign challenge**. Confirm the strong-biometric prompt.
4. Copy the resulting proof JSON or host CLI command explicitly and return it to the Dell. The host-side enrollment proof operation uses the normal Owner-session FIFO and verifies the signature in Core. The phone never receives the session token.
5. For future verification, create a verification challenge on the host, paste/share it to the phone, select **Verification**, review and sign, then return the proof to the host. Core issues any resulting Owner session only through the host's protected output channel.
6. For planned rotation, create a replacement key on the same phone while the old key remains active, enroll and verify the replacement with Core, revoke the old credential on the host, then explicitly delete the previous local key. If replacement enrollment or verification fails, choose **Use previous trusted-device key** to restore the old local signer; this does not alter either Core credential.
7. For a lost phone, revoke its credential in Core using a different active Owner method. The lost phone cannot revoke its own server-side credential. Deleting a key locally never revokes the Core credential.

Challenge expiry is enforced by Core. Copy/paste may be inconvenient for short challenge lifetimes; this initial implementation deliberately avoids adding camera, QR scanning, NFC, Bluetooth or network access.

## Build

With Android Studio or a standalone Android SDK and a JDK 17 environment installed, from this directory run:

```sh
gradle :app:assembleDebug
```

The Android project currently uses Android Gradle Plugin 8.8.2, Gradle 8.10.2, compileSdk/targetSdk 35, minSdk 33, and Java 17. No Gradle wrapper is committed. The repository workflow `.github/workflows/android-companion.yml` provisions this toolchain, runs the portable protocol and source-policy tests, builds both debug and unsigned release APKs, launches the debug APK in an API 35 Pixel 6 emulator as a startup smoke test, and retains both APKs as a 14-day qualification artifact; it does not sign, publish, or install on a physical device. **The source has not been compiled into an APK/AAB in the Dell environment** because no Android SDK/JDK/Gradle toolchain is installed and current Nix-store free-space is below the project's 20% build headroom requirement. An actual APK build, install, Android API compatibility run, hardware key-level check, biometric prompt, and real device pairing remain unqualified.

## Source tests

The portable reference protocol implementation is under `protocol/`. Run its standard-library tests (OpenSSL is used only as a temporary test key/signature oracle):

```sh
python3 -m py_compile protocol/trusted_device_protocol.py protocol/tests/test_trusted_device_protocol.py
cd protocol/tests && PYTHONPATH=.. python3 -m unittest -v test_trusted_device_protocol
```

Static Android source policy checks are under `android/tests/`. These do not substitute for an Android SDK compile or physical-device qualification.
