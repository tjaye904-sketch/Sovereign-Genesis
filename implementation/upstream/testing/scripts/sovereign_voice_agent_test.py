#!/usr/bin/env python3
"""Unit tests for the owner-started ambient voice agent; no microphone is opened."""
from __future__ import annotations

import importlib.util
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = ROOT / "scripts" / "sovereign-voice-agent.py"
SPEC = importlib.util.spec_from_file_location("sovereign_voice_agent", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
AGENT = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = AGENT
SPEC.loader.exec_module(AGENT)


class _ShortReader:
    def __init__(self, payload: bytes) -> None:
        self.payload = bytearray(payload)

    def read(self, count: int) -> bytes:
        result = bytes(self.payload[: max(1, count // 3)])
        del self.payload[: len(result)]
        return result


class _Features:
    def process_streaming(self, chunk: bytes):
        assert len(chunk) == AGENT.CHUNK_BYTES
        yield chunk


class _Wakeword:
    def __init__(self, probabilities):
        self.probabilities = list(probabilities)

    def process_streaming(self, _embedding):
        if self.probabilities:
            yield self.probabilities.pop(0)


class VoiceAgentTests(unittest.TestCase):
    def test_default_wakeword_is_configurable(self) -> None:
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertEqual(AGENT.load_config().wakeword_model, "okay_nabu")
        with mock.patch.dict(os.environ, {"SOVEREIGN_WAKEWORD_MODEL": "hey_jarvis"}, clear=True):
            self.assertEqual(AGENT.load_config().wakeword_model, "hey_jarvis")

    def test_help_does_not_start_microphone_capture(self) -> None:
        result = subprocess.run(
            [sys.executable, str(MODULE_PATH), "--help"],
            capture_output=True, text=True, timeout=5, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Owner-started local wake-word listener", result.stdout)
        self.assertNotIn("LISTENING", result.stdout)

    def test_wakeword_requires_consecutive_threshold_hits(self) -> None:
        trigger = AGENT.WakewordTrigger(0.7, consecutive=2)
        self.assertFalse(trigger.observe([0.8]))
        self.assertFalse(trigger.observe([0.2]))
        self.assertFalse(trigger.observe([0.75]))
        self.assertTrue(trigger.observe([0.82]))
        self.assertEqual(trigger.hits, 0)

    def test_wakeword_rejects_invalid_threshold(self) -> None:
        with self.assertRaises(ValueError):
            AGENT.WakewordTrigger(0.0)
        with self.assertRaises(ValueError):
            AGENT.WakewordTrigger(1.1)

    def test_read_exact_handles_short_pipe_reads(self) -> None:
        payload = bytes(range(100))
        self.assertEqual(AGENT.read_exact(_ShortReader(payload), 100), payload)

    def test_read_exact_fails_on_eof(self) -> None:
        with self.assertRaises(EOFError):
            AGENT.read_exact(_ShortReader(b"short"), 100)

    def test_pipewire_command_never_uses_alsa(self) -> None:
        with mock.patch.object(AGENT.shutil, "which", return_value="/nix/bin/pw-record"):
            command = AGENT.pipewire_record_command()
        self.assertEqual(command[0], "/nix/bin/pw-record")
        self.assertIn("--raw", command)
        self.assertIn("--rate", command)
        self.assertNotIn("arecord", command)

    def test_missing_pipewire_recorder_fails_closed(self) -> None:
        with mock.patch.object(AGENT.shutil, "which", return_value=None):
            with self.assertRaises(FileNotFoundError):
                AGENT.pipewire_record_command()

    def test_run_agent_denial_precedes_recorder_creation(self) -> None:
        config = AGENT.AgentConfig(
            cli="sovereign-cli", voice_talk="sovereign-voice-talk",
            whisper="whisper-cli", whisper_model="/model",
            wakeword_model="okay_nabu", threshold=0.65,
            command_seconds=7, gate_interval_seconds=2.0,
        )
        with mock.patch.object(AGENT.shutil, "which", return_value="/mock/bin/tool"), \
             mock.patch.object(AGENT.Path, "is_file", return_value=True), \
             mock.patch.object(AGENT, "require_microphone_capability", side_effect=PermissionError), \
             mock.patch.object(AGENT.subprocess, "Popen") as popen:
            with self.assertRaises(PermissionError):
                AGENT.run_agent(config)
        popen.assert_not_called()

    def test_microphone_capability_denial_stops_before_capture(self) -> None:
        denied = subprocess.CompletedProcess(args=[], returncode=3, stdout="", stderr="denied")
        with mock.patch.object(AGENT.subprocess, "run", return_value=denied) as run:
            with self.assertRaises(PermissionError):
                AGENT.require_microphone_capability("sovereign-cli")
        run.assert_called_once_with(
            ["sovereign-cli", "capability-gate-check", "host.microphone"],
            capture_output=True, text=True, timeout=5, check=False,
        )

    def test_wait_for_wakeword_rechecks_capability(self) -> None:
        chunks = bytes(AGENT.CHUNK_BYTES * 2)
        stream = _ShortReader(chunks)
        features = _Features()
        wakeword = _Wakeword([0.8, 0.9])
        trigger = AGENT.WakewordTrigger(0.7, consecutive=2)
        checks = []
        AGENT.wait_for_wakeword(
            stream, features, wakeword, trigger,
            lambda: checks.append(True), gate_interval_seconds=0.25,
        )
        self.assertEqual(len(checks), 1)

    def test_recorder_cleanup_kills_after_terminate_timeout(self) -> None:
        class StubbornRecorder:
            def __init__(self) -> None:
                self.wait_calls = 0
                self.terminated = False
                self.killed = False

            def poll(self):
                return None

            def terminate(self) -> None:
                self.terminated = True

            def kill(self) -> None:
                self.killed = True

            def wait(self, timeout=None) -> int:
                self.wait_calls += 1
                if self.wait_calls == 1:
                    raise subprocess.TimeoutExpired(cmd=["pw-record"], timeout=timeout)
                return -9

        recorder = StubbornRecorder()
        AGENT._stop_recorder(recorder)
        self.assertTrue(recorder.terminated)
        self.assertTrue(recorder.killed)
        self.assertEqual(recorder.wait_calls, 2)

    def test_sigterm_stops_and_reaps_pipewire_and_closes_models(self) -> None:
        class SignalStream:
            closed = False

            def read(self, _count: int) -> bytes:
                signal.raise_signal(signal.SIGTERM)
                return b""

            def close(self) -> None:
                self.closed = True

        class Recorder:
            def __init__(self) -> None:
                self.stdout = SignalStream()
                self.exit_code = None
                self.terminated = False
                self.killed = False
                self.waited = False

            def poll(self):
                return self.exit_code

            def terminate(self) -> None:
                self.terminated = True

            def kill(self) -> None:
                self.killed = True

            def wait(self, timeout=None) -> int:
                self.waited = True
                self.exit_code = 0
                return self.exit_code

        config = AGENT.AgentConfig(
            cli="sovereign-cli", voice_talk="sovereign-voice-talk",
            whisper="whisper-cli", whisper_model="/model",
            wakeword_model="okay_nabu", threshold=0.65,
            command_seconds=7, gate_interval_seconds=2.0,
        )
        recorder = Recorder()
        features = mock.Mock()
        wakeword = mock.Mock()
        wakeword_module = types.ModuleType("pyopen_wakeword")
        wakeword_module.Model = mock.Mock(return_value=object())
        wakeword_module.OpenWakeWordFeatures = mock.Mock()
        wakeword_module.OpenWakeWordFeatures.from_builtin.return_value = features
        wakeword_module.OpenWakeWord = mock.Mock()
        wakeword_module.OpenWakeWord.from_builtin.return_value = wakeword
        previous_sigint = signal.getsignal(signal.SIGINT)
        previous_sigterm = signal.getsignal(signal.SIGTERM)

        with mock.patch.dict(sys.modules, {"pyopen_wakeword": wakeword_module}), \
             mock.patch.object(AGENT.shutil, "which", return_value="/mock/bin/tool"), \
             mock.patch.object(AGENT.Path, "is_file", return_value=True), \
             mock.patch.object(AGENT, "require_microphone_capability"), \
             mock.patch.object(AGENT.subprocess, "Popen", return_value=recorder) as popen:
            result = AGENT.run_agent(config)

        self.assertEqual(result, 0)
        popen.assert_called_once()
        self.assertTrue(recorder.terminated)
        self.assertTrue(recorder.waited)
        self.assertFalse(recorder.killed)
        self.assertTrue(recorder.stdout.closed)
        features.close.assert_called_once()
        wakeword.close.assert_called_once()
        self.assertIs(signal.getsignal(signal.SIGINT), previous_sigint)
        self.assertIs(signal.getsignal(signal.SIGTERM), previous_sigterm)

    def test_signal_during_cleanup_does_not_interrupt_recorder_reaping(self) -> None:
        class EndedStream:
            closed = False

            def read(self, _count: int) -> bytes:
                return b""

            def close(self) -> None:
                self.closed = True

        class Recorder:
            def __init__(self) -> None:
                self.stdout = EndedStream()
                self.exit_code = None
                self.terminated = False
                self.waited = False

            def poll(self):
                return self.exit_code

            def terminate(self) -> None:
                self.terminated = True

            def wait(self, timeout=None) -> int:
                signal.raise_signal(signal.SIGTERM)
                self.waited = True
                self.exit_code = 0
                return 0

        config = AGENT.AgentConfig(
            cli="sovereign-cli", voice_talk="sovereign-voice-talk",
            whisper="whisper-cli", whisper_model="/model",
            wakeword_model="okay_nabu", threshold=0.65,
            command_seconds=7, gate_interval_seconds=2.0,
        )
        recorder = Recorder()
        features = mock.Mock()
        wakeword = mock.Mock()
        wakeword_module = types.ModuleType("pyopen_wakeword")
        wakeword_module.Model = mock.Mock(return_value=object())
        wakeword_module.OpenWakeWordFeatures = mock.Mock()
        wakeword_module.OpenWakeWordFeatures.from_builtin.return_value = features
        wakeword_module.OpenWakeWord = mock.Mock()
        wakeword_module.OpenWakeWord.from_builtin.return_value = wakeword

        with mock.patch.dict(sys.modules, {"pyopen_wakeword": wakeword_module}), \
             mock.patch.object(AGENT.shutil, "which", return_value="/mock/bin/tool"), \
             mock.patch.object(AGENT.Path, "is_file", return_value=True), \
             mock.patch.object(AGENT, "require_microphone_capability"), \
             mock.patch.object(AGENT.subprocess, "Popen", return_value=recorder):
            with self.assertRaises(EOFError):
                AGENT.run_agent(config)

        self.assertTrue(recorder.terminated)
        self.assertTrue(recorder.waited)
        self.assertTrue(recorder.stdout.closed)
        features.close.assert_called_once()
        wakeword.close.assert_called_once()

    def test_transcript_routes_via_stdin_not_argv(self) -> None:
        transcript = "SOVEREIGN_PRIVATE_TRANSCRIPT_SENTINEL"
        completed = subprocess.CompletedProcess(args=[], returncode=0, stdout="VOICE_TALK_TURN_OK\n", stderr="")
        with mock.patch.object(AGENT.subprocess, "run", return_value=completed) as run:
            AGENT.route_transcript(transcript, AGENT.AgentConfig(
                cli="cli", voice_talk="voice-talk", whisper="whisper",
                whisper_model="/model", wakeword_model="okay_nabu",
                threshold=0.65, command_seconds=7, gate_interval_seconds=2.0,
            ))
        args, = run.call_args.args
        self.assertEqual(args, ["voice-talk", "--text-stdin"])
        self.assertEqual(run.call_args.kwargs["input"], transcript)
        self.assertNotIn(transcript, args)


    def test_status_file_is_owner_only_and_contains_pid_and_state_only(self) -> None:
        with __import__("tempfile").TemporaryDirectory() as runtime_dir:
            os.chmod(runtime_dir, 0o700)
            with mock.patch.dict(os.environ, {"XDG_RUNTIME_DIR": runtime_dir}, clear=False):
                AGENT.write_agent_status("LISTENING")
            status_path = Path(runtime_dir) / AGENT._AGENT_STATUS_NAME
            self.assertEqual(status_path.read_text(encoding="ascii"), f"{os.getpid()}:LISTENING\n")
            self.assertEqual(status_path.stat().st_mode & 0o777, 0o600)

    def test_status_file_rejects_public_runtime_directory(self) -> None:
        with __import__("tempfile").TemporaryDirectory() as runtime_dir:
            os.chmod(runtime_dir, 0o755)
            with mock.patch.dict(os.environ, {"XDG_RUNTIME_DIR": runtime_dir}, clear=False):
                with self.assertRaises(PermissionError):
                    AGENT.write_agent_status("LISTENING")

    def test_status_file_rejects_symlink_target(self) -> None:
        with (
            __import__("tempfile").TemporaryDirectory() as runtime_dir,
            __import__("tempfile").TemporaryDirectory() as outside_dir,
        ):
            os.chmod(runtime_dir, 0o700)
            secret = Path(outside_dir) / "secret"
            secret.write_text("untouched", encoding="ascii")
            link = Path(runtime_dir) / AGENT._AGENT_STATUS_NAME
            link.symlink_to(secret)
            with mock.patch.dict(os.environ, {"XDG_RUNTIME_DIR": runtime_dir}, clear=False):
                with self.assertRaises(OSError):
                    AGENT.write_agent_status("LISTENING")
            self.assertEqual(secret.read_text(encoding="ascii"), "untouched")

    def test_status_file_rejects_fifo_target_without_blocking(self) -> None:
        with tempfile.TemporaryDirectory() as runtime_dir:
            os.chmod(runtime_dir, 0o700)
            fifo = Path(runtime_dir) / AGENT._AGENT_STATUS_NAME
            os.mkfifo(fifo, 0o600)
            with mock.patch.dict(os.environ, {"XDG_RUNTIME_DIR": runtime_dir}, clear=False):
                with self.assertRaises(OSError):
                    AGENT.write_agent_status("LISTENING")

    def test_status_file_rejects_unrecognized_state(self) -> None:
        with self.assertRaises(ValueError):
            AGENT.write_agent_status("TRANSCRIPT:" + "private")

    def test_control_rejects_arbitrary_process_and_unknown_action(self) -> None:
        with self.assertRaises(ValueError):
            AGENT.control_agent("kill", os.getpid())
        with self.assertRaises(ValueError):
            AGENT.control_agent("stop", os.getpid())
        with self.assertRaises(ValueError):
            AGENT.control_agent("check", 1)

    def test_control_verifies_target_then_signals_pinned_pidfd(self) -> None:
        target_pid = os.getpid() + 1
        with (
            mock.patch.object(AGENT, "_verified_agent_process") as verify,
            mock.patch.object(AGENT.os, "pidfd_open", return_value=41) as pidfd_open,
            mock.patch.object(AGENT.os, "close") as close_fd,
            mock.patch.object(AGENT.signal, "pidfd_send_signal") as send_signal,
        ):
            self.assertEqual(AGENT.control_agent("pause", target_pid), 0)
        pidfd_open.assert_called_once_with(target_pid, 0)
        verify.assert_called_once_with(target_pid)
        send_signal.assert_called_once_with(41, signal.SIGUSR1, None, 0)
        close_fd.assert_called_once_with(41)

    def test_pause_reaps_recorder_and_resume_rechecks_core_before_restart(self) -> None:
        class SignalStream:
            def __init__(self, signum: int) -> None:
                self.signum = signum
                self.closed = False

            def read(self, _count: int) -> bytes:
                signal.raise_signal(self.signum)
                return b""

            def close(self) -> None:
                self.closed = True

        class Recorder:
            def __init__(self, signum: int) -> None:
                self.stdout = SignalStream(signum)
                self.exit_code = None
                self.terminated = False
                self.waited = False

            def poll(self):
                return self.exit_code

            def terminate(self) -> None:
                self.terminated = True

            def kill(self) -> None:
                raise AssertionError("pause/stop should not need forced recorder kill")

            def wait(self, timeout=None) -> int:
                self.waited = True
                self.exit_code = 0
                return 0

        config = AGENT.AgentConfig(
            cli="sovereign-cli", voice_talk="sovereign-voice-talk",
            whisper="whisper-cli", whisper_model="/model",
            wakeword_model="okay_nabu", threshold=0.65,
            command_seconds=7, gate_interval_seconds=2.0,
        )
        recorders = [Recorder(signal.SIGUSR1), Recorder(signal.SIGTERM)]
        features = mock.Mock()
        wakeword = mock.Mock()
        wakeword_module = types.ModuleType("pyopen_wakeword")
        wakeword_module.Model = mock.Mock(return_value=object())
        wakeword_module.OpenWakeWordFeatures = mock.Mock()
        wakeword_module.OpenWakeWordFeatures.from_builtin.return_value = features
        wakeword_module.OpenWakeWord = mock.Mock()
        wakeword_module.OpenWakeWord.from_builtin.return_value = wakeword
        capability_checks = []
        states = []

        def resume_signal() -> None:
            signal.raise_signal(signal.SIGUSR2)

        previous_sigusr1 = signal.getsignal(signal.SIGUSR1)
        previous_sigusr2 = signal.getsignal(signal.SIGUSR2)
        with (
            mock.patch.dict(sys.modules, {"pyopen_wakeword": wakeword_module}),
            mock.patch.object(AGENT.shutil, "which", return_value="/mock/bin/tool"),
            mock.patch.object(AGENT.Path, "is_file", return_value=True),
            mock.patch.object(AGENT, "require_microphone_capability",
                              side_effect=lambda _cli: capability_checks.append(True)),
            mock.patch.object(AGENT.subprocess, "Popen", side_effect=recorders) as popen,
            mock.patch.object(AGENT.signal, "pause", side_effect=resume_signal),
            mock.patch.object(AGENT, "write_agent_status",
                              side_effect=lambda state: states.append(state)),
        ):
            result = AGENT.run_agent(config)

        self.assertEqual(result, 0)
        self.assertEqual(popen.call_count, 2)
        self.assertGreaterEqual(len(capability_checks), 3)
        for recorder in recorders:
            self.assertTrue(recorder.terminated)
            self.assertTrue(recorder.waited)
            self.assertTrue(recorder.stdout.closed)
            self.assertFalse(recorder.killed if hasattr(recorder, "killed") else False)
        self.assertIn("PAUSED", states)
        self.assertIn("STARTING", states)
        self.assertEqual(states[-1], "STOPPED")
        features.reset.assert_called()
        wakeword.reset.assert_called()
        features.close.assert_called_once()
        wakeword.close.assert_called_once()
        self.assertIs(signal.getsignal(signal.SIGUSR1), previous_sigusr1)
        self.assertIs(signal.getsignal(signal.SIGUSR2), previous_sigusr2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
