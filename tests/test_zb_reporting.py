"""Regression cases for ZBOSS report dispatch after restoring a saved network."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class TestZigbeeReporting(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        path = Path(temp.name)
        for header in ("zboss_api.h", "esp_log.h"):
            (path / header).touch()
        cls.exe = path / "zb-reporting"
        subprocess.run(["cc", "-std=gnu17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(path), "-I", "main", "tests/zb_reporting_host.c",
                        "-o", str(cls.exe)], cwd=ROOT, check=True)

    def simulate(self, name):
        subprocess.run([self.exe, name], cwd=self.exe.parent, check=True, timeout=3)

    def test_existing_standard_and_vendor_attributes_are_unmodified(self):
        self.simulate("valid")

    def test_restored_zero_code_repaired_only_for_standard_attribute(self):
        self.simulate("repair")

    def test_absent_attribute_stops_its_report_and_reschedules_buffer(self):
        self.simulate("missing")

    def test_scheduler_rejection_frees_buffer_once(self):
        self.simulate("schedule")

    def test_missing_endpoint_cluster_or_role_skips_attribute_lookup(self):
        self.simulate("descriptor")

    def test_only_active_sibling_reports_are_checked_before_sending(self):
        self.simulate("batch")

    def test_unknown_vendor_does_not_fall_back_to_standard(self):
        self.simulate("vendor")

    def test_null_slot_or_no_buffer_is_never_sent_but_repair_is_possible(self):
        self.simulate("empty")


if __name__ == "__main__":
    unittest.main()
