package org.sovereign.companion;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Typeface;
import android.hardware.biometrics.BiometricManager;
import android.hardware.biometrics.BiometricPrompt;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.View;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;

import java.nio.charset.StandardCharsets;
import java.security.Signature;
import java.util.concurrent.Executor;

public final class MainActivity extends Activity {
    private final Executor mainExecutor = command -> new Handler(Looper.getMainLooper()).post(command);
    private TrustedDeviceKeyStore keyStore;
    private TrustedDeviceKeyStore.Identity identity;
    private TrustedDeviceKeyStore.Identity pendingIdentity;
    private TrustedDeviceKeyStore.CredentialReference activeCredentialReference;
    private TrustedDeviceKeyStore.CredentialReference previousCredential;
    private boolean identityLoadFailed = false;
    private LinearLayout content;
    private TextView stateView;
    private TextView identityView;
    private TextView previousIdentityView;
    private TextView publicKeyView;
    private EditText challengeInput;
    private TextView challengeReview;
    private EditText proofOutput;
    private EditText commandOutput;
    private Spinner purposeSpinner;
    private Button createButton;
    private Button deleteButton;
    private Button deletePreviousButton;
    private Button restorePreviousButton;
    private Button signButton;
    private Button copyPublicKeyButton;
    private Button copyProofButton;
    private Button copyCommandButton;
    private TrustedDeviceProtocol.Challenge pendingChallenge;
    private boolean biometricPending = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        keyStore = new TrustedDeviceKeyStore(this);
        buildInterface();
        acceptSharedText(getIntent());
        refreshIdentity();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        acceptSharedText(intent);
    }

    private void buildInterface() {
        ScrollView scroll = new ScrollView(this);
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        int outer = dp(20);
        content.setPadding(outer, outer, outer, outer);
        scroll.addView(content);
        setContentView(scroll);

        TextView title = text("Sovereign Trusted Device", 25, true);
        content.addView(title);
        content.addView(text(
                "Offline challenge signer · this device holds a verification key only. "
                        + "It does not become a second Sovereign Core or store an Owner session.",
                14, false));

        stateView = text("No trusted-device key is enrolled on this phone.", 16, true);
        content.addView(stateView);

        createButton = button("Create trusted-device key");
        createButton.setOnClickListener(view -> createKey());
        content.addView(createButton);

        identityView = text("Active credential: none", 13, false);
        content.addView(identityView);
        previousIdentityView = text("Previous credential awaiting revocation: none", 13, false);
        content.addView(previousIdentityView);
        publicKeyView = text("Public-key fingerprint: none", 13, false);
        content.addView(publicKeyView);

        copyPublicKeyButton = button("Copy public key and credential ID");
        copyPublicKeyButton.setOnClickListener(view -> copyPublicIdentity());
        content.addView(copyPublicKeyButton);

        content.addView(text("Challenge purpose", 14, true));
        purposeSpinner = new Spinner(this);
        ArrayAdapter<String> purposes = new ArrayAdapter<>(
                this, android.R.layout.simple_spinner_item,
                new String[]{"Enrollment", "Verification"});
        purposes.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        purposeSpinner.setAdapter(purposes);
        content.addView(purposeSpinner);

        content.addView(text(
                "On the Dell, create a challenge with sovereign-owner-trusted-device enrollment-challenge "
                        + "or sovereign-owner-trusted-device verification-challenge, using its protected Owner-session FIFO. "
                        + "Paste the complete JSON challenge here and review its purpose and device fingerprint before signing.",
                14, false));
        challengeInput = new EditText(this);
        challengeInput.setMinLines(5);
        challengeInput.setMaxLines(10);
        challengeInput.setGravity(android.view.Gravity.TOP | android.view.Gravity.START);
        challengeInput.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        challengeInput.setSaveEnabled(false);
        challengeInput.setHint("Paste challenge JSON here");
        content.addView(challengeInput, matchWidthWrap());
        challengeReview = text("No challenge has been reviewed.", 13, false);
        content.addView(challengeReview);

        signButton = button("Review and sign challenge");
        signButton.setOnClickListener(view -> signChallenge());
        content.addView(signButton);

        content.addView(text(
                "The challenge is signed only after Android strong-biometric confirmation. "
                        + "The exact Core-supplied signing_payload_hex bytes are signed unchanged.",
                13, false));

        proofOutput = new EditText(this);
        proofOutput.setMinLines(3);
        proofOutput.setMaxLines(6);
        proofOutput.setTextIsSelectable(true);
        proofOutput.setKeyListener(null);
        proofOutput.setSaveEnabled(false);
        proofOutput.setHint("Signed proof JSON appears here");
        content.addView(proofOutput, matchWidthWrap());

        copyProofButton = button("Copy signed proof JSON");
        copyProofButton.setOnClickListener(view -> copyText("Sovereign device proof", proofOutput.getText().toString()));
        content.addView(copyProofButton);

        commandOutput = new EditText(this);
        commandOutput.setMinLines(2);
        commandOutput.setMaxLines(3);
        commandOutput.setTextIsSelectable(true);
        commandOutput.setKeyListener(null);
        commandOutput.setSaveEnabled(false);
        commandOutput.setHint("Host CLI command appears here");
        content.addView(commandOutput, matchWidthWrap());

        copyCommandButton = button("Copy host CLI command");
        copyCommandButton.setOnClickListener(view -> copyText("Sovereign host proof command", commandOutput.getText().toString()));
        content.addView(copyCommandButton);

        deleteButton = button("Delete active local key after Core revocation");
        deleteButton.setOnClickListener(view -> confirmLocalKeyDeletion());
        content.addView(deleteButton);

        deletePreviousButton = button("Delete previous local key after Core revocation");
        deletePreviousButton.setOnClickListener(view -> confirmPreviousKeyDeletion());
        content.addView(deletePreviousButton);

        restorePreviousButton = button("Use previous trusted-device key");
        restorePreviousButton.setOnClickListener(view -> confirmPreviousKeyRestore());
        content.addView(restorePreviousButton);

        content.addView(text(
                "Rotation and recovery: create a replacement while the current key remains active; "
                        + "enroll and verify the replacement in Core, revoke the old credential on the "
                        + "Owner-controlled host, then delete the previous local key here. Only one "
                        + "previous key is retained at a time. A lost phone cannot revoke its own "
                        + "server-side credential; use another independent Owner method.",
                13, false));
        updateButtons();
    }

    private void createKey() {
        if (identityLoadFailed) {
            showState("Saved key metadata could not be loaded. Rotation is blocked until the local key state is repaired.", false);
            return;
        }
        if (previousCredential != null) {
            showState("A previous credential is still awaiting Core revocation and local deletion. Complete that rotation before creating another replacement.", false);
            return;
        }
        if (!strongBiometricAvailable()) {
            showState("A strong biometric must be enrolled in Android settings before creating or using this key.", false);
            return;
        }
        try {
            pendingIdentity = keyStore.createPendingIdentity();
            biometricPending = true;
            updateButtons();
            byte[] selfTest = "sovereign-owner-trusted-device-keystore-self-test-v1"
                    .getBytes(StandardCharsets.US_ASCII);
            Signature signer = Signature.getInstance("Ed25519");
            signer.initSign(pendingIdentity.privateKey);
            authenticateAndUse(signer, "Create device key",
                    "Confirm creation and verify that this Android Keystore key can be reloaded and used.",
                    approved -> {
                        try {
                            approved.update(selfTest);
                            byte[] signature = approved.sign();
                            Signature verifier = Signature.getInstance("Ed25519");
                            verifier.initVerify(pendingIdentity.publicKey);
                            verifier.update(selfTest);
                            if (!verifier.verify(signature)) {
                                throw new SecurityException("Android Keystore key self-test failed");
                            }
                            keyStore.activateIdentity(pendingIdentity);
                            identity = pendingIdentity;
                            pendingIdentity = null;
                            biometricPending = false;
                            clearProofOutputs();
                            refreshIdentity();
                            showState("Key created, reloaded and cryptographically self-tested. Private key remains in Android Keystore.", true);
                        } catch (Exception exception) {
                            discardPendingKey();
                            biometricPending = false;
                            showState("Trusted-device key self-test failed; the key was not activated.", false);
                        }
                    },
                    () -> {
                        discardPendingKey();
                        biometricPending = false;
                        updateButtons();
                        showState("Key creation was cancelled. No key was enrolled.", false);
                    });
        } catch (Exception exception) {
            discardPendingKey();
            biometricPending = false;
            showState("Android Keystore could not create a non-exportable hardware-backed Ed25519 key on this device: "
                    + exception.getClass().getSimpleName(), false);
        }
    }

    private void signChallenge() {
        if (identity == null) {
            showState("Create a trusted-device key first.", false);
            return;
        }
        if (!strongBiometricAvailable()) {
            showState("Strong-biometric authentication is unavailable. No signature was produced.", false);
            return;
        }
        String raw = challengeInput.getText().toString();
        String purpose = purposeSpinner.getSelectedItemPosition() == 0 ? "enrollment" : "verification";
        try {
            pendingChallenge = TrustedDeviceProtocol.parseChallenge(
                    raw, purpose, identity.credentialId, identity.rawPublicKey,
                    System.currentTimeMillis() / 1000L);
            challengeReview.setText(
                    "Review before signing\\nPurpose: " + pendingChallenge.purpose
                    + "\\nCredential: " + pendingChallenge.credentialId
                    + "\\nOwner principal: " + pendingChallenge.ownerPrincipalId
                    + "\\nChallenge: " + pendingChallenge.challengeId
                    + "\\nFingerprint: " + pendingChallenge.fingerprint
                    + "\\nExpires (UTC Unix seconds): " + pendingChallenge.expiresAt);
            biometricPending = true;
            updateButtons();
            // Sign the exact payload bytes supplied by Core, not a re-serialized JSON object.
            Signature signer = Signature.getInstance("Ed25519");
            signer.initSign(identity.privateKey);
            authenticateAndUse(signer, "Sign Sovereign challenge",
                    "Sign a one-use " + purpose + " challenge " + pendingChallenge.challengeId
                            + " for Owner " + pendingChallenge.ownerPrincipalId
                            + " and credential " + identity.credentialId
                            + " after strong-biometric confirmation?",
                    approved -> {
                        try {
                            if (pendingChallenge == null
                                    || System.currentTimeMillis() / 1000L >= pendingChallenge.expiresAt) {
                                clearPendingChallenge();
                                biometricPending = false;
                                showState("Challenge expired while awaiting biometric confirmation. Request a new challenge.", false);
                                return;
                            }
                            byte[] payload = pendingChallenge.signingPayload.clone();
                            approved.update(payload);
                            byte[] signed = approved.sign();
                            java.util.Arrays.fill(payload, (byte) 0);
                            Signature verifier = Signature.getInstance("Ed25519");
                            verifier.initVerify(identity.publicKey);
                            verifier.update(pendingChallenge.signingPayload);
                            if (!verifier.verify(signed)) {
                                throw new SecurityException("Local signature self-check failed");
                            }
                            String proof = TrustedDeviceProtocol.proofJson(pendingChallenge, signed);
                            proofOutput.setText(proof);
                            commandOutput.setText(TrustedDeviceProtocol.cliCommand(
                                    pendingChallenge, TrustedDeviceProtocol.toHex(signed)));
                            challengeInput.setText("");
                            clearPendingChallenge();
                            challengeReview.setText("Challenge signed. Paste a new Core challenge for the next operation.");
                            biometricPending = false;
                            showState("Proof signed and verified locally. Copy it to the Owner-controlled host; no network transfer occurred.", true);
                            updateButtons();
                        } catch (Exception exception) {
                            clearPendingChallenge();
                            biometricPending = false;
                            showState("Signing failed closed: " + exception.getClass().getSimpleName(), false);
                        }
                    },
                    () -> {
                        clearPendingChallenge();
                        challengeReview.setText("Signing cancelled. Paste a new challenge to retry.");
                        biometricPending = false;
                        updateButtons();
                        showState("Signing cancelled. No proof was exported.", false);
                    });
        } catch (Exception exception) {
            clearPendingChallenge();
            challengeReview.setText("Challenge rejected; no proof was produced.");
            biometricPending = false;
            showState("Challenge rejected: " + exception.getMessage(), false);
        }
    }

    private void authenticateAndUse(
            Signature signature,
            String title,
            String description,
            SignatureConsumer success,
            Runnable cancelled) {
        BiometricPrompt prompt = new BiometricPrompt.Builder(this)
                .setTitle(title)
                .setSubtitle("Sovereign trusted-device confirmation")
                .setDescription(description)
                .setAllowedAuthenticators(BiometricManager.Authenticators.BIOMETRIC_STRONG)
                .setNegativeButton("Cancel", mainExecutor, (dialog, which) -> { })
                .build();
        BiometricPrompt.CryptoObject crypto = new BiometricPrompt.CryptoObject(signature);
        prompt.authenticate(crypto, new CancellationSignal(), mainExecutor, new BiometricPrompt.AuthenticationCallback() {
            @Override
            public void onAuthenticationSucceeded(BiometricPrompt.AuthenticationResult result) {
                BiometricPrompt.CryptoObject approved = result.getCryptoObject();
                if (approved == null || approved.getSignature() == null) {
                    cancelled.run();
                    showState("Android did not return the authorized signature operation. No proof was produced.", false);
                    return;
                }
                success.accept(approved.getSignature());
            }

            @Override
            public void onAuthenticationError(int errorCode, CharSequence errString) {
                cancelled.run();
                showState("Android biometric confirmation failed or was cancelled.", false);
            }

            @Override
            public void onAuthenticationFailed() {
                showState("Biometric not recognized. The challenge remains unsigned.", false);
            }
        });
    }

    private boolean strongBiometricAvailable() {
        BiometricManager manager = (BiometricManager) getSystemService(BIOMETRIC_SERVICE);
        return manager != null && manager.canAuthenticate(
                BiometricManager.Authenticators.BIOMETRIC_STRONG) == BiometricManager.BIOMETRIC_SUCCESS;
    }

    private void refreshIdentity() {
        try {
            activeCredentialReference = keyStore.loadActiveCredentialReference();
            previousCredential = keyStore.loadPreviousCredential();
            identity = null;
            identityLoadFailed = false;
            if (activeCredentialReference != null) {
                try {
                    identity = keyStore.loadActiveIdentity();
                    if (identity == null) {
                        identityLoadFailed = true;
                    }
                } catch (Exception unavailable) {
                    identityLoadFailed = true;
                }
            }
            if (identity == null) {
                identityView.setText(activeCredentialReference == null
                        ? "Active credential: none"
                        : "Active credential ID: " + activeCredentialReference.credentialId
                                + " (private key unavailable or invalidated)");
                publicKeyView.setText("Public-key fingerprint: unavailable");
            } else {
                identityView.setText("Active credential ID: " + identity.credentialId
                        + "\nKey storage: " + identity.securityLevel);
                publicKeyView.setText("Public-key fingerprint (SHA-256): " + identity.fingerprint
                        + "\nRaw Ed25519 public key: " + TrustedDeviceProtocol.toHex(identity.rawPublicKey));
            }
            previousIdentityView.setText(previousCredential == null
                    ? "Previous credential awaiting revocation: none"
                    : "Previous credential awaiting Core revocation: " + previousCredential.credentialId);
            if (identityLoadFailed) {
                showState("The active key cannot be loaded, possibly after biometric enrollment changed. Signing is disabled; after Core revocation, the local alias can still be deleted.", false);
            } else if (identity == null && previousCredential == null) {
                showState("No trusted-device key is enrolled on this phone.", true);
            } else if (identity == null) {
                showState("No active key. A previous credential remains pending Core revocation and local deletion.", false);
            }
        } catch (Exception exception) {
            identity = null;
            activeCredentialReference = null;
            previousCredential = null;
            identityLoadFailed = true;
            showState("Stored Android Keystore metadata could not be reloaded. Signing and rotation are disabled.", false);
        }
        updateButtons();
    }

    private void copyPublicIdentity() {
        if (identity == null) {
            showState("No public key is available to copy.", false);
            return;
        }
        copyText("Sovereign trusted-device public identity",
                "{\"credential_id\":\"" + identity.credentialId
                        + "\",\"public_key_hex\":\""
                        + TrustedDeviceProtocol.toHex(identity.rawPublicKey)
                        + "\",\"public_key_fingerprint\":\"" + identity.fingerprint + "\"}");
    }

    private void confirmLocalKeyDeletion() {
        if (activeCredentialReference == null || biometricPending || pendingIdentity != null) {
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle("Delete local trusted-device key?")
                .setMessage("This does not revoke the credential in Sovereign Core. Confirm that you have already revoked "
                        + activeCredentialReference.credentialId + " on the Owner-controlled host. Deletion is permanent.")
                .setNegativeButton("Cancel", (dialog, which) -> dialog.dismiss())
                .setPositiveButton("I revoked it in Core — delete local key", (dialog, which) -> {
                    try {
                        keyStore.deleteActiveIdentityAfterRemoteRevocation();
                        identity = null;
                        proofOutput.setText("");
                        commandOutput.setText("");
                        refreshIdentity();
                        showState("Local key deleted. The Core credential must already have been revoked.", true);
                    } catch (Exception exception) {
                        showState("Android Keystore refused local key deletion.", false);
                    }
                })
                .show();
    }

    private void confirmPreviousKeyDeletion() {
        if (previousCredential == null || biometricPending || pendingIdentity != null) {
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle("Delete previous local trusted-device key?")
                .setMessage("This does not revoke the credential in Sovereign Core. Confirm that you have already revoked "
                        + previousCredential.credentialId + " on the Owner-controlled host. Deletion is permanent.")
                .setNegativeButton("Cancel", (dialog, which) -> dialog.dismiss())
                .setPositiveButton("I revoked it in Core — delete previous key", (dialog, which) -> {
                    try {
                        keyStore.deletePreviousIdentityAfterRemoteRevocation();
                        refreshIdentity();
                        showState("Previous local key deleted after the Core revocation confirmation.", true);
                    } catch (Exception exception) {
                        showState("Android Keystore refused previous-key deletion.", false);
                    }
                })
                .show();
    }

    private void confirmPreviousKeyRestore() {
        if (previousCredential == null || biometricPending || pendingIdentity != null) {
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle("Use the previous trusted-device key?")
                .setMessage("This changes only which local key is active. It does not revoke either credential in Sovereign Core. The current active credential will become the previous key. If the replacement is enrolled in Core, revoke it there before deleting its local key.")
                .setNegativeButton("Cancel", (dialog, which) -> dialog.dismiss())
                .setPositiveButton("Use previous key", (dialog, which) -> {
                    try {
                        keyStore.swapActiveAndPrevious();
                        clearProofOutputs();
                        refreshIdentity();
                        showState("Local signing key selection restored. Core credential status was not changed.", true);
                    } catch (Exception exception) {
                        showState("Previous trusted-device key could not be restored.", false);
                    }
                })
                .show();
    }

    private void clearProofOutputs() {
        proofOutput.setText("");
        commandOutput.setText("");
        challengeInput.setText("");
        clearPendingChallenge();
        challengeReview.setText("Key selection changed. Request a fresh Core challenge before signing.");
    }

    private void clearPendingChallenge() {
        if (pendingChallenge != null) {
            java.util.Arrays.fill(pendingChallenge.signingPayload, (byte) 0);
            pendingChallenge = null;
        }
    }

    private void discardPendingKey() {
        if (pendingIdentity != null) {
            try {
                keyStore.deletePendingIdentity(pendingIdentity.alias);
            } catch (Exception ignored) {
                // An orphaned pending key is never activated or displayed as trusted.
            }
            pendingIdentity = null;
        }
    }

    private void acceptSharedText(Intent intent) {
        if (intent == null || !Intent.ACTION_SEND.equals(intent.getAction())) {
            return;
        }
        CharSequence shared = intent.getCharSequenceExtra(Intent.EXTRA_TEXT);
        if (shared != null && shared.length() <= TrustedDeviceProtocol.MAX_CHALLENGE_BYTES) {
            challengeInput.setText(shared);
            showState("Challenge text imported for review only. No signature is created until you press Sign and confirm biometrically.", true);
        } else {
            showState("Shared challenge text was empty or exceeded the size limit.", false);
        }
    }

    private void copyText(String label, String value) {
        if (value == null || value.isEmpty()) {
            showState("There is nothing to copy.", false);
            return;
        }
        ClipboardManager clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        clipboard.setPrimaryClip(ClipData.newPlainText(label, value));
        showState(label + " copied to the clipboard by explicit request.", true);
    }

    private void updateButtons() {
        boolean hasIdentity = identity != null;
        createButton.setText(hasIdentity ? "Create replacement trusted-device key" : "Create trusted-device key");
        createButton.setEnabled(!identityLoadFailed && previousCredential == null
                && pendingIdentity == null && !biometricPending);
        boolean keyManagementIdle = !biometricPending && pendingIdentity == null;
        deleteButton.setEnabled(keyManagementIdle && activeCredentialReference != null);
        deletePreviousButton.setEnabled(keyManagementIdle && previousCredential != null);
        restorePreviousButton.setEnabled(keyManagementIdle && previousCredential != null);
        copyPublicKeyButton.setEnabled(!identityLoadFailed && hasIdentity);
        signButton.setEnabled(!identityLoadFailed && hasIdentity
                && pendingIdentity == null && !biometricPending);
        copyProofButton.setEnabled(proofOutput.getText().length() > 0);
        copyCommandButton.setEnabled(commandOutput.getText().length() > 0);
    }

    private void showState(String message, boolean success) {
        if (stateView == null) {
            return;
        }
        stateView.setText(message);
        stateView.setTextColor(getColor(success ? android.R.color.holo_green_dark : android.R.color.holo_red_dark));
        updateButtons();
    }

    private TextView text(String value, int size, boolean bold) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(size);
        view.setPadding(0, dp(6), 0, dp(6));
        if (bold) {
            view.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        }
        return view;
    }

    private Button button(String label) {
        Button view = new Button(this);
        view.setText(label);
        view.setAllCaps(false);
        return view;
    }

    private LinearLayout.LayoutParams matchWidthWrap() {
        return new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    @FunctionalInterface
    private interface SignatureConsumer {
        void accept(Signature signature);
    }
}
