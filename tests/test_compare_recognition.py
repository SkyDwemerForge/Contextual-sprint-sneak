"""Tests for tools/compare_recognition.py, with synthetic logs in the format of
specs/002-sprint-sneak-recognition/contracts/diagnostic-log.md."""

import contextlib
import io
import sys
import tempfile
import unittest
from datetime import datetime, timedelta
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))

import compare_recognition as cr  # noqa: E402

START = datetime(2026, 12, 25, 12, 0, 0)

IDLE = dict(bit=0, flag=0, cond=0, graph=0, sneak=0, held=0, block=0, attack=0, stagger=0, weapon=3, move=1, menu=0)
ON = dict(bit=1, flag=1, cond=1, graph=1)
OFF = dict(bit=0, flag=0, cond=0, graph=0)


class Log:
    """Builds a log. Times are milliseconds since the start."""

    def __init__(self):
        self.lines = []
        self.mode_name = "ssc"
        self.values = dict(IDLE)

    def raw(self, ms, text):
        stamp = (START + timedelta(milliseconds=ms)).strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
        self.lines.append(f"[{stamp}] [global] [info] {text}")

    def mode(self, ms, mode, scenario):
        self.mode_name = mode
        self.values = dict(IDLE)
        self.raw(ms, f"[Diag] mode={mode} scenario={scenario} runtime=1.7.104.0")

    def diag(self, ms, text):
        self.raw(ms, f"[Diag][{self.mode_name}] {text}")

    def state(self, ms, **changes):
        self.values.update(changes)
        fields = " ".join(f"{k}={v}" for k, v in self.values.items())
        self.diag(ms, f"state who=player {fields} speed=0.0 s1=00000000 s2=00000000 stamina=100.0")

    def key(self, ms, kind, event="Sprint", src=None, accepted=1, dev=0, id_=0, count=1):
        src = src or ("ssc" if self.mode_name == "ssc" else "real")
        self.diag(ms, f"input event={event} src={src} type={kind} dev={dev} id={id_} accepted={accepted} count={count}")

    def anim(self, ms, event, accepted=1):
        self.diag(ms, f"anim event={event} accepted={accepted} main=1")

    def stamina(self, ms, value, phase, who="player"):
        self.diag(ms, f"stamina who={who} value={value:.2f} max=100.00 phase={phase}")

    def run(self, ms, off_after=100, length=1000):
        """Down, sprint, stop moving after `length`, all signals off `off_after` later."""
        self.key(ms, "D")
        self.anim(ms + 5, "SprintStart")
        self.state(ms + 30, **ON)
        self.key(ms + length - 200, "U")
        self.state(ms + length, move=0)
        self.state(ms + length + off_after, **OFF)
        self.state(ms + length + off_after + 100, move=1)

    def stats(self):
        return cr.analyze([self.lines])


