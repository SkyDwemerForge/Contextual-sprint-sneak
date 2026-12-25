"""Tests for tools/analyze_direction.py, with synthetic logs in the format of
specs/003-sprint-any-direction/contracts/tdm-integration.md."""

import contextlib
import io
import sys
import tempfile
import unittest
from datetime import datetime, timedelta
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))

import analyze_direction as ad  # noqa: E402

START = datetime(2026, 12, 25, 12, 0, 0)
BACK = "0.00,-1.00"
RIGHT = "1.00,0.00"
FRONT = "0.00,1.00"


class Log:
    """Builds a log. Times are milliseconds since the start."""

    def __init__(self, scenario="P1"):
        self.lines = []
        self.values = dict(bit=0, attack=0, stagger=0, move=1, menu=0)
        self.raw(0, f"[Diag] mode=ssc scenario={scenario} runtime=1.7.104.0")

    def raw(self, ms, text):
        stamp = (START + timedelta(milliseconds=ms)).strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
        self.lines.append(f"[{stamp}] [global] [info] {text}")

    def state(self, ms, **changes):
        self.values.update(changes)
        fields = " ".join(f"{k}={v}" for k, v in self.values.items())
        self.raw(ms, f"[Diag][ssc] state who=player {fields}")

    def key(self, ms, kind):
        self.raw(ms, f"[Diag][ssc] input event=Sprint src=ssc type={kind} dev=0 id=0 accepted=1 count=1")

    def dir(self, ms, phase="running", raw=BACK, want=180.0, yaw=180.0, cam=0.0, speed=500.0, ok=1, lock=0, attack=0):
        self.raw(
            ms,
            f"[Diag][ssc] dir phase={phase} raw={raw} want={want} yaw={yaw} cam={cam} speed={speed} sprint=1 "
            f"attack={attack} lock={lock} ok={ok} mode=1 blocked=none",
        )

    def hit(self, ms, yaw):
        self.raw(ms, f'[Diag][ssc] hit target="Um Dois" attack=attackPowerStart_Sprint crit=1 damage=21.4 yaw={yaw}')

    def run(self, ms, length=2000, **values):
        """Press, sprint 100 ms later, stop after `length`."""
        self.key(ms, "D")
        self.dir(ms, **values)
        self.state(ms + 100, bit=1)
        for t in range(200, 100 + length, 100):
            self.dir(ms + t, **values)
        end = ms + 100 + length
        self.dir(end, phase="idle", raw="0.00,0.00", want="n/a", ok="n/a")
        self.state(end, bit=0, move=0)
        self.key(end + 50, "U")
        self.state(end + 500, move=1)


def runs(log, scenario="P1"):
    return ad.analyze([log.lines])[scenario]


class SectorTest(unittest.TestCase):
    def test_eight_sectors(self):
        cases = {
            (0, 1): "frente", (1, 1): "frente-direita", (1, 0): "direita", (1, -1): "trás-direita",
            (0, -1): "trás", (-1, -1): "trás-esquerda", (-1, 0): "esquerda", (-1, 1): "frente-esquerda",
        }  # fmt: skip
        for (x, y), name in cases.items():
            self.assertEqual(ad.sector(x, y), name)
        self.assertIsNone(ad.sector(0, 0))

    def test_angle_difference_wraps(self):
        self.assertAlmostEqual(ad.angle_diff(359, 1), -2)
        self.assertAlmostEqual(ad.angle_diff(1, 359), 2)
        self.assertAlmostEqual(abs(ad.angle_diff(0, 180)), 180)


