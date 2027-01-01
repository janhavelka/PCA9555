"""Tests the plan of a library on this PC, against its console as a program with a model of the chip.

A good program must give PASS. A program with a fault must not, and the cause or case that the library names must find it. A run
that is stopped in the middle must put everything back, and the next one on the same board must give PASS.
A library calls main() with a list of runs, README.md shows how. Nothing here runs on a board.
"""
import json
import os
import runpy
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import NamedTuple

from . import cli, ports
from .files import read_json
from .plan import Plan

AT_ONCE = min(4, int(os.environ.get("TESTKIT_PROCESSES", 4)))       # compilers. A run mostly waits, so there are twice as many
COMPILERS = threading.Semaphore(AT_ONCE)
SETTINGS = "<settings>"     # as argument of the program: a file. It writes there one line with all that a run can change, at the start and after each change


class Run(NamedTuple):
    name: str
    file: str = ""              # a file of the library in which new stands in place of old
    old: str = ""
    new: str = ""
    found_by: str = ""          # the cause or the case that must find the fault. "": the run must be good
    is_short: bool = False      # the fault ends by itself: no other case is bad, and the settings are back
    stop: tuple = ()            # (event, command): what happens after the answer to this command, see stopped()
    bench: dict = {}            # what differs from the bench file
    options: tuple | None = None    # of the runner, instead of those of main()
    arguments: tuple = ()       # of the program
    program: str = ""           # a finished program, if the library does not give its sources


