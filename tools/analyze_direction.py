"""Measures the sprints of a [Diag] log of Sprint Sneak Contextual by the direction the player asked for.

    python tools/analyze_direction.py <log> [<log> ...]

The `dir` lines are described in specs/003-sprint-any-direction/contracts/tdm-integration.md and the
others in specs/002-sprint-sneak-recognition/contracts/diagnostic-log.md. Stamina is measured by
compare_recognition.py. Exits with 1 when the logs have no sprint.
"""

import math
import re
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from datetime import datetime

LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\].*?\[Diag\](?:\[(ssc|ref)\])? (.*)$")
FIELD = re.compile(r'(\w+)=("[^"]*"|\S+)')

SECTORS = (
    "frente", "frente-direita", "direita", "trás-direita",
    "trás", "trás-esquerda", "esquerda", "frente-esquerda",
)  # fmt: skip

# The character has this long to turn before its direction and speed are measured.
SETTLE_MS = 500.0
MIN_DURATION_MS = 2000.0  # SC-001

# When the player lets go of the stick, the sprint ends up to this long before the movement does.
STOP_MS = 400.0


def sector(x, y):
    """The nearest of the 8 directions, relative to the camera, or None without input."""
    if x == 0 and y == 0:
        return None
    return SECTORS[round(math.degrees(math.atan2(x, y)) / 45) % 8]


def angle_diff(a, b):
    """a - b, in degrees, from -180 to 180."""
    return (a - b + 180) % 360 - 180


def number(text):
    return None if text in (None, "n/a") else float(text)


def average(values):
    values = [v for v in values if v is not None]
    return sum(values) / len(values) if values else None


@dataclass
class Run:
    """One sprint gesture, from the press to the end of the sprint or of the attack it led to."""

    pressed_at: float
    moving_since: float
    sector: str = None
    started_at: float = None
    ended_at: float = None
    drops: int = 0  # the sprint was lost while still moving, with no attack, menu or stagger
    changes: int = 0  # the asked direction moved to another sector
    not_accepted: int = 0
    directed: bool = False  # the feature acted
    yaw_error: float = None
    return_ms: float = None
    lock_kept: bool = False
    hit_error: float = None
    first_camera: float = None
    camera_change: float = None
    speeds: list = field(default_factory=list)
    last_sector: str = None
    run_yaw: float = None  # direction of the character just before the attack
    attacked: bool = False
    attack_over_at: float = None
    returned: bool = False

    @property
    def started(self):
        return self.started_at is not None

    @property
    def start_ms(self):
        return self.started_at - max(self.pressed_at, self.moving_since) if self.started else None

    @property
    def duration_ms(self):
        return self.ended_at - self.started_at if self.started and self.ended_at is not None else None

    @property
    def speed(self):
        return average(self.speeds)


class Reader:
    """Reads the lines between two mode lines."""

    def __init__(self, runs):
        self.runs = runs
        self.run = None
        self.held = False
        self.state = {}
        self.moving_since = -math.inf
        self.dropped_at = None

    def on_input(self, now, values):
        if values["event"] != "Sprint" or values["src"] != "ssc" or values["accepted"] != "1":
            return
        if values["type"] == "U":
            self.held = False
        elif values["type"] == "D":
            # The mod repeats the press within a gesture, and a sprint outlives the button.
            if not self.held and self.state.get("bit") != "1":
                self.run = Run(now, self.moving_since)
                self.dropped_at = None
                self.runs.append(self.run)
            self.held = True

    def on_state(self, now, values):
        if values.get("who") != "player":
            return
        before, self.state = self.state, values
        if values["move"] == "1" and before.get("move") == "0":
            self.moving_since = now
            if self.run and not self.run.started:
                self.run.moving_since = now
        elif values["move"] == "0" and self.dropped_at is not None:
            if self.run and now - self.dropped_at <= STOP_MS:
                self.run.drops -= 1  # the player was stopping
            self.dropped_at = None

        run = self.run
        if not run:
            return
        if values["bit"] == "1" and before.get("bit") != "1":
            self.dropped_at = None
            if not run.started:
                run.started_at = now
            elif not run.attacked and values["move"] == "1" and before.get("move") == "1":
                run.ended_at = None  # the same gesture got the sprint back
            else:
                return
        elif values["bit"] != "1" and before.get("bit") == "1":
            run.ended_at = now
            if values["move"] == "1" and all(values.get(k, "0") == "0" for k in ("attack", "menu", "stagger")):
                run.drops += 1
                self.dropped_at = now

        attack, last = int(values["attack"]), int(before.get("attack", 0))
        if attack and not last and before.get("bit") == "1":
            run.attacked = True
        elif run.attacked and run.attack_over_at is None and last and (attack == 0 or (attack == 1 and last > 1)):
            run.attack_over_at = now

    def on_dir(self, now, values):
        run = self.run
        if not run:
            return
        x, y = map(float, values["raw"].split(","))
        want, yaw, camera, speed = (number(values.get(k)) for k in ("want", "yaw", "cam", "speed"))
        phase = values["phase"]

        if phase == "idle" and run.directed and not run.returned:
            end = run.attack_over_at if run.attacked else run.ended_at
            # Pointing forward also makes the feature stop, in the middle of the sprint.
            if end is not None or values["sprint"] != "1" or sector(x, y) is None:
                run.returned = True
                run.return_ms = max(now - end, 0.0) if end is not None else 0.0
                run.lock_kept = values["lock"] == "1"
        if run.ended_at is not None or run.returned:
            return

        run.directed |= phase == "running"
        run.not_accepted += values["ok"] == "0"
        name = sector(x, y)
        if name and phase != "attack":
            if run.sector is None:
                run.sector = name
            elif name != run.last_sector:
                run.changes += 1
            run.last_sector = name
        if not run.started or run.attacked:
            return

        run.run_yaw = yaw
        if camera is not None:
            if run.first_camera is None:
                run.first_camera = camera
            change = abs(angle_diff(camera, run.first_camera))
            run.camera_change = max(run.camera_change or 0.0, change)
        if now - run.started_at >= SETTLE_MS:
            if speed is not None:
                run.speeds.append(speed)
            if run.yaw_error is None and want is not None and not run.changes:
                run.yaw_error = abs(angle_diff(yaw, want))

    def on_hit(self, now, values):
        run = self.run
        yaw = number(values.get("yaw"))
        if run and run.attacked and run.hit_error is None and yaw is not None and run.run_yaw is not None:
            run.hit_error = abs(angle_diff(yaw, run.run_yaw))

    HANDLERS = {"input": on_input, "state": on_state, "dir": on_dir, "hit": on_hit}


