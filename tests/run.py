"""Run in-game tests from a shell.

  python tests/run.py <scenario-or-script> [key=value ...] [cfg.<field>=<value> ...] [<next> [k=v ...] ...]
  python tests/run.py set <field> <value>     change one setting now (run or not)
  python tests/run.py get [field]             print one setting (or all)
  python tests/run.py list                    scenarios, scripts and settings (no game needed)
  python tests/run.py --status                CS2, the loaded SDK and the game state (no injection)

Examples:
  python tests/run.py smoke rage_quick scripts/cond.txt          three runs, one summary
  python tests/run.py rage_quick cfg.rage_multipoint=1 hc=30     settings / params for that run
  python tests/run.py cfg.rage_rcs=0 rage_quick scripts/rage_quick.txt   (before the first name: every run)
  python tests/run.py scripts/hc_sweep.txt shots=20              a script: no rebuild, no reinject

A name is a C++ scenario (tests/Scenarios.hpp) or a script: anything ending in .txt (or a
path). Scripts are copied to %APPDATA%/MollySDK/tests/scripts (tests/scripts/*.txt is copied
there before every run too) and read by the DLL when the run starts. key=value after a name
belongs to that run; before the first name, to every run (a run's own key wins over a
global one with the same key). cfg.<field>=<value> sets any
setting on top of the scenario's start config, pin.<field>=<value> holds it every tick.

  1. CS2 must be running with -insecure (never launched or injected otherwise).
  2. Makes sure the current build is injected: the DLL is (re)injected only when it changed
     since the copy that is loaded (sha256 of build/bin/cs2_internal.dll, recorded at
     injection in %TEMP%/MollySDK/injected.txt; without a record: the DLL newer than
     loaded.txt). The old copy is ejected through run.txt ("abort", then "eject"; done when
     the DLL writes tests/unloaded.txt as its very last step), the new one injected
     with build/bin/sdk_inject.exe from a copy in %TEMP%/MollySDK (the build output is
     never locked by the game). A copy of the SDK that doesn't answer (no loaded.txt) stops
     it: eject that one with INSERT in game.
  3. Per run: prints the game state (tests/state.txt: MainMenu / Loading / InMap / NoTicks
     and the map), writes "<name> key=value ..." to %APPDATA%/MollySDK/tests/run.txt, prints
     the run's [test] lines from log.txt until "DONE <name> pass=N fail=M env=K result=<file>"
     (env: cases given up for environment reasons - a wall, a fall, stuck, no open arena -
     after their retries: shown as ENV, neither a pass nor a project failure).
     Not in a map: the DLL loads one first (map=<name> in the run, else the script's "map"
     line, else de_nuke; up to 120 s, "[test] waiting for map ..." lines) and then runs; a
     map that does not come ends the run with "DONE <name> pass=0 fail=1 result=abort".
  The SDK stays injected afterwards (--eject unloads it at the end).

Exit code: 0 all checks of all runs passed, 1 a check failed, 2 CS2 not running / not
-insecure / bad usage, 3 can't inject / another copy loaded / nothing loaded (set/get),
4 timeout, 5 no check failed but a case (or a run) ended as ENV (environment problem).

Options: --timeout=S (per run, default 240), --no-inject (use whatever is loaded),
--reinject (always eject + inject), --eject (eject at the end; alone: only eject),
--keep (stay injected: the default), --abort (stop the running test), --status,
--equiv[=N] (each script twice, timescale=1 then timescale=N, default 2: see below).

Speed: timescale=N (1..4) runs a script at host_timescale N (game seconds go N times faster; the
script's wait / hold / fire timeouts are game seconds). Only for counting scripts: movement / timing
scripts start with "speed 1" (timescale=N is not used there) and a movement verb at N > 1 fails the
parse. --equiv=N checks that a script counts the same at N: both runs' checks (a check that passes at
1x must pass at N), each case's hit rate (Fisher's exact test, p >= 0.01), the metric values side by
side, and the speedup (wall time 1x / N). Exit code 1 when a script is not equivalent.
"""
import glob, hashlib, os, re, sys, time, shutil, subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(os.environ.get("APPDATA", ""), "MollySDK")
TESTS = os.path.join(APP, "tests")
SCRIPTS = os.path.join(TESTS, "scripts")
LOG = os.path.join(APP, "log.txt")
LOADED = os.path.join(TESTS, "loaded.txt")
RUNTXT = os.path.join(TESTS, "run.txt")
UNLOADED = os.path.join(TESTS, "unloaded.txt")
STATE = os.path.join(TESTS, "state.txt")
DLL = os.path.join(ROOT, "build", "bin", "cs2_internal.dll")
INJ = os.path.join(ROOT, "build", "bin", "sdk_inject.exe")
LOCAL_SCRIPTS = os.path.join(ROOT, "tests", "scripts")
TMP = os.path.join(os.environ.get("TEMP", "."), "MollySDK")
RECORD = os.path.join(TMP, "injected.txt")


