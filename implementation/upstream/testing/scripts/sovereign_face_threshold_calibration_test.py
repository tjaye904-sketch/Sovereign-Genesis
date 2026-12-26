from __future__ import annotations

import csv
import importlib.util
import os
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "scripts/sovereign-face-threshold-calibration.py"
SPEC = importlib.util.spec_from_file_location("sovereign_face_threshold_calibration", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
CAL = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = CAL
SPEC.loader.exec_module(CAL)


class FaceThresholdCalibrationTests(unittest.TestCase):
    def _scores(
        self,
        calibration_genuine_count=40,
        calibration_impostor_count=100,
        validation_genuine_count=40,
        validation_impostor_count=3100,
        genuine=0.88,
        impostor=0.21,
    ):
        return (
            [genuine] * calibration_genuine_count,
            [impostor] * calibration_impostor_count,
            [genuine] * validation_genuine_count,
            [impostor] * validation_impostor_count,
        )

    def _calibrate(self, scores=None, **kwargs):
        values = scores or self._scores()
        kwargs.setdefault("model_id", "yunet-sface")
        kwargs.setdefault("model_version", "pinned-v1")
        kwargs.setdefault("current_floor", 0.65)
        return CAL.calibrate(*values, **kwargs)

    def test_zero_false_accepts_produces_exact_conservative_upper_bound(self):
        upper = CAL.binomial_upper_bound(0, 2995)
        self.assertLessEqual(upper, 0.001)
        self.assertGreater(upper, 0.0009)

    def test_clear_separation_meets_far_and_frr_guards_on_holdout(self):
        result = self._calibrate()
        self.assertGreaterEqual(result.recommended_threshold, 0.65)
        self.assertEqual(result.calibration_false_accepts, 0)
        self.assertEqual(result.observed_false_accepts, 0)
        self.assertEqual(result.validation_impostor_samples, 3100)
        self.assertEqual(result.liveness_assessment, "NOT_ASSESSED")
        self.assertEqual(result.anti_spoof_assessment, "NOT_ASSESSED")
        self.assertEqual(result.activation, "REPORT_ONLY_OWNER_REVIEW_REQUIRED")
        self.assertEqual(result.schema, "sovereign.face-threshold-calibration.v2")

    def test_never_lowers_current_security_floor(self):
        result = self._calibrate(
            scores=self._scores(genuine=0.72, impostor=0.21),
            current_floor=0.70,
        )
        self.assertGreaterEqual(result.recommended_threshold, 0.70)

    def test_rejects_too_few_calibration_genuine_samples(self):
        scores = self._scores(calibration_genuine_count=29)
        with self.assertRaises(CAL.CalibrationError):
            self._calibrate(scores=scores)

    def test_rejects_too_few_calibration_impostor_samples(self):
        scores = self._scores(calibration_impostor_count=29)
        with self.assertRaises(CAL.CalibrationError):
            self._calibrate(scores=scores)

    def test_rejects_too_few_validation_genuine_samples(self):
        scores = self._scores(validation_genuine_count=29)
        with self.assertRaises(CAL.CalibrationError):
            self._calibrate(scores=scores)

    def test_rejects_too_few_validation_impostor_samples(self):
        scores = self._scores(validation_impostor_count=2994)
        with self.assertRaises(CAL.CalibrationError):
            self._calibrate(scores=scores)

    def test_rejects_target_far_relaxation(self):
        with self.assertRaises(CAL.CalibrationError):
            self._calibrate(target_far=0.01)

    def test_rejects_calibration_without_a_valid_operating_point(self):
        scores = self._scores(genuine=0.90, impostor=1.0)
        with self.assertRaises(CAL.CalibrationError):
            self._calibrate(scores=scores, current_floor=0.0)

    def test_rejects_high_false_reject_rate_on_validation_set(self):
        calibration_genuine = [0.60] * 12 + [0.90] * 28
        calibration_impostor = [0.20] * 100
        validation_genuine = [0.60] * 12 + [0.90] * 28
        validation_impostor = [0.20] * 3100
        with self.assertRaises(CAL.CalibrationError):
            CAL.calibrate(
                calibration_genuine,
                calibration_impostor,
                validation_genuine,
                validation_impostor,
                model_id="m",
                model_version="v",
                current_floor=0.65,
            )

    def test_holdout_validation_rejects_false_accepts_after_threshold_selection(self):
        calibration_genuine = [0.88] * 40
        calibration_impostor = [0.21] * 100
        validation_genuine = [0.88] * 40
        validation_impostor = [0.80] + [0.21] * 3099
        with self.assertRaises(CAL.CalibrationError):
            CAL.calibrate(
                calibration_genuine,
                calibration_impostor,
                validation_genuine,
                validation_impostor,
                model_id="m",
                model_version="v",
                current_floor=0.65,
            )

    def test_rejects_nan_and_out_of_range_scores(self):
        calibration_genuine = [float("nan")] * 30
        calibration_impostor = [0.1] * 30
        validation_genuine = [0.9] * 30
        validation_impostor = [0.1] * 2995
        with self.assertRaises(CAL.CalibrationError):
            CAL.calibrate(
                calibration_genuine,
                calibration_impostor,
                validation_genuine,
                validation_impostor,
                model_id="m",
                model_version="v",
                current_floor=0.5,
            )
        with self.assertRaises(CAL.CalibrationError):
            CAL.calibrate(
                [0.9] * 30,
                [0.1] * 30,
                [0.9] * 30,
                [1.1] * 2995,
                model_id="m",
                model_version="v",
                current_floor=0.5,
            )

    def test_csv_requires_unique_pseudonymous_sample_ids(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "scores.csv"
            with path.open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream)
                writer.writerow(["sample_id", "label", "score"])
                writer.writerow(["sample-1", "genuine", "0.9"])
                writer.writerow(["sample-1", "impostor", "0.1"])
            os.chmod(path, 0o600)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(path)

    def test_calibration_and_validation_files_require_disjoint_sample_ids(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            first = root / "calibration.csv"
            second = root / "validation.csv"
            for path in (first, second):
                path.write_text(
                    "sample_id,label,score\nshared-id,genuine,0.9\n",
                    encoding="utf-8",
                )
                os.chmod(path, 0o600)
            seen = set()
            CAL.read_score_rows(first, seen)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(second, seen)

    def test_csv_rejects_symlink_target(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / "private.csv"
            target.write_text("sample_id,label,score\nsample-1,genuine,0.9\n", encoding="utf-8")
            os.chmod(target, 0o600)
            link = root / "scores.csv"
            link.symlink_to(target)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(link)

    def test_csv_rejects_fifo_without_blocking(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "scores.csv"
            os.mkfifo(path, 0o600)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(path)

    def test_csv_rejects_raw_or_unrecognized_columns(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "scores.csv"
            path.write_text("sample_id,label,score,face_image\n")
            os.chmod(path, 0o600)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(path)

    def test_csv_rejects_extra_values_in_data_rows(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "scores.csv"
            path.write_text(
                "sample_id,label,score\nsample-1,genuine,0.9,unexpected\n",
                encoding="utf-8",
            )
            os.chmod(path, 0o600)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(path)

    def test_csv_rejects_missing_values_in_data_rows(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "scores.csv"
            path.write_text(
                "sample_id,label,score\nsample-1,genuine\n",
                encoding="utf-8",
            )
            os.chmod(path, 0o600)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(path)

    def test_csv_rejects_non_private_input(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "scores.csv"
            path.write_text("sample_id,label,score\nsample-1,genuine,0.9\n", encoding="utf-8")
            os.chmod(path, 0o644)
            with self.assertRaises(CAL.CalibrationError):
                CAL.read_score_rows(path)

    def test_report_does_not_claim_liveness_or_activation(self):
        result = self._calibrate()
        self.assertEqual(result.anti_spoof_assessment, "NOT_ASSESSED")
        self.assertEqual(result.activation, "REPORT_ONLY_OWNER_REVIEW_REQUIRED")
        self.assertEqual(result.confidence_level, 0.95)
        self.assertIn("cannot verify", result.sample_independence_assumption)


if __name__ == "__main__":
    unittest.main(verbosity=2)
