"""Compares the [Diag] logs of the two test modes of Sprint Sneak Contextual, per scenario.

    python tools/compare_recognition.py <log> [<log> ...]

"ssc" is the mod working as usual and "ref" is the game's own keys. The log format is in
specs/002-sprint-sneak-recognition/contracts/diagnostic-log.md. Exits with 1 when no scenario has
both modes. A difference between the modes is not an error: finding its cause is up to the reader.
"""

import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from datetime import datetime

LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\].*?\[Diag\](?:\[(ssc|ref)\])? (.*)$")
FIELD = re.compile(r'(\w+)=("[^"]*"|\S+)')

SIGNALS = ("bit", "flag", "cond", "graph")
START_EVENTS = {"sprintstart", "sneaksprintstartroll", "blockbashsprint"}
NO_SCENARIO = "none"

# Two samples further apart than this do not measure a continuous drain (they come every 100 ms).
MAX_SAMPLE_GAP_MS = 500.0


@dataclass
class Drain:
    spent: float = 0.0
    ms: float = 0.0

    @property
    def rate(self):
        return self.spent / self.ms * 1000.0 if self.ms else None


@dataclass
class Stats:
    """What was measured for one scenario in one mode."""

    runs: int = 0
    runs_with: Counter = field(default_factory=Counter)  # signal -> runs in which it turned on
    turned_off: Counter = field(default_factory=Counter)
    unreadable: set = field(default_factory=set)
    drain: dict = field(default_factory=lambda: {"player": Drain(), "mount": Drain()})
    recovery: dict = field(default_factory=lambda: {"player": [], "mount": []})
    end_delay: dict = field(default_factory=lambda: {name: [] for name in (*SIGNALS, "last")})
    discarded: int = 0  # stopped moving before the interruption the scenario measures
    kept_on: int = 0  # interrupted, but still sprinting when the player stopped moving
    stuck: int = 0  # interrupted and never seen off
    starts: list = field(default_factory=list)  # accepted start events, per gesture
    drops: int = 0
    resumes: int = 0
    mount_on: Counter = field(default_factory=Counter)
    mount_off: Counter = field(default_factory=Counter)
    sneak_presses: int = 0
    sneak_on: int = 0
    sneak_off: int = 0
    hits: int = 0
    crits: int = 0
    sneak_attacks: int = 0
    real: Counter = field(default_factory=Counter)  # (event, dev, id, accepted) -> events
    anims: Counter = field(default_factory=Counter)  # (event, accepted) -> events
    perks: dict = field(default_factory=lambda: defaultdict(Counter))  # (perk, idle) -> results


class Stamina:
    """Drain and recovery of one actor, from its samples and its sprint bit."""

    def __init__(self, drain, recovery):
        self.drain = drain
        self.recovery = recovery
        self.sprinting = False
        self.previous = None  # (clock, value), only between samples of the same stretch
        self.stopped_at = None

    def set_sprinting(self, sprinting, clock):
        if sprinting == self.sprinting:
            return
        self.sprinting = sprinting
        self.previous = None
        self.stopped_at = None if sprinting else clock

    def sample(self, value, clock):
        if self.previous:
            before, last = self.previous
            if self.sprinting:
                # At zero the drain is cut short, so the sample would lower the rate.
                if clock - before <= MAX_SAMPLE_GAP_MS and value > 0.0:
                    self.drain.spent += last - value
                    self.drain.ms += clock - before
            elif self.stopped_at is not None and value > last + 0.005:
                self.recovery.append(clock - self.stopped_at)
                self.stopped_at = None
        self.previous = (clock, value)


