import tempfile
import unittest
from pathlib import Path

import summarize_scale


class ScaleSummaryTests(unittest.TestCase):
    def write_run(self, root, rows, done=True):
        run_dir = root / "distance-128" / "run-0"
        run_dir.mkdir(parents=True)
        log = [
            "bench:launch,width=1920,height=1080,vsync=off",
            "[INFO] voxel: startup generation 400.00 ms (1.000 ms/chunk); "
            "CPU meshing 800.00 ms (2.000 ms/chunk); CPU upload 20.00 ms, "
            "1000 bytes",
            "[INFO] ui: ready: 1920x1061, 2 swapchain images",
            "bench:config,mode=scale,seed=12648430,render_distance=128.0,"
            "width=0,height=0,warmup_s=3.0,total_s=23.0,shadow_mode=off",
            *rows,
            "bench:percentiles,scale,n=500,window=500,update_p50_ms=1.000,"
            "update_p95_ms=2.000,update_p99_ms=3.000,wall_n=500,"
            "wall_p50_ms=2.000,wall_p95_ms=4.000,wall_p99_ms=6.000,"
            "gpu_n=500,gpu_p50_ms=3.000,gpu_p95_ms=4.000,gpu_p99_ms=5.000",
        ]
        if done:
            log.append("bench: done (23.0 s)")
        (run_dir / "scale.log").write_text("\n".join(log) + "\n", encoding="utf-8")
        (run_dir / "scale.stderr.log").write_text("[WARN] test only\n", encoding="utf-8")
        (run_dir / "memory.csv").write_text(
            "elapsed_s,working_set_bytes,private_bytes\n"
            "0.000,1000,2000\n0.250,3000,4000\n",
            encoding="utf-8",
        )
        return run_dir

    @staticmethod
    def row(mesh_jobs=0, upload_bytes=0):
        return (
            "scale,1.0,100.0,1.000,2.000,0.100,0.500,0.250,0.750,3.000,"
            f"100,{upload_bytes},{mesh_jobs * 40},{mesh_jobs * 60},{mesh_jobs},"
            "2,10,30,0,20,4"
        )

    def test_settled_run_uses_launch_and_actual_dimensions(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            run_dir = self.write_run(root, [self.row() for _ in range(5)])
            result = summarize_scale.read_run(run_dir)
            self.assertEqual(result["requested_width"], 1920)
            self.assertEqual(result["requested_height"], 1080)
            self.assertEqual(result["actual_width"], 1920)
            self.assertEqual(result["actual_height"], 1061)
            self.assertEqual(result["seed"], 12648430)
            self.assertEqual(result["frames"], 500)
            self.assertEqual(result["mean_update_ms"], 1.0)
            self.assertEqual(result["mean_draw_submit_ms"], 0.75)
            self.assertEqual(result["measured_upload_bytes"], 0)
            self.assertEqual(result["measured_vertices"], 0)
            self.assertEqual(result["measured_indices"], 0)
            self.assertEqual(result["last_draws"], 10)
            self.assertEqual(result["last_visible_sections"], 4)
            self.assertEqual(result["peak_working_set_bytes"], 3000)
            self.assertEqual(result["peak_private_bytes"], 4000)
            self.assertTrue(result["steady_last_five_seconds"])
            self.assertTrue(summarize_scale.summarize([result])["128"]
                            ["all_steady_last_five_seconds"])

    def test_streaming_rows_are_not_steady_and_retain_totals(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            run_dir = self.write_run(root, [self.row(1, 128) for _ in range(5)])
            result = summarize_scale.read_run(run_dir)
            self.assertFalse(result["steady_last_five_seconds"])
            self.assertEqual(result["measured_upload_bytes"], 640)
            self.assertEqual(result["measured_vertices"], 200)
            self.assertEqual(result["measured_indices"], 300)
            self.assertEqual(result["measured_mesh_jobs"], 5)
            self.assertEqual(result["measured_staging_growths"], 10)
            self.assertEqual(result["mean_worker_mesh_ms_per_frame"], 0.5)
            self.assertEqual(result["mean_upload_ms_per_frame"], 0.25)
            self.assertEqual(result["tail_mesh_jobs"], 5)

    def test_missing_completion_marker_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            run_dir = self.write_run(root, [self.row()], done=False)
            with self.assertRaisesRegex(ValueError, "completion marker"):
                summarize_scale.read_run(run_dir)


if __name__ == "__main__":
    unittest.main()
