#!/usr/bin/env python3
"""Tests for rtl_run.py with a stand-in build and simv (no VCS, no lock).

Each test works in a temporary repository root: rtl_run.ROOT and its build
command are replaced, and the stand-in simv writes the sim.log and result.json
the test asks for.
"""

import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import rtl_run  # noqa: E402

FAKE_SIMV = """#!/bin/sh
printf '%s\\n' "$@" > argv.txt
printf '%s\\n' "$FAKE_SIM_LOG" > sim.log
cp "$FAKE_RESULT" result.json
exit "$FAKE_STATUS"
"""


def rtl_result(seed=3, read_ops=2, write_ops=1, handoff_ops=0):
    return {"schema_version": 1, "status": "success", "backend": "rtl", "mode": "line",
            "measurement_scope": "diagnostics_v4", "completed_records": read_ops + write_ops + handoff_ops,
            "configuration": {"mode": "line", "line_bytes": 64, "agent_count": 2, "cpu_agents": 1, "seed": 0},
            "counters": {"read_ops": read_ops, "write_ops": write_ops, "handoff_ops": handoff_ops},
            "rtl": {"fairness_bound_cycles": 8, "watchdog_cycles": 1000, "simulation_seed": seed}}


def manifest(trace_bytes, record_counts):
    return {"schema_version": 1, "synthetic": True, "pattern": "test", "description": "test trace",
            "generator_version": 1, "seed": 0, "parameters": {},
            "geometry": {"line_bytes": 64, "memory_bytes": 4096}, "record_counts": record_counts,
            "trace": {"sha256": hashlib.sha256(trace_bytes).hexdigest()}, "config": {"sha256": "0" * 64},
            "agents": {"agent_count": 2, "cpu_agents": 1}, "generator_source": {"aggregate_sha256": "0" * 64}}


class RtlRunTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / "src").mkdir()
        (self.root / "build").mkdir()
        self.config = self.root / "cfg.yml"
        self.config.write_text("mode: line\n")
        self.trace = self.root / "input.trace"
        self.trace.write_bytes(b"0 READ 0 0x0\n")
        (self.root / "src/a.sv").write_text("module a; endmodule\n")
        self.package = self.root / "build/dgc_cfg_pkg.sv"
        self.write_package(hashlib.sha256(self.config.read_bytes()).hexdigest())
        self.simv = self.root / "build/simv"
        self.simv.write_text(FAKE_SIMV)
        self.simv.chmod(0o755)
        (self.root / "build/compile.log").write_text("Chronologic VCS (TM)\n       Version Q-TEST_Full64 -- now\n")
        self.result_template = self.root / "template.json"
        self.set_result(rtl_result())
        self.out = self.root / "out"
        for patch in (mock.patch.object(rtl_run, "ROOT", self.root),
                      mock.patch.object(rtl_run, "build_command", lambda config: ["true"]),
                      mock.patch.dict(os.environ, {"FAKE_RESULT": str(self.result_template),
                                                   "FAKE_SIM_LOG": "DGC_RESULT: PASS", "FAKE_STATUS": "0"})):
            patch.start()
            self.addCleanup(patch.stop)

    def write_package(self, config_sha):
        self.package.write_text(f'package dgc_cfg_pkg;\n  localparam string CFG_SHA256 = "{config_sha}";\n'
                                "endpackage\n")

    def set_result(self, result):
        self.result_template.write_text(json.dumps(result))

    def run_main(self, *extra, name="run1"):
        argv = ["--config", str(self.config), "--trace", str(self.trace), "--seed", "3",
                "--root", str(self.out), "--simv", str(self.simv), "--config-package", str(self.package),
                "--vcs", "/tools/vcs", "--vcs-flags", "-full64 -sverilog",
                "--build-inputs", f"src/a.sv {self.root / 'src/a.sv'} build/dgc_cfg_pkg.sv",
                "--make-variable", "SEED=3", "--make-variable", "SIM_CONFIG=cfg.yml"]
        if name is not None:
            argv += ["--name", name]
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
            status = rtl_run.main(argv + list(extra))
        self.stderr = err.getvalue()
        return status

    def failure(self, name="run1"):
        run_dir = self.out / name
        self.assertFalse((run_dir / "result.json").exists())
        return json.loads((run_dir / "failure.json").read_text())

    def test_success_saves_result_with_run_details(self):
        self.assertEqual(self.run_main(), 0)
        run_dir = self.out / "run1"
        result = json.loads((run_dir / "result.json").read_text())
        self.assertEqual(result["counters"], rtl_result()["counters"])
        provenance = result["provenance"]
        self.assertEqual((provenance["schema_version"], provenance["run_id"]), (1, "run1"))
        self.assertEqual(provenance["invocation"]["make_variables"], {"SEED": "3", "SIM_CONFIG": "cfg.yml"})
        self.assertEqual(provenance["trace_generator"], "unspecified")
        self.assertEqual(provenance["config_seed"], 0)
        self.assertNotIn("full_check_every", provenance)
        inputs = provenance["inputs"]
        self.assertEqual(inputs["config"]["sha256"], hashlib.sha256(self.config.read_bytes()).hexdigest())
        self.assertEqual((run_dir / "input.trace").read_bytes(), self.trace.read_bytes())
        self.assertEqual(inputs["simulator"]["sha256"], hashlib.sha256(self.simv.read_bytes()).hexdigest())
        self.assertEqual(inputs["simulator"]["bytes"], len(self.simv.read_bytes()))
        build = provenance["build"]
        # Relative and absolute spellings of one input are hashed once; the package is included.
        self.assertEqual([f["path"] for f in build["files"]], ["build/dgc_cfg_pkg.sv", "src/a.sv"])
        self.assertEqual(build["simulator"], {"path": "/tools/vcs", "version": "Q-TEST_Full64"})
        self.assertEqual(build["flags"], {"vcs": ["-full64", "-sverilog"]})
        self.assertEqual(len(build["aggregate_sha256"]), 64)
        self.assertIn("source_revision", build)
        # The simv ran in the run directory on the captured inputs.
        argv = (run_dir / "argv.txt").read_text().split()
        self.assertEqual(argv, ["+ntb_random_seed=3", f"+config={run_dir / 'config.yml'}",
                                f"+trace={run_dir / 'input.trace'}", "-l", "sim.log"])
        self.assertTrue((run_dir / "sim.log").exists() and (run_dir / "build.log").exists())

    def test_default_name(self):
        self.assertEqual(self.run_main(name=None), 0)
        [run_dir] = list(self.out.iterdir())
        self.assertRegex(run_dir.name, r"^\d{8}T\d{6}Z-input-cfg-seed3$")

    def test_existing_run_directory_is_kept_unless_replace(self):
        self.assertEqual(self.run_main(), 0)
        marker = self.out / "run1" / "earlier"
        marker.write_text("")
        self.assertEqual(self.run_main(), 2)
        self.assertIn("RTL_RUN_REPLACE=1", self.stderr)
        self.assertTrue(marker.exists())
        self.assertEqual(self.run_main("--replace"), 0)
        self.assertFalse(marker.exists())
        self.assertTrue((self.out / "run1" / "result.json").exists())

    def test_replace_refuses_a_directory_that_is_not_a_run(self):
        (self.out / "run1").mkdir(parents=True)
        (self.out / "run1" / "notes.txt").write_text("keep")
        self.assertEqual(self.run_main("--replace"), 2)
        self.assertTrue((self.out / "run1" / "notes.txt").exists())

    def test_bad_arguments(self):
        for name in ("a/b", "..", "."):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                self.run_main(name=name)
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.run_main("--make-variable", "SEED")
        self.assertFalse(self.out.exists())

    def test_simulation_without_pass_token_fails(self):
        os.environ["FAKE_SIM_LOG"] = "line_trace: seq 2 read data differs\nDGC_RESULT: FAIL"
        self.assertEqual(self.run_main(), 1)
        failure = self.failure()
        self.assertEqual(failure["stage"], "simulation")
        self.assertEqual(failure["provenance"]["inputs"]["config"]["bytes"], len(self.config.read_bytes()))
        run_dir = self.out / "run1"
        self.assertTrue((run_dir / "sim.log").exists())
        self.assertTrue((run_dir / rtl_run.REJECTED_RESULT).exists())

    def test_nonzero_simv_status_fails(self):
        os.environ["FAKE_STATUS"] = "1"
        self.assertEqual(self.run_main(), 1)
        self.assertEqual(self.failure()["stage"], "simulation")

    def test_package_from_another_config_fails(self):
        self.write_package("1" * 64)
        self.assertEqual(self.run_main(), 1)
        self.assertEqual(self.failure()["stage"], "config_package")

    def test_build_failure(self):
        with mock.patch.object(rtl_run, "build_command", lambda config: ["false"]):
            self.assertEqual(self.run_main(), 1)
        self.assertEqual(self.failure()["stage"], "build")
        self.assertFalse((self.out / "run1" / "sim.log").exists())

    def test_input_changed_during_build_fails(self):
        with mock.patch.object(rtl_run, "build_command",
                               lambda config: ["sh", "-c", "echo '// edit' >> src/a.sv"]):
            self.assertEqual(self.run_main(), 1)
        failure = self.failure()
        self.assertEqual((failure["stage"], failure["context"]["changed"]), ("build_inputs", ["src/a.sv"]))

    def test_seed_mismatch_fails(self):
        self.set_result(rtl_result(seed=4))
        self.assertEqual(self.run_main(), 1)
        self.assertEqual(self.failure()["stage"], "result")

    def test_trace_manifest(self):
        path = self.root / "manifest.json"
        trace = self.trace.read_bytes()
        path.write_text(json.dumps(manifest(trace, {"READ": 2, "WRITE": 1, "HANDOFF": 0})))
        self.assertEqual(self.run_main("--trace-manifest", str(path)), 0)
        result = json.loads((self.out / "run1" / "result.json").read_text())
        self.assertEqual(result["provenance"]["trace_generator"]["pattern"], "test")
        self.assertTrue((self.out / "run1" / "trace.manifest.json").exists())

        path.write_text(json.dumps(manifest(trace, {"READ": 3, "WRITE": 1, "HANDOFF": 0})))
        self.assertEqual(self.run_main("--trace-manifest", str(path), name="run2"), 1)
        self.assertEqual(self.failure("run2")["stage"], "trace_manifest")

        path.write_text(json.dumps(manifest(b"other", {"READ": 2, "WRITE": 1, "HANDOFF": 0})))
        self.assertEqual(self.run_main("--trace-manifest", str(path), name="run3"), 1)
        self.assertEqual(self.failure("run3")["stage"], "trace_manifest")
        self.assertFalse((self.out / "run3" / "build.log").exists())


if __name__ == "__main__":
    unittest.main()