class Segment:
    """The lines between two mode lines. Times are in ms and exclude the time the game was paused."""

    def __init__(self, stats, scenario, mode):
        self.stats = stats
        self.mode = mode
        # A prefix does not change the rule: "Q10-Q6-parar" is measured like "Q6-parar".
        # Releasing the button is not an interruption: as in the unmodded game, the sprint goes on
        # until the player stops moving, and that is what the other scenarios measure from.
        match = re.search(r"Q6-(cancelar|parar|atingido|menu)$", scenario)
        self.rule = match.group(1) if match else "parar"
        self.own_source = "ssc" if mode == "ssc" else "real"

        self.paused_since = None
        self.paused_total = 0.0

        self.state = {}
        self.moving = False
        self.on = set()  # sprint signals that are on
        self.run_signals = None  # signals seen during the current run
        self.gesture = False
        self.dropped = False
        self.measure_from = None
        self.measured = set()
        self.discarded_run = False

        self.mount_state = {}
        self.stamina = {who: Stamina(stats.drain[who], stats.recovery[who]) for who in ("player", "mount")}

    def clock(self, now):
        paused = now - self.paused_since if self.paused_since is not None else 0.0
        return now - self.paused_total - paused

    # --- Interruptions ---

    def interrupt(self, now):
        if self.on and self.measure_from is None and not self.discarded_run:
            self.measure_from = self.clock(now)
            self.measured = set(self.on)

    def signal_off(self, name, now):
        self.stats.turned_off[name] += 1
        if self.measure_from is not None and name in self.measured:
            self.stats.end_delay[name].append(self.clock(now) - self.measure_from)
            self.measured.discard(name)

    def all_off(self, now):
        if self.measure_from is not None:
            self.stats.end_delay["last"].append(self.clock(now) - self.measure_from)
        self.measure_from = None
        self.discarded_run = False
        if not self.gesture:
            self.end_run()

    def end_run(self):
        if self.run_signals:
            self.stats.runs += 1
            self.stats.runs_with.update(self.run_signals)
        self.run_signals = None

    def finish(self):
        if self.measure_from is not None:
            self.stats.stuck += 1
        self.end_run()

    # --- Lines ---

    def on_state(self, now, values):
        if values.get("who") == "mount":
            self.on_mount(now, values)
            return

        previous = self.state
        self.state = values

        def changed(name, target):
            return values.get(name) == target and previous.get(name, "0") != target

        if changed("menu", "1"):
            self.paused_since = now
        elif values.get("menu") == "0" and self.paused_since is not None:
            self.paused_total += now - self.paused_since
            self.paused_since = None

        # The interruption comes first: a signal that turns off in the same poll took 0 ms.
        if (
            (self.rule == "atingido" and changed("stagger", "1"))
            or (self.rule == "menu" and changed("menu", "1"))
            or (
                self.rule == "cancelar"
                and (
                    (values.get("attack") != "0" and previous.get("attack", "0") == "0")
                    or (previous and values.get("weapon") != previous.get("weapon"))
                )
            )
        ):
            self.interrupt(now)

        # Inside a menu the movement input means nothing.
        if self.paused_since is None:
            moving = values.get("move") == "1"
            if self.moving and not moving:
                self.on_stop_moving(now)
            self.moving = moving

        bit_before = "bit" in self.on
        was_on = bool(self.on)
        for name in SIGNALS:
            value = values.get(name)
            if value == "n/a":
                self.stats.unreadable.add(name)
            if value == "1" and name not in self.on:
                self.on.add(name)
                self.run_signals = (self.run_signals or set()) | {name}
            elif value != "1" and name in self.on:
                self.on.discard(name)
                self.signal_off(name, now)
        bit = "bit" in self.on
        if bit != bit_before:
            self.stamina["player"].set_sprinting(bit, self.clock(now))
            if not bit and self.gesture:
                self.stats.drops += 1
                self.dropped = True
            elif bit and self.dropped:
                self.stats.resumes += 1
                self.dropped = False
        if was_on and not self.on:
            self.all_off(now)

        if changed("sneak", "1"):
            self.stats.sneak_on += 1
        elif values.get("sneak") == "0" and previous.get("sneak") == "1":
            self.stats.sneak_off += 1

    def on_mount(self, now, values):
        for name in ("bit", "graph"):
            before, after = self.mount_state.get(name, "0") == "1", values.get(name) == "1"
            if after and not before:
                self.stats.mount_on[name] += 1
            elif before and not after:
                self.stats.mount_off[name] += 1
        self.mount_state = values
        self.stamina["mount"].set_sprinting(values.get("bit") == "1", self.clock(now))

    def on_stamina(self, now, values):
        track = self.stamina.get(values.get("who"))
        if track:
            track.sample(float(values["value"]), self.clock(now))

    def on_input(self, now, values):
        event, source = values["event"], values["src"]
        accepted = values["accepted"] == "1"
        if self.mode == "ssc" and source == "real":
            self.stats.real[event, int(values["dev"]), int(values["id"]), accepted] += int(values["count"])
        if source != self.own_source or not accepted:
            return

        kind = values["type"]
        if event == "Sneak":
            if kind == "D":
                self.stats.sneak_presses += 1
        elif kind == "D":
            # The mod repeats the Down within a gesture; a real key only sends it when pressed.
            if not self.gesture or self.mode == "ref":
                if not self.on:
                    self.end_run()
                self.stats.starts.append(0)
                self.dropped = False
            self.gesture = True
        elif kind == "U":
            self.gesture = False
            self.dropped = False
            if not self.on:
                self.end_run()

    def on_stop_moving(self, now):
        if not self.on:
            return
        if self.rule == "parar":
            self.interrupt(now)
        elif self.measure_from is None:
            self.stats.discarded += 1
            self.discarded_run = True
        else:
            self.stats.kept_on += 1
            self.measure_from = None
            self.discarded_run = True

    def on_anim(self, now, values):
        name = values["event"]
        accepted = values["accepted"] == "1"
        lower = name.lower()
        if lower in START_EVENTS or "sprint" in lower:
            self.stats.anims[name, accepted] += 1
        if lower in START_EVENTS and accepted:
            if not self.stats.starts:
                self.stats.starts.append(0)
            self.stats.starts[-1] += 1
        if self.rule == "cancelar" and lower.startswith("jump"):
            self.interrupt(now)

    def on_perk(self, now, values):
        self.stats.perks[values["perk"], values["idle"]][values["result"]] += 1

    def on_hit(self, now, values):
        self.stats.hits += 1
        self.stats.crits += values["crit"] == "1"
        self.stats.sneak_attacks += values["sneakAttack"] == "1"

    HANDLERS = {
        "state": on_state,
        "stamina": on_stamina,
        "input": on_input,
        "anim": on_anim,
        "perk": on_perk,
        "hit": on_hit,
    }