class RunTest(unittest.TestCase):
    def test_backward_run(self):
        log = Log()
        log.run(1000)
        (run,) = runs(log)
        self.assertEqual(run.sector, "trás")
        self.assertTrue(run.started)
        self.assertAlmostEqual(run.start_ms, 100)
        self.assertAlmostEqual(run.duration_ms, 2000)
        self.assertAlmostEqual(run.speed, 500)
        self.assertEqual(run.yaw_error, 0)
        self.assertEqual(run.camera_change, 0)
        self.assertEqual((run.not_accepted, run.drops), (0, 0))
        self.assertEqual(run.return_ms, 0)
        self.assertFalse(run.lock_kept)

    def test_run_that_never_starts(self):
        log = Log()
        log.key(1000, "D")
        log.dir(1000, phase="idle", raw=RIGHT)
        log.key(3000, "U")
        log.run(5000)
        first, second = runs(log)
        self.assertEqual((first.sector, first.started), ("direita", False))
        self.assertTrue(second.started)

    def test_repeated_press_is_the_same_run(self):
        log = Log()
        log.key(900, "D")
        log.run(1050)
        (run,) = runs(log)
        self.assertAlmostEqual(run.start_ms, 250)

    def test_held_before_moving_counts_from_the_movement(self):
        log = Log()
        log.state(500, move=0)
        log.key(1000, "D")
        log.state(3000, move=1)
        log.dir(3000)
        log.state(3150, bit=1)
        (run,) = runs(log)
        self.assertAlmostEqual(run.start_ms, 150)

    def test_direction_change(self):
        log = Log()
        log.key(1000, "D")
        log.dir(1000)
        log.state(1100, bit=1)
        log.dir(1200)
        log.dir(1700, raw=RIGHT, want=90.0)
        log.state(1800, bit=0)  # lost while still moving
        log.state(1900, bit=1)
        log.dir(2000, raw=RIGHT, want=90.0, yaw=90.0)
        log.state(3000, bit=0, move=0)
        (run,) = runs(log)
        self.assertEqual(run.sector, "trás")
        self.assertEqual(run.changes, 1)
        self.assertEqual(run.drops, 1)

    def test_stopping_is_not_a_drop(self):
        for delay, drops in ((300, 0), (900, 1)):
            log = Log()
            log.key(1000, "D")
            log.state(1100, bit=1)
            log.state(2000, bit=0)
            log.state(2000 + delay, move=0)
            (run,) = runs(log)
            self.assertEqual(run.drops, drops)

    def test_yaw_camera_and_not_accepted(self):
        log = Log()
        log.key(1000, "D")
        log.dir(1000, cam=359.0, ok=0)
        log.state(1100, bit=1)
        log.dir(1200, yaw=20.0, cam=359.0, ok=0)
        log.dir(1610, yaw=172.0, cam=2.0)
        log.dir(1710, yaw=180.0, cam=0.0)
        log.state(2000, bit=0, move=0)
        (run,) = runs(log)
        self.assertAlmostEqual(run.yaw_error, 8)
        self.assertAlmostEqual(run.camera_change, 3)
        self.assertEqual(run.not_accepted, 2)

    def test_return_is_late_and_lock_kept(self):
        log = Log()
        log.key(1000, "D")
        log.state(1100, bit=1)
        log.dir(1200)
        log.state(2000, bit=0, move=0)
        log.dir(2250, phase="idle", lock=1, ok="n/a")
        (run,) = runs(log)
        self.assertAlmostEqual(run.return_ms, 250)
        self.assertTrue(run.lock_kept)

    def test_control_never_returned(self):
        log = Log()
        log.key(1000, "D")
        log.state(1100, bit=1)
        log.dir(1200)
        log.state(2000, bit=0, move=0)
        (run,) = runs(log)
        self.assertIsNone(run.return_ms)
        self.assertTrue(run.directed)

    def test_attack(self):
        log = Log("Q8")
        log.key(1000, "D")
        log.dir(1000)
        log.state(1100, bit=1)
        log.dir(1700, yaw=178.0)
        log.state(2000, attack=1)
        log.dir(2000, phase="attack", yaw=178.0, lock=1, attack=1)
        log.state(2180, bit=0)
        log.state(2700, attack=2)
        log.hit(2900, 170.0)
        log.hit(2901, 100.0)  # another target of the same blow
        log.state(3000, attack=3)
        log.state(3200, attack=1)  # combo
        log.dir(3210, phase="idle", ok="n/a")
        log.hit(3600, 10.0)
        (run,) = runs(log, "Q8")
        self.assertAlmostEqual(run.hit_error, 8)
        self.assertAlmostEqual(run.return_ms, 10)
        self.assertEqual(run.drops, 0)

    def test_front_run_is_not_directed(self):
        log = Log()
        log.run(1000, phase="idle", raw=FRONT, want=0.0, yaw=0.0, ok="n/a")
        (run,) = runs(log)
        self.assertEqual(run.sector, "frente")
        self.assertFalse(run.directed)

    def test_real_key_presses_are_ignored(self):
        log = Log()
        log.raw(1000, "[Diag][ssc] input event=Sprint src=real type=D dev=2 id=256 accepted=0 count=1")
        self.assertEqual(runs(log), [])


class MainTest(unittest.TestCase):
    def call(self, lines):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.log"
            path.write_text("\n".join(lines), encoding="utf-8")
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                code = ad.main([str(path)])
        return code, out.getvalue()

    def test_report(self):
        log = Log()
        log.run(1000)
        log.run(5000, raw=RIGHT, want=90.0, yaw=90.0)
        code, text = self.call(log.lines)
        self.assertEqual(code, 0)
        for expected in ("P1", "trás", "direita", "2 de 2"):
            self.assertIn(expected, text)

    def test_no_runs(self):
        code, _ = self.call(["nothing"])
        self.assertEqual(code, 1)


if __name__ == "__main__":
    unittest.main()