def cs2():
    """(pid, command line) of cs2.exe or (None, None)."""
    ps = ("$p = Get-CimInstance Win32_Process -Filter \"name='cs2.exe'\" | Select-Object -First 1; "
          "if ($p) { \"$($p.ProcessId)|$($p.CommandLine)\" }")
    out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True).stdout.strip()
    if not out:
        return None, None
    pid, _, cmd = out.partition("|")
    return int(pid), cmd


def read_kv(path):
    try:
        with open(path) as f:
            return dict(l.strip().split("=", 1) for l in f if "=" in l)
    except OSError:
        return None


def loaded(pid):
    """loaded.txt of our running copy (dict) or None."""
    d = read_kv(LOADED)
    try:
        return d if d and int(d.get("pid", 0)) == pid else None
    except ValueError:
        return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def dll_changed(pid, have):
    """Is build/bin/cs2_internal.dll different from the loaded copy?"""
    rec = read_kv(RECORD)
    if rec and rec.get("pid") == str(pid) and rec.get("build") == have.get("build"):
        return rec.get("sha") != sha256(DLL)
    return os.path.getmtime(DLL) > os.path.getmtime(LOADED)


def request(line):
    os.makedirs(TESTS, exist_ok=True)
    with open(RUNTXT, "w") as f:
        f.write(line + "\n")


def wait(cond, timeout, step=0.25):
    end = time.time() + timeout
    while time.time() < end:
        if cond():
            return True
        time.sleep(step)
    return False


def log_alive():
    """Is some copy writing log.txt right now (status lines come every second)?"""
    try:
        return time.time() - os.path.getmtime(LOG) < 3
    except OSError:
        return False


def log_size():
    return os.path.getsize(LOG) if os.path.exists(LOG) else 0


class LogReader:
    """New complete lines of log.txt from a byte offset on.

    Binary reads with a byte offset (a text-mode tell() is an opaque cookie, and can be huge
    after a pending CR), only whole lines (the partial last line waits for its newline, so a
    DONE line is never split across two reads), each line decoded on its own. A log that got
    shorter than the offset was restarted (re-injected): read again from 0."""

    def __init__(self, pos=None):
        self.pos = log_size() if pos is None else pos
        self.tail = b""

    def lines(self):
        try:
            size = os.path.getsize(LOG)
            if size < self.pos:
                self.pos, self.tail = 0, b""
            with open(LOG, "rb") as f:
                f.seek(self.pos)
                chunk = f.read()
        except OSError:
            return []
        self.pos += len(chunk)
        data = self.tail + chunk
        cut = data.rfind(b"\n")
        if cut < 0:
            self.tail = data
            return []
        self.tail = data[cut + 1:]
        return [l.rstrip(b"\r").decode("utf-8", "replace") for l in data[:cut].split(b"\n")]