def analyze(logs):
    """Returns {(scenario, mode): Stats} for a list of logs, each a sequence of lines."""
    result = defaultdict(Stats)
    for lines in logs:
        segment = None
        for line in lines:
            match = LINE.match(line)
            if not match:
                continue
            stamp, mode, text = match.groups()
            now = datetime.strptime(stamp, "%Y-%m-%d %H:%M:%S.%f").timestamp() * 1000.0
            values = dict(FIELD.findall(text))
            if mode is None:
                if text.startswith("mode="):
                    if segment:
                        segment.finish()
                    key = values["scenario"], values["mode"]
                    segment = Segment(result[key], *key)
                continue
            if segment is None:
                segment = Segment(result[NO_SCENARIO, mode], NO_SCENARIO, mode)
            handler = Segment.HANDLERS.get(text.split(" ", 1)[0])
            if handler:
                handler(segment, now, values)
        if segment:
            segment.finish()
    return dict(result)


# --- Report ---


def average(values):
    return sum(values) / len(values) if values else None


def number(value, digits=0):
    return "-" if value is None else f"{value:.{digits}f}"


def difference(ssc, ref, digits=0, percent=False):
    if ssc is None or ref is None:
        return "-"
    text = f"{ssc - ref:+.{digits}f}"
    if percent and ref:
        text += f" ({(ssc - ref) / ref * 100:+.1f}%)"
    return text