def analyze(logs):
    """Returns {scenario: [Run]} for a list of logs, each a sequence of lines. Skips reference mode."""
    result = defaultdict(list)
    for lines in logs:
        reader = Reader(result["none"])
        for line in lines:
            match = LINE.match(line)
            if not match:
                continue
            stamp, mode, text = match.groups()
            values = dict(FIELD.findall(text))
            if mode is None:
                if text.startswith("mode="):
                    reader = Reader(result[values["scenario"]])
                continue
            handler = Reader.HANDLERS.get(text.split(" ", 1)[0])
            if handler and mode == "ssc":
                now = datetime.strptime(stamp, "%Y-%m-%d %H:%M:%S.%f").timestamp() * 1000.0
                handler(reader, now, values)
    return result


# --- Report ---


def show(value, digits=0):
    return "-" if value is None else f"{value:.{digits}f}"


def worst(values):
    return max((v for v in values if v is not None), default=None)


def print_table(header, rows):
    widths = [max(len(row[i]) for row in (header, *rows)) for i in range(len(header))]
    for row in (header, *rows):
        print("  " + "  ".join(cell.ljust(width) for cell, width in zip(row, widths)).rstrip())
    print()


def report(scenario, runs):
    good = sum(1 for r in runs if r.started and (r.duration_ms or 0) >= MIN_DURATION_MS)
    print(f"== {scenario}: {sum(r.started for r in runs)} de {len(runs)} iniciaram, {good} duraram 2 s ou mais ==\n")

    rows = []
    for name in (*SECTORS, None):
        group = [r for r in runs if r.sector == name]
        if group:
            rows.append((
                name or "sem direção",
                f"{sum(r.started for r in group)} de {len(group)}",
                show(average(r.start_ms for r in group)),
                show(average(r.duration_ms for r in group)),
                show(average(r.speed for r in group)),
                show(worst(r.yaw_error for r in group), 1),
                show(worst(r.camera_change for r in group), 1),
                str(sum(r.changes for r in group)),
                str(sum(r.drops for r in group)),
                str(sum(r.not_accepted for r in group)),
                show(worst(r.return_ms for r in group)),
                show(worst(r.hit_error for r in group), 1),
            ))  # fmt: skip
    print_table(
        ("Direção", "Iniciaram", "Início ms", "Duração ms", "Velocidade", "Giro máx °", "Câmera máx °",
         "Mudanças", "Quedas", "ok=0", "Devolução máx ms", "Golpe máx °"),
        rows,
    )  # fmt: skip

    for index, run in enumerate(runs, 1):
        problems = []
        if not run.started:
            problems.append("não iniciou")
        if run.drops:
            problems.append(f"caiu {run.drops}x andando")
        if run.not_accepted:
            problems.append(f"{run.not_accepted} linhas com ok=0")
        if run.directed and not run.returned:
            problems.append("sem linha de devolução do controle")
        if run.lock_kept:
            problems.append("TDM_LockRotation continuou ligada")
        if problems:
            print(f"  Corrida {index} ({run.sector or 'sem direção'}): {'; '.join(problems)}")
    print()


def main(paths):
    if not paths:
        print(__doc__, file=sys.stderr)
        return 2
    logs = []
    for path in paths:
        with open(path, encoding="utf-8", errors="replace") as file:
            logs.append(file.read().splitlines())
    scenarios = {name: runs for name, runs in analyze(logs).items() if runs}
    if not scenarios:
        print("Nenhuma corrida encontrada.", file=sys.stderr)
        return 1
    for name, runs in scenarios.items():
        report(name, runs)
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main(sys.argv[1:]))
