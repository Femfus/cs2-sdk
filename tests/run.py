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
4 timeout (run.py sent "abort" itself; --abort: the SDK did not take the request),
5 no check failed but a case (or a run) ended as ENV (environment problem), 6 CS2 exited
(crashed) during a run, 7 a run made no checks at all (0 passed 0 failed: nothing measured,
never a PASS), 8 a run was aborted (F7, --abort, or the map it waited for never came),
9 build/bin/cs2_internal.dll or sdk_inject.exe missing (build first), 10 run.py itself failed
(a Python error). Several runs: the worst one in the order 6, 4, 8, 1, 7, 5.

Options: --timeout=S (per run; default: the script's "# timeout: S" header line, else 240),
--no-inject (use whatever is loaded), --reinject (always eject + inject), --eject (eject at
the end; alone: only eject), --keep (stay injected: the default), --abort (stop the running
test), --status.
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
    """run.txt = line, atomically: written to run.tmp and renamed over, so the DLL (which polls,
    reads and deletes run.txt every 250 ms) never sees an empty or half-written request. The
    rename is retried while the DLL has the old file open (2 s)."""
    os.makedirs(TESTS, exist_ok=True)
    tmp = RUNTXT[:-4] + ".tmp"
    with open(tmp, "w") as f:
        f.write(line + "\n")
    end = time.time() + 2
    while True:
        try:
            os.replace(tmp, RUNTXT)
            return
        except PermissionError:
            if time.time() > end:
                raise
            time.sleep(0.05)


# ---- the CS2 process (ctypes, no PowerShell: cheap enough to ask every few seconds) ----
def _kernel32():
    import ctypes
    from ctypes import wintypes
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    k.OpenProcess.restype = wintypes.HANDLE
    k.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    k.CloseHandle.argtypes = [wintypes.HANDLE]
    k.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    k.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    return k


class _ModuleEntry(object):
    _type = None

    @classmethod
    def type(cls):
        if cls._type is None:
            import ctypes
            from ctypes import wintypes

            class MODULEENTRY32W(ctypes.Structure):
                _fields_ = [("dwSize", wintypes.DWORD), ("th32ModuleID", wintypes.DWORD),
                            ("th32ProcessID", wintypes.DWORD), ("GlblcntUsage", wintypes.DWORD),
                            ("ProccntUsage", wintypes.DWORD), ("modBaseAddr", ctypes.c_void_p),
                            ("modBaseSize", wintypes.DWORD), ("hModule", wintypes.HMODULE),
                            ("szModule", ctypes.c_wchar * 256), ("szExePath", ctypes.c_wchar * 260)]
            cls._type = MODULEENTRY32W
        return cls._type


def pid_alive(pid):
    """Is process pid still running? (True when it can't be told: never a false "crashed".)"""
    if os.name != "nt" or not pid:
        return True
    import ctypes
    from ctypes import wintypes
    k = _kernel32()
    h = k.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return ctypes.get_last_error() != 87  # ERROR_INVALID_PARAMETER: no such process
    try:
        code = wintypes.DWORD()
        if not k.GetExitCodeProcess(h, ctypes.byref(code)):
            return True
        return code.value == 259  # STILL_ACTIVE
    finally:
        k.CloseHandle(h)


def sdk_module_loaded(pid):
    """Is a cs2_internal*.dll (ours: sdk_inject.exe loads it with LoadLibraryA) in pid's module
    list? None when the list can't be read."""
    if os.name != "nt" or not pid:
        return None
    import ctypes
    k = _kernel32()
    ME = _ModuleEntry.type()
    k.Module32FirstW.argtypes = k.Module32NextW.argtypes = [ctypes.c_void_p, ctypes.POINTER(ME)]
    for _ in range(5):
        snap = k.CreateToolhelp32Snapshot(0x8 | 0x10, pid)  # TH32CS_SNAPMODULE | SNAPMODULE32
        if snap and snap != ctypes.c_void_p(-1).value:
            break
        if ctypes.get_last_error() != 24:  # ERROR_BAD_LENGTH: the module list changed, try again
            return None
        time.sleep(0.05)
    else:
        return None
    try:
        e = ME()
        e.dwSize = ctypes.sizeof(ME)
        ok = k.Module32FirstW(snap, ctypes.byref(e))
        while ok:
            if e.szModule.lower().startswith("cs2_internal"):
                return True
            ok = k.Module32NextW(snap, ctypes.byref(e))
        return False
    finally:
        k.CloseHandle(snap)


def wait_module_gone(pid, timeout):
    """After the unload: until no cs2_internal*.dll is left in CS2 (True), or it can't be told
    (None: the caller falls back to a short sleep). False: still there after timeout."""
    end = time.time() + timeout
    while True:
        m = sdk_module_loaded(pid)
        if m is None:
            return None
        if not m:
            return True
        if time.time() > end:
            return False
        time.sleep(0.2)


def other_copy_loaded(pid):
    """Without loaded.txt: is some other copy of the SDK loaded? The module list says it when it
    can be read. Else log.txt written in the last 3 s, unless the last copy reported itself
    gone (unloaded.txt: this pid, result=ok, after the log's last line)."""
    m = sdk_module_loaded(pid)
    if m is not None:
        return m
    u = read_kv(UNLOADED)
    try:
        if u and u.get("result") == "ok" and u.get("pid") == str(pid) and os.path.getmtime(UNLOADED) >= os.path.getmtime(LOG) - 1:
            return False
    except OSError:
        pass
    return log_alive()


def script_timeout(base):
    """A script's own timeout in seconds: a "# timeout: S" line in its header comments (the
    lines before the first instruction), else None."""
    try:
        with open(os.path.join(SCRIPTS, base), encoding="utf-8", errors="replace") as f:
            for l in f:
                l = l.strip()
                if l and not l.startswith("#"):
                    break
                m = re.match(r"#\s*timeout\s*[:=]\s*(\d+)\b", l, re.I)
                if m:
                    return float(m.group(1))
    except OSError:
        pass
    return None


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
    pid = int(have.get("pid", 0) or 0) if have.get("pid", "").isdigit() else 0
    if pid and not pid_alive(pid):
        print("eject: CS2 (pid %d) is gone: nothing to unload" % pid)
        return True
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
        if wait_module_gone(pid, 20) is None:
            time.sleep(3.0)
        return True
    if not wait(lambda: read_kv(UNLOADED) is not None, 40):
        print("eject: the SDK did not report unloaded (unloaded.txt) within 40 s")
        return False
    d = read_kv(UNLOADED) or {}
    if d.get("result") != "ok":
        print("eject: the SDK could not unload (something still runs its code): it stays loaded; restart CS2")
        return False
    # FreeLibraryAndExitThread comes right after the marker: done once the module is gone
    gone = wait_module_gone(pid, 10)
    if gone is None:
        time.sleep(0.5)
    elif not gone:
        print("eject: unloaded.txt said ok but cs2_internal*.dll is still in CS2 after 10 s")
        return False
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
    if not ejected and other_copy_loaded(pid):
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
    aborted = False
    next_alive = time.time() + 2
    while time.time() < end:
        time.sleep(0.5)
        for l in log.lines():
            if "[test]" in l:
                print(l)
                if stab is not None and "[stab]" in l:
                    stab.append(l[l.index("[stab]"):].strip())
                if "ABORTED" in l:
                    aborted = True
            if ignored in l:
                return 0, 1, 0, "-", "ignored: another test is running (python tests/run.py --abort)"
            m = done.search(l)
            if m:
                res = m.group(4).strip()
                return (int(m.group(1)), int(m.group(2)), int(m.group(3) or 0), res,
                        "aborted" if aborted or res == "abort" else "done")
        if pid and time.time() >= next_alive:
            next_alive = time.time() + 2
            if not pid_alive(pid):
                return 0, 0, 0, "-", "crashed: CS2 (pid %d) exited during the run" % pid
    # the game would go on with it and refuse the next request: stop it (its cleanup runs)
    print("timeout after %.0f s: sending abort" % timeout)
    request("abort")
    wait(lambda: any(done.search(l) for l in log.lines()), 15)
    return 0, 0, 0, "-", "timeout after %.0f s (aborted by run.py; a longer run: --timeout=S or \"# timeout: S\" in the script)" % timeout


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
        if not loaded(pid):
            print("--abort: no SDK with test support is loaded")
            return 3
        request("abort")
        if not wait(lambda: not os.path.exists(RUNTXT), 5):
            print("--abort: the SDK did not take the request within 5 s (is the game rendering?)")
            return 4
        print("--abort: sent (a running test stops at its next game tick, its cleanup runs)")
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

    if "no-inject" not in opts:
        missing = [p for p in (DLL, INJ) if not os.path.isfile(p)]
        if missing:
            print("missing %s - build first (cmake --build build)" % ", ".join(missing))
            return 9
    if not ensure_injected(pid, opts):
        return 3

    results = []
    for r in staged:
        stab = []
        t = timeout if "timeout" in opts else (script_timeout(r[0]) if r[0].lower().endswith(".txt") else None) or timeout
        p, f, e, res, status = run_one(" ".join(r), r[0], t, pid, stab)
        results.append((r, p, f, e, res, status, stab))
        if status.startswith("timeout") or status.startswith("crashed"):
            print(status)
            break  # the game is gone, or was busy past the timeout: no more runs

    print("\n==== summary ====")
    codes = set()
    for r, p, f, e, res, status, stab in results:
        empty = status == "done" and p == 0 and f == 0 and e == 0
        ok = status == "done" and f == 0 and not empty
        label = ("ENV" if e else "PASS") if ok else "FAIL"
        print("%-4s %-22s %3d passed %3d failed %3d env  %s" % (label, r[0], p, f, e,
              res if status in ("done", "aborted") else status))
        if ok and e:
            print("     ENV: %d case(s) ended for environment reasons (see the [ENV] lines): not a project failure, not a pass" % e)
        if empty:
            print("     no checks at all: nothing was measured (not a pass)")
        if status == "aborted":
            print("     ABORTED (F7, --abort, or the map it waited for never came)")
        if len(r) > 1:
            print("     params: %s" % " ".join(r[1:]))
        for l in stab:  # movement stability per case (STABLE / UNSTABLE; an UNSTABLE case fails its stab_stable check)
            print("     %s" % l)
        if status.startswith("crashed"):
            codes.add(6)
        elif status.startswith("timeout"):
            codes.add(4)
        elif status == "aborted":
            codes.add(8)
        elif empty:
            codes.add(7)
        elif not ok:
            codes.add(1)
        elif e:
            codes.add(5)
    code = next((c for c in (6, 4, 8, 1, 7, 5) if c in codes), 0)
    for r in staged[len(results):]:
        print("SKIP %-22s (not run after the %s)" % (r[0], "crash" if 6 in codes else "timeout"))

    if "eject" in opts and 6 in codes:
        print("--eject: CS2 is gone, nothing to eject")
    elif "eject" in opts:
        print("ejecting (--eject)")
        if not eject():
            return code or 3
    return code


if __name__ == "__main__":
    try:
        rc = main()
    except KeyboardInterrupt:
        rc = 130
    except Exception:  # a Python error is not "a check failed" (1): its own code
        import traceback
        traceback.print_exc()
        print("run.py failed (a Python error, above): exit 10")
        rc = 10
    sys.exit(rc)