def eject():
    """Stop a running test (its cleanup runs), unload the SDK and wait until it is really gone
    (unloaded.txt, written by the DLL after it released its instance mutex, as its last step)."""
    have = read_kv(LOADED) or {}
    try:
        os.remove(UNLOADED)
    except OSError:
        pass
    if have:
        request("abort")
        # run.txt holds one line: "eject" must not overwrite "abort" before the DLL read it
        wait(lambda: not os.path.exists(RUNTXT), 5)
        time.sleep(0.5)
    request("eject")
    if have.get("unload") != "marker":
        # a build from before unloaded.txt: loaded.txt goes before the unload even starts
        if not wait(lambda: not os.path.exists(LOADED), 20):
            print("eject: the SDK did not unload within 20 s")
            return False
        time.sleep(3.0)
        return True
    if not wait(lambda: read_kv(UNLOADED) is not None, 40):
        print("eject: the SDK did not report unloaded (unloaded.txt) within 40 s")
        return False
    d = read_kv(UNLOADED) or {}
    if d.get("result") != "ok":
        print("eject: the SDK could not unload (something still runs its code): it stays loaded; restart CS2")
        return False
    time.sleep(0.5)  # FreeLibraryAndExitThread comes right after the marker
    return True


def inject(pid):
    if not os.path.exists(INJ):
        print("missing", INJ, "- build first (cmake --build build)")
        return False
    os.makedirs(TMP, exist_ok=True)
    dst = os.path.join(TMP, "cs2_internal_%s.dll" % time.strftime("%H%M%S"))
    shutil.copyfile(DLL, dst)
    r = subprocess.run([INJ, str(pid), dst], capture_output=True, text=True)
    print("inject:", r.stdout.strip() or r.stderr.strip())
    if r.returncode != 0:
        return False
    if not wait(lambda: loaded(pid) is not None, 30):
        print("injected, but the SDK did not report in (loaded.txt) within 30 s: see", LOG)
        return False
    have = loaded(pid)
    with open(RECORD, "w") as f:
        f.write("pid=%d\nbuild=%s\nsha=%s\n" % (pid, have.get("build", ""), sha256(dst)))
    return True


def ensure_injected(pid, opts):
    """True when a current build answers; prints why not otherwise."""
    have = loaded(pid)
    if "no-inject" in opts:
        if not have:
            print("--no-inject: no SDK with test support is loaded")
        return have is not None
    ejected = False
    if have and ("reinject" in opts or dll_changed(pid, have)):
        print("the DLL changed: ejecting the loaded build (%s)" % have.get("build", "?"))
        if not eject():
            return False
        have, ejected = None, True
    if have:
        print("using the loaded build (%s, unchanged)" % have.get("build", "?"))
        return True
    if not ejected and log_alive():
        print("another copy of the SDK is loaded (log.txt is live but no loaded.txt): eject it with INSERT in game first")
        return False
    return inject(pid)


# ---- names, scripts, list ----
def is_script(name):
    return name.lower().endswith(".txt") or "/" in name or "\\" in name


def sync_scripts():
    """tests/scripts/*.txt -> %APPDATA%/MollySDK/tests/scripts."""
    os.makedirs(SCRIPTS, exist_ok=True)
    for p in glob.glob(os.path.join(LOCAL_SCRIPTS, "*.txt")):
        shutil.copyfile(p, os.path.join(SCRIPTS, os.path.basename(p)))


def stage_script(name):
    """A script argument -> the name the DLL reads (its file name), or None if not found."""
    base = os.path.basename(name.replace("\\", "/"))
    if not base.lower().endswith(".txt"):
        base += ".txt"
    for p in (name, name + ".txt", os.path.join(ROOT, name), os.path.join(ROOT, "tests", name), os.path.join(LOCAL_SCRIPTS, base)):
        if os.path.isfile(p):
            os.makedirs(SCRIPTS, exist_ok=True)
            dst = os.path.join(SCRIPTS, base)
            if os.path.abspath(p) != os.path.abspath(dst):
                shutil.copyfile(p, dst)
            return base
    return base if os.path.isfile(os.path.join(SCRIPTS, base)) else None


def scenario_names():
    try:
        src = open(os.path.join(ROOT, "tests", "Scenarios.hpp"), encoding="utf-8").read()
        m = re.search(r'ScenarioList\(\)\s*\{\s*return\s*"([^"]*)"', src)
        return [s.strip() for s in m.group(1).split(",")] if m else []
    except OSError:
        return []