class Drain(unittest.TestCase):
    def test_drain_rate_and_recovery_delay(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.key(1000, "D")
        log.state(1000, **ON)
        for i in range(11):
            log.stamina(1000 + i * 100, 100 - i, "drain")  # 10 per second
        log.state(2000, **OFF)
        log.stamina(2000, 90, "recover")
        for i in range(1, 5):
            log.stamina(2000 + i * 100, 90, "recover")
        log.stamina(2500, 91, "recover")
        s = log.stats()["Q1", "ssc"]
        self.assertAlmostEqual(s.drain["player"].rate, 10.0, places=3)
        self.assertEqual(s.recovery["player"], [500.0])

    def test_paused_time_is_not_drain(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.state(1000, **ON)
        log.stamina(1000, 100, "drain")
        log.stamina(1100, 99, "drain")
        log.state(1150, menu=1)
        log.state(3150, menu=0)
        log.stamina(3200, 98, "drain")
        log.stamina(3300, 97, "drain")
        self.assertAlmostEqual(log.stats()["Q1", "ssc"].drain["player"].rate, 10.0, places=3)

    def test_empty_stamina_does_not_lower_the_rate(self):
        log = Log()
        log.mode(0, "ssc", "Q7")
        log.state(1000, **ON)
        for ms, value in ((1000, 2), (1100, 1), (1200, 0), (1300, 0), (1400, 0)):
            log.stamina(ms, value, "drain")
        self.assertAlmostEqual(log.stats()["Q7", "ssc"].drain["player"].rate, 10.0, places=3)

    def test_mount_is_separate(self):
        log = Log()
        log.mode(0, "ref", "Q9")
        log.diag(1000, "state who=mount bit=1 graph=n/a speed=0.0 stamina=100.0")
        log.stamina(1000, 100, "drain", "mount")
        log.stamina(1100, 98, "drain", "mount")
        s = log.stats()["Q9", "ref"]
        self.assertAlmostEqual(s.drain["mount"].rate, 20.0, places=3)
        self.assertIsNone(s.drain["player"].rate)
        self.assertEqual(s.mount_on["bit"], 1)


class Runs(unittest.TestCase):
    def test_end_delay_from_stopping_to_each_signal(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.key(1000, "D")
        log.state(1050, **ON)
        log.key(1500, "U")  # the sprint goes on after the release
        log.state(2000, move=0)
        log.state(2100, bit=0, cond=0)
        log.state(2300, flag=0, graph=0)
        s = log.stats()["Q1", "ssc"]
        self.assertEqual(s.runs, 1)
        self.assertEqual(s.end_delay["bit"], [100.0])
        self.assertEqual(s.end_delay["graph"], [300.0])
        self.assertEqual(s.end_delay["last"], [300.0])

    def test_two_starts_in_one_gesture(self):
        log = Log()
        log.mode(0, "ssc", "Q4")
        log.key(1000, "D")
        log.anim(1010, "SneakSprintStartRoll")
        log.key(1150, "D")  # re-press of the same gesture
        log.anim(1160, "SneakSprintStartRoll")
        log.anim(1170, "SneakSprintStartRoll", accepted=0)
        log.key(2000, "U")
        s = log.stats()["Q4", "ssc"]
        self.assertEqual(s.starts, [2])

    def test_each_down_is_a_gesture_in_reference(self):
        log = Log()
        log.mode(0, "ref", "Q1")
        log.key(1000, "D")
        log.key(3000, "D")  # the Up was lost, for example in a menu
        log.anim(3010, "SprintStart")
        self.assertEqual(log.stats()["Q1", "ref"].starts, [0, 1])

    def test_drop_while_held(self):
        log = Log()
        log.mode(0, "ssc", "Q7")
        log.key(1000, "D")
        log.state(1030, **ON)
        log.state(1500, **OFF)
        log.state(1532, **ON)
        log.key(2000, "U")
        log.state(2100, **OFF)
        s = log.stats()["Q7", "ssc"]
        self.assertEqual((s.runs, s.drops, s.resumes), (1, 1, 1))

    def test_signal_that_never_turns_on(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.key(1000, "D")
        log.state(1030, bit=1, flag=1, graph=1)
        log.key(2000, "U")
        log.state(2100, **OFF)
        log.mode(10000, "ref", "Q1")
        log.run(11000)
        result = log.stats()
        self.assertEqual(result["Q1", "ssc"].runs_with["cond"], 0)
        self.assertEqual(result["Q1", "ssc"].runs_with["bit"], 1)
        self.assertEqual(result["Q1", "ref"].runs_with["cond"], 1)

    def test_unreadable_signal_is_reported_as_such(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.values["cond"] = "n/a"
        log.key(1000, "D")
        log.state(1030, bit=1)
        self.assertIn("cond", log.stats()["Q1", "ssc"].unreadable)

    def test_real_event_accepted_in_ssc(self):
        log = Log()
        log.mode(0, "ssc", "Q11")
        log.key(1000, "H", src="real", accepted=1, id_=42, count=30)
        log.key(1100, "H", src="real", accepted=0, id_=56, count=5)
        real = log.stats()["Q11", "ssc"].real
        self.assertEqual(real["Sprint", 0, 42, True], 30)
        self.assertEqual(real["Sprint", 0, 56, False], 5)

    def test_hits_and_sneak(self):
        log = Log()
        log.mode(0, "ref", "Q5")
        log.state(1000, sneak=1)
        log.diag(1500, 'hit target="Bandido da Estrada" attack=attackStart type=n/a crit=1 sneakAttack=1 '
                       "sneakBonus=6.0 power=0 cond=0 damage=40.0")
        log.state(2000, sneak=0)
        s = log.stats()["Q5", "ref"]
        self.assertEqual((s.hits, s.crits, s.sneak_attacks), (1, 1, 1))
        self.assertEqual((s.sneak_on, s.sneak_off), (1, 1))


class Interruptions(unittest.TestCase):
    def start(self, scenario, mode="ssc"):
        log = Log()
        log.mode(0, mode, scenario)
        log.key(1000, "D")
        log.state(1030, **ON)
        return log

    def test_stop_moving(self):
        log = self.start("Q6-parar")
        log.state(2000, move=0)
        log.state(2150, **OFF)
        self.assertEqual(log.stats()["Q6-parar", "ssc"].end_delay["last"], [150.0])

    def test_two_stops_in_one_gesture(self):
        log = self.start("Q6-parar")
        log.state(2000, move=0)
        log.state(2150, **OFF)
        log.state(3000, move=1)
        log.state(3300, **ON)
        log.state(4000, move=0)
        log.state(4250, **OFF)
        self.assertEqual(log.stats()["Q6-parar", "ssc"].end_delay["last"], [150.0, 250.0])

    def test_staggered(self):
        log = self.start("Q6-atingido")
        log.state(2000, stagger=1, bit=0)
        log.state(2080, **OFF)
        s = log.stats()["Q6-atingido", "ssc"]
        self.assertEqual(s.end_delay["bit"], [0.0])
        self.assertEqual(s.end_delay["last"], [80.0])

    def test_cancel_by_attack_jump_and_sheathe(self):
        for name, cancel in (
            ("attack", lambda log: log.state(2000, attack=1)),
            ("jump", lambda log: log.anim(2000, "JumpStandingStart")),
            ("weapon", lambda log: log.state(2000, weapon=4)),
        ):
            with self.subTest(name):
                log = self.start("Q6-cancelar")
                cancel(log)
                log.state(2120, **OFF)
                self.assertEqual(log.stats()["Q6-cancelar", "ssc"].end_delay["last"], [120.0])

    def test_menu_discounts_the_pause(self):
        log = self.start("Q6-menu")
        log.state(2000, menu=1)
        log.key(3000, "U")  # released inside the menu
        log.state(7000, menu=0)
        log.state(7090, **OFF)
        self.assertEqual(log.stats()["Q6-menu", "ssc"].end_delay["last"], [90.0])

    def test_movement_inside_a_menu_is_ignored(self):
        log = self.start("Q6-menu")
        log.state(2000, menu=1)
        log.state(3000, move=0)
        log.state(4000, move=1)
        log.state(5000, menu=0)
        log.state(5060, **OFF)
        s = log.stats()["Q6-menu", "ssc"]
        self.assertEqual((s.end_delay["last"], s.kept_on), ([60.0], 0))

    def test_stopping_before_the_interruption_is_discarded(self):
        log = self.start("Q6-atingido")
        log.state(2050, move=0)
        log.state(2100, **OFF)
        s = log.stats()["Q6-atingido", "ssc"]
        self.assertEqual(s.end_delay["last"], [])
        self.assertEqual(s.discarded, 1)

    def test_sprint_that_survives_until_stopping(self):
        log = self.start("Q6-cancelar")
        log.state(2000, attack=1)
        log.key(2500, "U")
        log.state(3000, move=0)
        log.state(3100, **OFF)
        s = log.stats()["Q6-cancelar", "ssc"]
        self.assertEqual(s.end_delay["last"], [])
        self.assertEqual(s.kept_on, 1)

    def test_signal_stuck_at_the_end(self):
        log = self.start("Q6-parar")
        log.state(2000, move=0)
        log.state(2100, bit=0)
        s = log.stats()["Q6-parar", "ssc"]
        self.assertEqual(s.end_delay["bit"], [100.0])
        self.assertEqual(s.stuck, 1)

    def test_prefix_keeps_the_rule(self):
        log = self.start("Q10-Q6-parar")
        log.state(2000, move=0)
        log.state(2100, **OFF)
        self.assertEqual(log.stats()["Q10-Q6-parar", "ssc"].end_delay["last"], [100.0])


class Scenarios(unittest.TestCase):
    def test_scenarios_are_not_mixed(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.run(1000, off_after=100)
        log.mode(5000, "ssc", "Q4")
        log.run(6000, off_after=900)
        result = log.stats()
        self.assertEqual(result["Q1", "ssc"].end_delay["last"], [100.0])
        self.assertEqual(result["Q4", "ssc"].end_delay["last"], [900.0])

    def test_logs_are_joined_by_scenario(self):
        first, second = Log(), Log()
        for log in (first, second):
            log.mode(0, "ssc", "Q1")
            log.run(1000)
        self.assertEqual(cr.analyze([first.lines, second.lines])["Q1", "ssc"].runs, 2)


class CommandLine(unittest.TestCase):
    def run_main(self, *logs):
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as folder:
            paths = []
            for i, log in enumerate(logs):
                path = Path(folder) / f"{i}.log"
                path.write_text("\n".join(["[SSC] Tap → Sneak", *log.lines]), encoding="utf-8")
                paths.append(str(path))
            with contextlib.redirect_stdout(out):
                code = cr.main(paths)
        return code, out.getvalue()

    def test_one_mode_only_is_code_1(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.run(1000)
        code, text = self.run_main(log)
        self.assertEqual(code, 1)
        self.assertIn("só tem o modo ssc", text)

    def test_both_modes_is_code_0(self):
        log = Log()
        log.mode(0, "ssc", "Q1")
        log.run(1000)
        log.mode(5000, "ref", "Q1")
        log.run(6000)
        code, text = self.run_main(log)
        self.assertEqual(code, 0)
        self.assertIn("Q1", text)

    def test_no_scenario_is_left_out(self):
        log = Log()
        log.mode(0, "ssc", "none")
        log.run(1000)
        log.mode(5000, "ref", "none")
        log.run(6000)
        code, text = self.run_main(log)
        self.assertEqual(code, 1)
        self.assertIn("scenario=none", text)


if __name__ == "__main__":
    unittest.main()