# -------------------------------------------------------------------- programs
def compiler(folder, *arguments):
    with COMPILERS:
        done = subprocess.run([os.environ.get("CXX", "g++"), *map(str, arguments)], cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if done.returncode:
        raise RuntimeError(f"does not compile\n{done.stdout[-3000:]}")


def compile_source(tree, source, folder, flags):
    """(object file, the files of the library that it is made of)"""
    made = folder / source.replace("/", "_")
    compiler(tree, *flags, "-MMD", "-MT", "all", "-MF", f"{made}.d", "-c", source, "-o", f"{made}.o")
    names = Path(f"{made}.d").read_text(encoding="utf-8").replace("\\\n", " ").split()[1:]
    return f"{made}.o", {Path(os.path.normpath(name)).as_posix() for name in names if not os.path.isabs(name)}


def link(objects, folder, flags):
    compiler(folder, *flags, *(made for made, _ in objects.values()), "-static" if os.name == "nt" else "-pthread", "-o", folder / "console.exe")
    return folder / "console.exe"


def build(run, root, folder, objects, flags):
    """The program with the change of this run. Only the sources that read the changed file are compiled again, in a copy of what they read."""
    text = (root / run.file).read_text(encoding="utf-8")
    changed = {source: files for source, (_, files) in objects.items() if run.file in files}
    if text.count(run.old) != 1 or not changed:
        raise RuntimeError(f"the old text stands {text.count(run.old)} times in {run.file}, and {len(changed)} sources read this file")
    for file in set().union(*changed.values()):
        (folder / "copy" / file).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(root / file, folder / "copy" / file)
    (folder / "copy" / run.file).write_text(text.replace(run.old, run.new), encoding="utf-8", newline="\n")
    return link({**objects, **{source: compile_source(folder / "copy", source, folder, [*flags, "-w"]) for source in changed}}, folder, flags)


# -------------------------------------------------------------------- runs
def results(out):
    """[(folder, result.json)] of the runs, the oldest first"""
    return [(path.parent, read_json(path)) for path in sorted(out.glob("*/result.json"), key=lambda path: path.stat().st_mtime_ns)]


def lines_of(settings):
    return Path(settings).read_text(encoding="utf-8").splitlines() if Path(settings).exists() else []


def is_back(lines):
    return lines[:1] == lines[-1:]


def start(run, script, bench, commit, options, program, folder):
    """(what ended, its result, the lines of SETTINGS). Each run has its own home folder, because the claim of the board lies there."""
    (folder / "home").mkdir()
    (folder / "bench.json").write_text(json.dumps({**read_json(bench), **run.bench}), encoding="utf-8")
    settings = folder / "settings.txt"
    command = [script, "--bench", folder / "bench.json", "--framework", "arduino", "--expect-commit", commit, "--out", folder / "out", *(options if run.options is None else run.options),
               "--program", program, *(settings if x == SETTINGS else x for x in run.arguments)]
    if run.stop:
        command = ["-m", __name__, *run.stop, settings, folder / "out", *command]
    done = subprocess.run([sys.executable, "-B", *map(str, command)], cwd=Path(__file__).parents[1], env={**os.environ, "HOME": str(folder / "home"), "USERPROFILE": str(folder / "home")},
                          stdin=subprocess.DEVNULL, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return done, results(folder / "out")[-1][1] if (folder / "out").exists() else {}, lines_of(settings)


def bad_cases(result):
    return [case["id"] for case in result.get("cases", []) if case["result"] not in ("PASS", "NOT_RUN")]


def wrong(run, code, result, lines, errors):
    """[what is not as it must be]"""
    why = [f"stderr: {errors[-3000:]}"] if errors else []       # the program says there what the runner cannot see, a sanitizer too
    if run.stop:
        return why + ["it must put everything back"] * (code != 0)
    why += [f"exit code {code}, but the result says {result.get('exit_code')}"] * (code != result.get("exit_code"))
    if run.found_by:
        why += [f"{run.found_by} did not find it"] * (run.found_by not in [*result.get("causes", []), *bad_cases(result)])
        return why + ["another case is bad too, or the settings are not back"] * (run.is_short and not (bad_cases(result) == [run.found_by] and is_back(lines)))
    why += ["no PASS"] * (result.get("verdict") != "PASS")
    return why + [f"the settings were\n{lines[:1]}\nand are now\n{lines[-1:]}"] * (SETTINGS in run.arguments and not (is_back(lines) and len(set(lines)) > 1))


# -------------------------------------------------------------------- a run that is stopped
def stopped(event, command, settings, out, script, *options):
    """In an own process: the first case with this command, and after its answer the event. ctrl_c: somebody types it. port_lost: the port is gone, the
    board goes on. restore-from, release: the runner is killed, and the next run gets this option. Then the same case again. Returns what is wrong."""
    boards, prepare, cause = [], cli.prepare, dict(ctrl_c="interrupted", port_lost="port_lost").get(event)

    class Board(ports.ProgramPort):
        """The program goes on when its port is closed."""
        board, is_sent, is_over = None, False, False

        def open(self):
            if not self.board and super().open():
                self.board = self.link
            self.link, self.lost = self.board, False
            return bool(self.board)

        def close(self):
            self.link = None

        def write(self, line):
            self.is_sent = f" {command} *" in line
            super().write(line)

        def _next(self):
            text = super()._next()
            if self.is_sent and " type=done " in text and not self.is_over:
                self.is_over = True
                if event == "ctrl_c":
                    self.interrupts.count += 1
                elif event == "port_lost":
                    self.link, self.lost = None, True
                else:
                    raise SystemExit("killed")      # nothing in the runner catches this
            return text

    def same_board(*how):
        boards[:] = boards or [Board(*how)]
        _, boards[0].person, boards[0].interrupts, boards[0].note = how
        return boards[0]

    def one_case(table, bench, *more, **length):
        cases = [case for case in table["cases"] if command in [sent for sent, *_ in Plan(table, bench).every(case)]]
        return prepare({**table, "cases": cases[:1]}, bench, *more, **length)

    def run(*more):
        sys.argv = [script, *more, *options]
        try:
            runpy.run_path(script, run_name="__main__")
        except SystemExit as end:
            return end.code

    cli.ProgramPort, cli.prepare = same_board, one_case
    first, found = run(), results(Path(out))
    if not found:
        return [f"no run, is there a case with {command}?"]
    folder, result = found[-1]
    came = cause in result["causes"] if cause else first == "killed"
    why = [] if came else [f"the event did not come, was {command} sent?"]
    why += ["the settings are not back after the stopped run"] * bool(cause and not is_back(lines_of(settings)))
    why += ["the next run is not PASS"] * (run(*([] if cause else [f"--{event}", str(folder) if event == "restore-from" else folder.name])) != 0)
    why += ["the settings are not back after the next run"] * (not is_back(lines_of(settings)))
    boards[0].board.close()
    return why


# -------------------------------------------------------------------- entry point
def main(root, script, bench, runs, commit, options=("--full",), sources=(), flags=(), never_sent=(), args=()):
    """script, bench, sources and the files of runs are relative to root, flags are for the compiler there. commit: what the program says in version.
    never_sent: commands that no good run sends, as not_tested names them. args: parts of names, only these runs, or --program FILE, only build it.
    Returns the exit code."""
    cli.plain_output()
    begin, root, runs = time.monotonic(), Path(root).resolve(), [run for run in runs if not args or any(part in run.name for part in args)]
    with tempfile.TemporaryDirectory(prefix="plan-", ignore_cleanup_errors=True) as name, ThreadPoolExecutor(2 * AT_ONCE) as pool:
        work = Path(name)
        objects = dict(zip(sources, pool.map(lambda source: compile_source(root, source, work, flags), sources)))
        good = link(objects, work, flags) if objects else None
        if args[:1] == ["--program"]:
            shutil.copy(good, args[1])
            return 0

        def one(number):
            run, folder, since = runs[number], work / str(number), time.monotonic()
            folder.mkdir()
            try:
                made = build(run, root, folder, objects, flags) if run.file else Path(run.program).resolve() if run.program else good
                done, result, lines = start(run, root / script, root / bench, commit, options, made, folder)
                why, output = wrong(run, done.returncode, result, lines, done.stderr), done.stdout[-5000:]
            except Exception as problem:
                result, lines, why, output = {}, [], [f"{type(problem).__name__}: {problem}"], ""
            return run, result, lines, why, output, time.monotonic() - since

        bad, left = 0, []
        for run, result, lines, why, output, seconds in pool.map(one, range(len(runs))):
            bad += bool(why)
            found = " ".join([str(result.get("verdict")), *result.get("causes", [])]) + " in " * bool(bad_cases(result)) + ", ".join(bad_cases(result))
            found = ("all put back, next run PASS" if lines else "next run PASS, settings not compared") if run.stop and not why else found
            print("\n".join([f"{'BAD ' if why else 'good'} {seconds:5.1f} s  {run.name}: {found}", *([output, *why] if why else [])]), flush=True)
            if not (run.found_by or run.stop or why):
                left.append({x["name"] for x in result["not_tested"] if x["reason"] == "not sent" or x["name"].startswith("case ")})
    if left and not args and set.intersection(*left) != set(never_sent):
        bad += 1
        print(f"BAD  not sent in any good run: {sorted(set.intersection(*left))}, wanted {sorted(never_sent)}")
    print(f"{len(runs)} runs in {time.monotonic() - begin:.0f} s, {bad} bad")
    return int(bad > 0 or not runs)


if __name__ == "__main__":
    problems = stopped(*sys.argv[1:])
    print("\n".join(problems))
    sys.exit(bool(problems))