def cfg_fields():
    """[(name, type, default)] from config/ConfigIO.hpp CFG_FIELDS and Config.hpp."""
    try:
        io = open(os.path.join(ROOT, "config", "ConfigIO.hpp"), encoding="utf-8").read()
        cfg = open(os.path.join(ROOT, "Config.hpp"), encoding="utf-8").read()
    except OSError:
        return []
    m = re.search(r"#define CFG_FIELDS\(X\)(.*?)\n\s*\n", io, re.S)
    names = re.findall(r"X\((\w+)\)", m.group(1)) if m else []
    out = []
    for n in names:
        d = re.search(r"^\s*(bool|int|float|char)\s+%s\s*(\[\d+\])?\s*=\s*([^;]*);" % n, cfg, re.M)
        if d:
            t = {"bool": "bool", "int": "int", "float": "float", "char": "text"}[d.group(1)]
            if d.group(1) == "float" and d.group(2):
                t = "colour r,g,b,a"
            out.append((n, t, d.group(3).strip()))
        else:
            out.append((n, "?", ""))
    return out


def script_desc(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for l in f:
                l = l.strip()
                if l.startswith("#"):
                    return l.lstrip("#").strip()
                if l:
                    break
    except OSError:
        pass
    return ""


def cmd_list():
    print("C++ scenarios:", ", ".join(scenario_names()))
    print("\nscripts (python tests/run.py scripts/<name>.txt):")
    seen = set()
    for d in (LOCAL_SCRIPTS, SCRIPTS):
        for p in sorted(glob.glob(os.path.join(d, "*.txt"))):
            b = os.path.basename(p)
            if b in seen:
                continue
            seen.add(b)
            print("  %-22s %s%s" % (b, script_desc(p), "" if d == LOCAL_SCRIPTS else "  (only in %APPDATA%)"))
    print("\nsettings (cfg.<field>=<value> in a run, run.py set <field> <value>):")
    for n, t, d in cfg_fields():
        print("  %-22s %-16s default %s" % (n, t, d))
    return 0


def cmd_cfg(pid, line):
    if not loaded(pid):
        print("no SDK with test support is loaded (run a test first, it injects)")
        return 3
    log = LogReader()
    request(line)
    end = time.time() + 6
    got = False
    while time.time() < end:
        time.sleep(0.25)
        for l in log.lines():
            m = re.search(r"CFG (.*)$", l)
            if not m:
                continue
            if m.group(1).strip() == "END":
                return 1 if got == "error" else 0
            print(m.group(1))
            got = "error" if m.group(1).startswith("error") else True
    print("no answer from the SDK within 6 s (is the game rendering?)")
    return 4


# ---- game state ----
def game_state(pid):
    """One line from tests/state.txt (written by the DLL when it changes), or None."""
    d = read_kv(STATE)
    if not d or d.get("pid") != str(pid) or not loaded(pid):
        return None
    s = "state=%s map=%s" % (d.get("state", "?"), d.get("map", ""))
    if d.get("state") == "Loading":
        s += " signon=%s" % d.get("signon", "?")
    if d.get("engine") == "0":
        s += " (engine state unavailable: from ticks only)"
    if d.get("state") == "InMap" and d.get("menu_ui_open") == "1":
        s += " menu_ui_open=1"
    if d.get("waiting"):
        s += ' waiting="%s"' % d["waiting"]
    if d.get("running") == "1":
        s += " (a test is running)"
    return s


def cmd_status(pid, cmd):
    print("cs2: pid %d, %s" % (pid, "-insecure" if "-insecure" in (cmd or "") else "NOT -insecure"))
    have = loaded(pid)
    if not have:
        print("sdk: no SDK with test support loaded%s" % (" (but log.txt is live: another copy?)" if log_alive() else ""))
        return 3
    print("sdk: loaded (%s)%s" % (have.get("build", "?"),
          "; build/bin/cs2_internal.dll changed since" if os.path.exists(DLL) and dll_changed(pid, have) else ""))
    st = game_state(pid)
    print("game:", st or "no state.txt yet (the game has not rendered a frame since injection?)")
    return 0


# ---- runs ----
def run_one(line, name, timeout, pid=None, stab=None):
    """(passed, failed, env, result file, status) of one run. stab: a list that gets the run's
    movement stability lines ("[stab] <case>: ... STABLE|UNSTABLE", tests/Script.hpp StabLine)."""
    log = LogReader()
    st = game_state(pid) if pid else None
    request(line)
    print("\n=== requested:", line)
    if st:
        print("game:", st)
    done = re.compile(r"DONE %s pass=(\d+) fail=(\d+)(?: env=(\d+))? result=(.*)$" % re.escape(name))
    ignored = '"%s" ignored' % line
    end = time.time() + timeout
    while time.time() < end:
        time.sleep(0.5)
        for l in log.lines():
            if "[test]" in l:
                print(l)
                if stab is not None and "[stab]" in l:
                    stab.append(l[l.index("[stab]"):].strip())
            if ignored in l:
                return 0, 1, 0, "-", "ignored: another test is running (python tests/run.py --abort)"
            m = done.search(l)
            if m:
                return int(m.group(1)), int(m.group(2)), int(m.group(3) or 0), m.group(4).strip(), "done"
    return 0, 0, 0, "-", "timeout after %.0f s (still running? python tests/run.py --abort)" % timeout


# ---- speed equivalence (--equiv) ----
CHECK_RE = re.compile(r"^\[(PASS|FAIL)\] (.*)$")
METRIC_RE = re.compile(r"^(.*?): (\S+) = (\S+) \((.*)\) \[line (\d+)\]$")
BINOM_RE = re.compile(r"^(.*?): hits (\d+)/(\d+) .*\[line (\d+)\]$")


def parse_result(path):
    """A run's result file -> {checks: {key: (passed, value or None, text)}, cases: {name: (shots, hits)},
    secs, env lines}. The key of an expect line is "<case> <metric> line N" (its value compared across runs);
    other checks are keyed by their text with the numbers taken out."""
    out = {"checks": {}, "cases": {}, "secs": None, "env": []}
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = [l.rstrip("\r\n") for l in f]
    except OSError:
        return None
    table = False
    for l in lines:
        m = CHECK_RE.match(l)
        if m:
            ok, text = m.group(1) == "PASS", m.group(2)
            mm, mb = METRIC_RE.match(text), BINOM_RE.match(text)
            if mm:
                key, val = "%s %s line %s" % (mm.group(1), mm.group(2), mm.group(5)), mm.group(3)
            elif mb:
                key, val = "%s hits line %s" % (mb.group(1), mb.group(4)), mb.group(2)
            else:
                key, val = re.sub(r"-?\d+(\.\d+)?", "#", text), None
            try:
                val = float(val) if val is not None else None
            except ValueError:
                val = None
            out["checks"][key] = (ok, val, text)
            continue
        if l.startswith("[ENV]"):
            out["env"].append(l)
        if l.startswith("case ") and "press shots" in l:
            table = True
            continue
        if table:
            if l.startswith("("):
                table = False
                continue
            t = l.split()
            if len(t) >= 4 and t[1].isdigit() and t[2].isdigit() and t[3].isdigit():
                out["cases"][t[0]] = (int(t[2]), int(t[3]))
        m = re.search(r"(?:failed|not counted as failures\)) in ([\d.]+) s$", l)
        if m:
            out["secs"] = float(m.group(1))
    return out


def fisher_p(a, n1, b, n2):
    """Two-sided Fisher exact test: a hits of n1 vs b hits of n2."""
    from math import comb
    k, n = a + b, n1 + n2
    if n1 <= 0 or n2 <= 0 or k == 0 or k == n:
        return 1.0
    tot = comb(n, k)
    pmf = lambda x: comb(n1, x) * comb(n2, k - x) / tot
    p0 = pmf(a)
    return min(1.0, sum(pmf(x) for x in range(max(0, k - n2), min(k, n1) + 1) if pmf(x) <= p0 * (1 + 1e-9)))


def compare_equiv(name, n, base, fast, t1, tn):
    """Prints the comparison; True when the script counts the same at timescale n."""
    print("\n==== equivalence %s: 1x vs %gx ====" % (name, n))
    if base is None or fast is None:
        print("NOT JUDGED: a result file is missing")
        return False
    ok = True
    regress, base_fail, diff = [], [], []
    for key, (p1, v1, text1) in base["checks"].items():
        if key not in fast["checks"]:
            continue
        pn, vn, textn = fast["checks"][key]
        if p1 and not pn:
            regress.append(textn)
        elif not p1:
            base_fail.append(text1)
        if v1 is not None and vn is not None and abs(v1 - vn) > 1e-6:
            diff.append((key, v1, vn))
    only1 = [k for k in base["checks"] if k not in fast["checks"]]
    onlyn = [k for k in fast["checks"] if k not in base["checks"]]
    for t in regress:
        print("REGRESSION at %gx (passes at 1x): %s" % (n, t))
    ok = ok and not regress
    for t in base_fail:
        print("1x fails too (not judged): %s" % t)
    if only1 or onlyn:
        print("checks only at 1x: %d, only at %gx: %d (a run that stopped early?)" % (len(only1), n, len(onlyn)))
        ok = ok and not only1
    print("hit rate per case (Fisher exact, p < 0.01 = differs):")
    for c, (s1, h1) in base["cases"].items():
        if c not in fast["cases"]:
            continue
        sn, hn = fast["cases"][c]
        if not s1 and not sn:
            continue
        p = fisher_p(h1, s1, hn, sn)
        bad = p < 0.01
        ok = ok and not bad
        print("  %-15s 1x %3d/%-3d (%5.1f%%)  %gx %3d/%-3d (%5.1f%%)  p %.3f%s" % (c, h1, s1, 100.0 * h1 / s1 if s1 else 0.0, n, hn, sn,
              100.0 * hn / sn if sn else 0.0, p, "  DIFFERS" if bad else ""))
    if diff:
        print("metric values that differ (%d; key: 1x -> %gx):" % (len(diff), n))
        for key, v1, vn in diff[:40]:
            print("  %-48s %10.4g -> %-10.4g" % (key, v1, vn))
        if len(diff) > 40:
            print("  ... %d more" % (len(diff) - 40))
    a = base["secs"] or t1
    b = fast["secs"] or tn
    print("time: 1x %.1f s, %gx %.1f s: speedup %.2fx" % (a, n, b, a / b if b else 0.0))
    print("%s %s at %gx" % ("EQUIVALENT" if ok else "NOT EQUIVALENT", name, n))
    return ok


def parse_runs(args):
    """[[name, params...]], global params -> per run.

    A run's own key=value wins over a global one with the same key: the global one is left
    out of that run (the DLL also takes the last of equal keys, so the order agrees)."""
    glob_params, runs = [], []
    for a in args:
        if "=" in a and not is_script(a.split("=", 1)[0]):
            (runs[-1] if runs else glob_params).append(a)
        else:
            runs.append([a])
    for r in runs:
        own = {p.split("=", 1)[0] for p in r[1:]}
        r[1:1] = [g for g in glob_params if g.split("=", 1)[0] not in own]
    return runs, glob_params


def main():
    try:  # log lines may hold characters the console code page lacks: never crash printing them
        sys.stdout.reconfigure(errors="replace")
    except (AttributeError, ValueError):
        pass
    args =[a for a in sys.argv[1:] if not a.startswith("--")]
    opts = {}
    for a in sys.argv[1:]:
        if a.startswith("--"):
            k, _, v = a[2:].partition("=")
            opts[k] = v or "1"
    timeout = float(opts.get("timeout", 240))

    if args and args[0] == "list":
        return cmd_list()
    if not args and not ({"eject", "abort", "status"} & set(opts)):
        print(__doc__)
        return 2
    if args and args[0] in ("set", "get") and (args[0] == "get" and len(args) > 2 or args[0] == "set" and len(args) < 3):
        print("usage: run.py set <field> <value> | run.py get [field]")
        return 2

    pid, cmd = cs2()
    if not pid:
        print("CS2 is not running (start it yourself with -insecure; this script never launches it)")
        return 2
    if "-insecure" not in (cmd or ""):
        print("CS2 is running WITHOUT -insecure: refusing to inject. Command line:", cmd)
        return 2

    if "status" in opts:
        return cmd_status(pid, cmd)
    if args and args[0] in ("set", "get"):
        return cmd_cfg(pid, " ".join(args))
    if "abort" in opts:
        request("abort")
        return 0
    if not args:  # --eject alone
        return 0 if (not loaded(pid) or eject()) else 3

    runs, glob_params = parse_runs(args)
    if not runs:
        print("no scenario given (only parameters: %s)" % " ".join(glob_params))
        return 2
    sync_scripts()
    staged = []
    for r in runs:
        name = r[0]
        if is_script(name):
            base = stage_script(name)
            if not base:
                print("script not found:", name)
                return 2
            r[0] = base
        staged.append(r)

    if not ensure_injected(pid, opts):
        return 3

    if "equiv" in opts:
        try:
            n = float(opts["equiv"]) if opts["equiv"] != "1" else 2.0
        except ValueError:
            n = 0.0
        if not 1.0 < n <= 4.0:
            print("--equiv=N: N in (1, 4]")
            return 2
        code = 0
        for r in staged:
            if not r[0].lower().endswith(".txt"):
                print("--equiv: %s is not a script: skipped" % r[0])
                continue
            own = [p for p in r[1:] if not p.startswith("timescale=")]
            got = []
            for ts in ("1", "%g" % n):
                t0 = time.time()
                p, f, e, res, status = run_one(" ".join([r[0]] + own + ["timescale=" + ts]), r[0], timeout, pid)
                got.append((parse_result(res) if status == "done" and res != "-" else None, time.time() - t0, status))
                if status.startswith("timeout"):
                    print(status)
                    if ts != "1":
                        request("abort")  # its cleanup puts host_timescale 1 back
                    return 4
            if not compare_equiv(r[0], n, got[0][0], got[1][0], got[0][1], got[1][1]):
                code = 1
        if "eject" in opts:
            print("ejecting (--eject)")
            if not eject():
                return code or 3
        return code

    results = []
    for r in staged:
        stab = []
        p, f, e, res, status = run_one(" ".join(r), r[0], timeout, pid, stab)
        results.append((r, p, f, e, res, status, stab))
        if status.startswith("timeout"):
            print(status)
            if any(q.startswith("timescale=") and q != "timescale=1" for q in r[1:]):
                request("abort")  # a run at host_timescale > 1: its cleanup puts 1 back
            break  # the game is busy with it: the next request would be ignored

    print("\n==== summary ====")
    code = 0
    envs = 0
    for r, p, f, e, res, status, stab in results:
        ok = status == "done" and f == 0
        label = ("ENV" if e else "PASS") if ok else "FAIL"
        print("%-4s %-22s %3d passed %3d failed %3d env  %s" % (label, r[0], p, f, e,
              res if status == "done" else status))
        if ok and e:
            envs += e
            print("     ENV: %d case(s) ended for environment reasons (see the [ENV] lines): not a project failure, not a pass" % e)
        if len(r) > 1:
            print("     params: %s" % " ".join(r[1:]))
        for l in stab:  # movement stability per case (STABLE / UNSTABLE; an UNSTABLE case fails its stab_stable check)
            print("     %s" % l)
        if status.startswith("timeout"):
            code = 4
        elif not ok and code == 0:
            code = 1
    if code == 0 and envs:
        code = 5
    for r in staged[len(results):]:
        print("SKIP %-22s (not run after the timeout)" % r[0])

    if "eject" in opts:
        print("ejecting (--eject)")
        if not eject():
            return code or 3
    return code


if __name__ == "__main__":
    sys.exit(main())