def rows(ssc, ref):
    """Yields (name, ssc, ref, difference) for one scenario."""

    def count(name, get):
        return name, str(get(ssc)), str(get(ref)), difference(get(ssc), get(ref))

    yield count("Corridas", lambda s: s.runs)
    for signal in SIGNALS:

        def cell(stats, signal=signal):
            if signal in stats.unreadable:
                return "n/a"
            return f"{stats.runs_with[signal]} de {stats.runs}, desligou {stats.turned_off[signal]}x"

        yield f"  {signal}: corridas em que ligou", cell(ssc), cell(ref), ""
    yield count("Quedas com o botão segurado", lambda s: s.drops)
    yield count("  retomadas", lambda s: s.resumes)

    for who, name in (("player", "jogador"), ("mount", "montaria")):
        a, b = ssc.drain[who].rate, ref.drain[who].rate
        if a is not None or b is not None:
            yield f"Vigor por segundo, {name}", number(a, 2), number(b, 2), difference(a, b, 2, percent=True)
        a, b = ssc.recovery[who], ref.recovery[who]
        if a or b:
            yield (
                f"Atraso da regeneração, {name} (ms)",
                f"{number(average(a))} (n={len(a)})",
                f"{number(average(b))} (n={len(b)})",
                difference(average(a), average(b)),
            )

    for signal in (*SIGNALS, "last"):
        a, b = ssc.end_delay[signal], ref.end_delay[signal]
        if a or b:
            name = "último sinal" if signal == "last" else signal
            for label, reduce in (("média", average), ("máximo", lambda v: max(v, default=None))):
                yield (
                    f"Fim, {name}, {label} (ms)",
                    f"{number(reduce(a))} (n={len(a)})",
                    f"{number(reduce(b))} (n={len(b)})",
                    difference(reduce(a), reduce(b)),
                )
    yield count("Tentativas descartadas", lambda s: s.discarded)
    yield count("Interrompida, mas ligada até parar de andar", lambda s: s.kept_on)
    yield count("Sinal que não desligou", lambda s: s.stuck)

    yield count("Gestos de sprint", lambda s: len(s.starts))
    yield count("  inícios aceitos", lambda s: sum(s.starts))
    yield count("  máximo de inícios por gesto", lambda s: max(s.starts, default=0))
    for event, accepted in sorted(set(ssc.anims) | set(ref.anims)):
        label = "aceito" if accepted else "recusado"
        yield count(f"  {event} ({label})", lambda s, key=(event, accepted): s.anims[key])

    if ssc.mount_on or ref.mount_on:
        for signal in ("bit", "graph"):
            yield count(f"Montaria, {signal} ligou", lambda s, signal=signal: s.mount_on[signal])
            yield count(f"Montaria, {signal} desligou", lambda s, signal=signal: s.mount_off[signal])

    yield count("Toques de sneak aceitos", lambda s: s.sneak_presses)
    yield count("  sneak ligou", lambda s: s.sneak_on)
    yield count("  sneak desligou", lambda s: s.sneak_off)
    yield count("Golpes", lambda s: s.hits)
    yield count("  críticos", lambda s: s.crits)
    yield count("  furtivos", lambda s: s.sneak_attacks)

    for perk, idle in sorted(set(ssc.perks) | set(ref.perks)):

        def passed(stats, key=(perk, idle)):
            results = stats.perks.get(key, Counter())
            return f"{results['1']} de {sum(results.values())}"

        yield f"Condições, perk {perk} idle {idle}", passed(ssc), passed(ref), ""


def print_scenario(scenario, ssc, ref):
    print(f"\n== {scenario} ==")
    table = [("", "ssc", "ref", "diferença"), *rows(ssc or Stats(), ref or Stats())]
    widths = [max(len(row[i]) for row in table) for i in range(4)]
    for row in table:
        print("  ".join(cell.ljust(width) for cell, width in zip(row, widths)).rstrip())
    if ssc and ssc.real:
        print("Eventos da tecla real ou de outro mod, em ssc:")
        for (event, device, code, accepted), total in sorted(ssc.real.items()):
            print(f"  {event} dev={device} id={code} {'ACEITO' if accepted else 'recusado'}: {total}")


def main(paths):
    if not paths:
        print(__doc__)
        return 2

    logs = []
    for path in paths:
        with open(path, encoding="utf-8", errors="replace") as file:
            logs.append(file.read().splitlines())
    result = analyze(logs)

    # In the order they were played.
    scenarios = list(dict.fromkeys(scenario for scenario, _ in result))
    paired = 0
    for scenario in scenarios:
        if scenario == NO_SCENARIO:
            continue
        ssc, ref = result.get((scenario, "ssc")), result.get((scenario, "ref"))
        print_scenario(scenario, ssc, ref)
        if ssc and ref:
            paired += 1
        else:
            print(f"AVISO: {scenario} só tem o modo {'ssc' if ssc else 'ref'}.")

    if NO_SCENARIO in scenarios:
        print("\nAVISO: há medições com scenario=none. Elas ficaram fora da comparação.")
    if not paired:
        print("\nNenhum cenário tem os dois modos: não há o que comparar.")
        return 1
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main(sys.argv[1:]))
