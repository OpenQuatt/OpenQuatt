"""Run all OpenQuatt tests in parallel, with a test tree in JetBrains IDEs.

The IDE turns the unittest results into its test tree. Linux and macOS run the
tests directly in this checkout; Windows runs them in WSL, in a Linux copy of
the checkout (see ``WSL_SCRIPT``). Selected cases run in parallel and report in
unittest order. ``OQ_TEST_WORKERS`` sets the parallelism (1 is sequential).
"""

import os
import re
import shutil
import subprocess
import sys
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from scripts.run_tests import test_files

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == "nt"
WORKERS = int(os.environ.get("OQ_TEST_WORKERS") or min(18, os.cpu_count() or 1))
DISTRO = os.environ.get("OQ_WSL_DISTRO")  # unset: the default WSL distribution
PYTHON_CHECK = "from scripts.run_tests import check_python_environment as check; check()"

# Runs inside WSL. `prepare` syncs this checkout to the Linux filesystem and
# builds the web assets; `run <command>` executes one test command in that copy.
# It is passed on stdin, so commands that read stdin get /dev/null.
WSL_SCRIPT = r"""
set -euo pipefail

root="$(pwd -P)"
checkout_hash="$(printf '%s' "$root" | sha256sum)"
dest="$HOME/.cache/openquatt-wsl/${checkout_hash%% *}"
toolchain="$HOME/.local/openquatt"
export PATH="$toolchain/node/bin:$toolchain/venv/bin:$root/.venv/bin:$PATH"

# Prefer clang: GCC 13 (Ubuntu 24.04) rejects braced initializers in some host tests.
if command -v clang++ >/dev/null; then export CXX="${CXX:-clang++}"; fi

if [ "$1" = run ]; then
  shift
  cd "$dest"
  exec "$@" </dev/null
fi

# Keep Linux dependencies in the cache and omit checkout metadata and local data.
mkdir -p "$dest"
rsync -a --delete \
  --exclude=node_modules --exclude='.venv*' --exclude=.esphome --exclude=.pio \
  --exclude=.cache --exclude=.tmp --exclude=/tmp --exclude=/output \
  --exclude=__pycache__ --exclude=.idea --exclude=/.git --exclude=/.run \
  --exclude=/secrets.yaml --exclude=/references --exclude=/docs/_local_reference \
  "$root/" "$dest/"
cd "$dest"

if ! cmp -s package-lock.json node_modules/.openquatt-lock; then
  npm ci --ignore-scripts </dev/null
  cp package-lock.json node_modules/.openquatt-lock
fi

exec npm run build:web </dev/null
"""

selected = []  # unittest creates an instance for each selected case.
running = {}
pool = None


def run(command, script=None):
    started = time.monotonic()
    env = None
    if command[0] == "python" and not WINDOWS:
        command = (sys.executable, *command[1:])
    if not WINDOWS:
        # Tools installed next to the interpreter (esphome) must be found.
        env = dict(os.environ, PATH=os.path.dirname(sys.executable) + os.pathsep + os.environ.get("PATH", ""))
        # Same compiler preference as WSL_SCRIPT.
        if shutil.which("clang++"):
            env.setdefault("CXX", "clang++")
    try:
        result = subprocess.run(
            command,
            cwd=ROOT,
            env=env,
            # Bytes keep the script's line endings as LF on Windows.
            input=(script or "").encode("utf-8"),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        result.stdout = result.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
    except OSError as error:
        result = subprocess.CompletedProcess(command, 127, "{}: {}".format(command[0], error))
    result.seconds = time.monotonic() - started
    return result


def wsl(*command):
    distro = ["-d", DISTRO] if DISTRO else []
    return run(("wsl.exe", *distro, "--cd", str(ROOT), "--", "bash", "-s", "--", *command), WSL_SCRIPT)


def run_test(command):
    return wsl("run", *command) if WINDOWS else run(command)


def require(result, step):
    print(result.stdout, flush=True)
    if result.returncode:
        raise RuntimeError("{} is mislukt; zie de uitvoer hierboven.".format(step))


def prepare():
    # Sync (Windows) and build the web assets once; tests only read them.
    if WINDOWS:
        require(wsl("prepare"), "Voorbereiden in WSL")
    else:
        if not (ROOT / "node_modules").is_dir():
            raise RuntimeError("node_modules ontbreekt; voer eerst 'npm ci' uit.")
        require(run(("npm", "run", "build:web")), "Bouwen van de webinterface")
    if any(isinstance(test, Python) for test in selected):
        require(run_test(("python", "-c", PYTHON_CHECK)), "Controle van de Python-omgeving")


def setUpModule():
    global pool
    prepare()
    pool = ThreadPoolExecutor(max_workers=WORKERS)
    for test in selected:
        running[test.id()] = pool.submit(run_test, test.command())


def tearDownModule():
    for future in running.values():
        future.cancel()
    pool.shutdown()
    running.clear()


class Base(unittest.TestCase):
    commands = {}

    def __init__(self, methodName="runTest"):
        super().__init__(methodName)
        if methodName in self.commands:
            selected.append(self)

    def command(self):
        return self.commands[self._testMethodName]

    def run_command(self):
        future = running.pop(self.id(), None)
        result = future.result() if future else run_test(self.command())
        print(result.stdout)
        print("Duur: {:.1f} s".format(result.seconds), flush=True)
        # Match the canonical runner's failure policy for skipped Python tests.
        if result.returncode or re.search(r"^OK \(.*skipped=", result.stdout, re.MULTILINE):
            self.fail("exitcode {}\n{}".format(result.returncode, result.stdout[-6000:]))


def add_test(cls, name, command):
    cls.commands[name] = command
    setattr(cls, name, lambda self: self.run_command())


def add_tests(cls, suite, directory, command):
    base = ROOT / directory
    for path in test_files(suite):
        relative = path.relative_to(ROOT).as_posix()
        short = path.relative_to(base).as_posix()
        add_test(cls, "test_" + re.sub(r"\W", "_", short.split(".")[0]), command(relative, short))


class Host(Base):
    commands = {}


class Python(Base):
    commands = {}


class Hil(Base):
    commands = {}


class Web(Base):
    commands = {}


add_tests(Host, "host", "tests/host",
          lambda full, short: ("python", "scripts/run_tests.py", "host", "--pattern", short))
add_tests(Python, "python", "tests/python",
          lambda full, short: ("python", "-m", "unittest", "-v", full[:-3].replace("/", ".")))
add_tests(Hil, "hil", "tests/hil", lambda full, short: ("node", "--test", full))
add_tests(Web, "web", "openquatt/web/tests", lambda full, short: ("node", "--test", full))
add_test(Web, "test_kwaliteitscontrole", ("node", "openquatt/web/check-web-quality.mjs"))
