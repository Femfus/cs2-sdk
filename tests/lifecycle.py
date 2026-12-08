"""Lifecycle loop: map change -> disconnect -> reconnect -> eject -> reinject, N times.

  python tests/lifecycle.py [loops=10] [home=de_nuke] [other=de_dust2] [--timeout=S]
                            [--max-private-mb=150] [--max-ws-mb=400] [--max-slope-mb=8]

Each loop, every step through tests/run.py (this script never injects or ejects by itself):

  1. map change    run.py scripts/life_map.txt to=<other|home>   (alternates; the SDK answers)
  2. disconnect    run.py scripts/life_disc.txt                   (cleanup "disconnect": main menu)
  3. reconnect     run.py life_probe map=<home>                   (the DLL loads the map from the
                                                                   main menu, then checks its hooks)
  4. eject         run.py --eject
  5. reinject      run.py life_probe                              (run.py injects the build again;
                                                                   the probe checks the hooks are live)
  6. memory        cs2.exe private bytes + working set, read from here (survives the eject)

After the loops: run.py env (T52). Every run sends the pinned environment first (tests/Tests.hpp
kPinned: game_type 0 / game_mode 1, physics and bot cvars at their defaults, ...) and every map
the DLL loads (the reconnect from the main menu, life_map.txt) has "game_type 0; game_mode 1" in
front, so the loop cannot leave the game in another mode. The env run puts the pinned values back
and reads them back (tick rate, gravity, a bot that joins and walks): exit 0 passes; anything
else, ENV included (the environment after the loops is not the pinned one, e.g. bots frozen),
fails the lifecycle (2026-12-07: bots stopped walking / joining after this loop).

After every step: the same cs2.exe process is still alive (a new pid or none = a crash) and
run.py's exit code is 0 (its DONE line came: the SDK answered; life_probe's checks passed).
At the end: private bytes / working set growth from the first loop's sample to the last one,
and the least-squares slope per loop over loops 1..N (loop 0, before the first eject, is
printed only: the first map loads warm the game's own caches).

Limits (all provisional, not measured yet; the first runs settle them):
  --max-private-mb=150  total private-bytes growth over the loops. A leaked copy of our DLL's
                        state (ImGui context + font atlas, ~5-10 MB) per reinject over 10 loops
                        is 50-100 MB; the game's own map-load churn is the rest of the margin.
  --max-ws-mb=400       total working-set growth (noisier: the OS trims and the game streams).
  --max-slope-mb=8      private-bytes slope per loop: about one leaked ImGui context a loop.

Exit code: 0 every check passed, 1 a check failed, 2 CS2 not running / bad usage,
3 the game process died or changed (a crash).
"""
import ctypes, ctypes.wintypes as wt, os, re, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUN = os.path.join(ROOT, "tests", "run.py")
# written by the DLL when the game state changes (tests/run.py game_state reads it too)
STATE = os.path.join(os.environ.get("APPDATA", ""), "MollySDK", "tests", "state.txt")
LOG = os.path.join(os.environ.get("APPDATA", ""), "MollySDK", "log.txt")

TH32CS_SNAPPROCESS = 0x2
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
SYNCHRONIZE = 0x100000
STILL_ACTIVE = 259


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD), ("cntThreads", wt.DWORD),
                ("th32ParentProcessID", wt.DWORD), ("pcPriClassBase", ctypes.c_long), ("dwFlags", wt.DWORD),
                ("szExeFile", ctypes.c_wchar * 260)]


class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                ("PeakPagefileUsage", ctypes.c_size_t), ("PrivateUsage", ctypes.c_size_t)]


k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
k32.Process32FirstW.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
k32.Process32NextW.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
k32.K32GetProcessMemoryInfo.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESS_MEMORY_COUNTERS_EX), wt.DWORD]


def cs2_pid():
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == wt.HANDLE(-1).value:
        return None
    try:
        e = PROCESSENTRY32W()
        e.dwSize = ctypes.sizeof(e)
        ok = k32.Process32FirstW(snap, ctypes.byref(e))
        while ok:
            if e.szExeFile.lower() == "cs2.exe":
                return int(e.th32ProcessID)
            ok = k32.Process32NextW(snap, ctypes.byref(e))
    finally:
        k32.CloseHandle(snap)
    return None


def alive(pid):
    h = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, pid)
    if not h:
        return False
    try:
        code = wt.DWORD(0)
        return bool(k32.GetExitCodeProcess(h, ctypes.byref(code))) and code.value == STILL_ACTIVE
    finally:
        k32.CloseHandle(h)


def memory(pid):
    """(private MB, working set MB) or (None, None)."""
    h = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not h:
        return None, None
    try:
        m = PROCESS_MEMORY_COUNTERS_EX()
        m.cb = ctypes.sizeof(m)
        if not k32.K32GetProcessMemoryInfo(h, ctypes.byref(m), m.cb):
            return None, None
        return m.PrivateUsage / 1048576.0, m.WorkingSetSize / 1048576.0
    finally:
        k32.CloseHandle(h)


def game_state(pid):
    """"MainMenu" / "Loading" / "InMap" / "NoTicks" from state.txt of this pid, or None."""
    try:
        with open(STATE) as f:
            d = dict(l.strip().split("=", 1) for l in f if "=" in l)
    except OSError:
        return None
    return d.get("state") if d.get("pid") == str(pid) else None


def wait_left_map(pid, secs=20.0):
    """Until the game is out of the map (the disconnect went through); the state seen last."""
    end = time.time() + secs
    st = game_state(pid)
    while time.time() < end and st == "InMap":
        time.sleep(0.5)
        st = game_state(pid)
    return st


def slope(ys):
    """Least-squares slope per index."""
    n = len(ys)
    if n < 2:
        return 0.0
    mx = (n - 1) / 2.0
    my = sum(ys) / n
    num = sum((i - mx) * (y - my) for i, y in enumerate(ys))
    den = sum((i - mx) ** 2 for i in range(n))
    return num / den if den else 0.0


class Checks:
    def __init__(self):
        self.passed = 0
        self.failed = []

    def add(self, ok, text):
        print("[%s] %s" % ("PASS" if ok else "FAIL", text), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed.append(text)
        return ok


def run_py(args, timeout):
    """run.py with args; (exit code, seconds, the [test] life: line or None). Output streamed."""
    cmd = [sys.executable, RUN] + args + ["--timeout=%d" % timeout]
    print("\n>>> run.py %s" % " ".join(args), flush=True)
    t0 = time.time()
    life = None
    try:
        p = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding="utf-8", errors="replace")
    except OSError as e:
        print("cannot start run.py: %s" % e)
        return 2, 0.0, None
    for line in p.stdout:
        sys.stdout.write("    " + line)
        m = re.search(r"\blife: pid=.*$", line)
        if m:
            life = m.group(0).strip()
    p.wait()
    return p.returncode, time.time() - t0, life


def main():
    try:
        sys.stdout.reconfigure(errors="replace")
    except (AttributeError, ValueError):
        pass
    kv, opts = {}, {}
    if {"-h", "--help", "help"} & set(sys.argv[1:]):
        print(__doc__)
        return 0
    for a in sys.argv[1:]:
        if a.startswith("--"):
            k, _, v = a[2:].partition("=")
            opts[k] = v or "1"
        elif "=" in a:
            k, _, v = a.partition("=")
            kv[k] = v
        else:
            print(__doc__)
            return 2
    try:
        loops = int(kv.get("loops", 10))
        timeout = int(float(opts.get("timeout", 240)))
        max_priv = float(opts.get("max-private-mb", 150))
        max_ws = float(opts.get("max-ws-mb", 400))
        max_slope = float(opts.get("max-slope-mb", 8))
    except ValueError:
        print(__doc__)
        return 2
    if loops < 1:
        print("loops must be >= 1")
        return 2
    home, other = kv.get("home", "de_nuke"), kv.get("other", "de_dust2")

    pid = cs2_pid()
    if not pid:
        print("CS2 is not running (start it yourself with -insecure; this script never launches it)")
        return 2
    print("lifecycle: cs2.exe pid %d, %d loops, home %s, other %s" % (pid, loops, home, other))
    checks = Checks()
    samples = []   # (loop, private MB, working set MB, life line)
    t_start = time.time()

    def still_alive(where):
        ok = alive(pid) and cs2_pid() == pid
        checks.add(ok, "%s: cs2.exe pid %d still running%s" % (where, pid, "" if ok else " -- the game died or restarted (crash?)"))
        return ok

    def step(where, args, must_pass=False):
        """run.py once; False when the game died, or (must_pass) when run.py failed: an eject or
        reinject that failed leaves the next loop testing the wrong copy (or none): stop (T44 D4)."""
        code, secs, life = run_py(args, timeout)
        checks.add(code == 0, "%s: run.py %s exit %d (%.1f s)" % (where, " ".join(args), code, secs))
        ok = still_alive(where)
        if ok and must_pass and code != 0:
            print("%s failed (run.py exit %d): stopping, the next loop would not test a fresh injection" % (where, code))
            return False, life
        return ok, life

    def stop(code):
        print()
        print("==== lifecycle: stopped early, %d passed, %d failed in %.0f s ====" % (checks.passed, len(checks.failed), time.time() - t_start))
        for f in checks.failed:
            print("FAIL", f)
        return code

    # loop 0: where we are now (no eject yet), for the record
    code, secs, life = run_py(["life_probe"], timeout)
    checks.add(code == 0, "loop 0 probe: run.py life_probe exit %d (%.1f s)" % (code, secs))
    if not still_alive("loop 0"):
        return stop(3)
    priv, ws = memory(pid)
    samples.append((0, priv, ws, life))
    print("loop 0: private %.1f MB, working set %.1f MB  %s" % (priv or -1, ws or -1, life or ""))

    for i in range(1, loops + 1):
        tag = "loop %d/%d" % (i, loops)
        target = other if i % 2 else home
        ok, _ = step(tag + " map change", ["scripts/life_map.txt", "to=" + target])
        if not ok:
            return stop(3)
        ok, _ = step(tag + " disconnect", ["scripts/life_disc.txt"])
        if not ok:
            return stop(3)
        # the disconnect goes out as the run's cleanup: the reconnect request must not reach
        # the game while it is still in the map (it would start there and lose its ticks)
        st = wait_left_map(pid)
        # T44 B10: no state (state.txt missing / another pid's) is not proof it left: a fail
        checks.add(st is not None and st != "InMap", "%s disconnect: the game left the map (state %s)" % (tag, st or "unknown: no state.txt for this pid"))
        if not still_alive(tag + " main menu"):
            return stop(3)
        ok, _ = step(tag + " reconnect", ["life_probe", "map=" + home])
        if not ok:
            return stop(3)
        ok, _ = step(tag + " eject", ["--eject"], must_pass=True)
        if not ok:
            return stop(3)
        # run.py refuses to inject while log.txt was written < 3 s ago without loaded.txt ("another
        # copy is loaded"): the unload's own last lines make it look live right after an eject
        # (T43: loop 1's reinject hit that 0.4 s after the eject). Let it go quiet first (<= 10 s).
        t0 = time.time()
        while time.time() - t0 < 10:
            try:
                if time.time() - os.path.getmtime(LOG) >= 3.5:
                    break
            except OSError:
                break
            time.sleep(0.25)
        ok, life = step(tag + " reinject", ["life_probe"], must_pass=True)
        if not ok:
            return stop(3)
        priv, ws = memory(pid)
        samples.append((i, priv, ws, life))
        print("%s: private %.1f MB, working set %.1f MB  %s" % (tag, priv or -1, ws or -1, life or ""))

    # ---- the pinned environment back, and read back (T52) ----
    code, secs, _ = run_py(["env"], timeout)
    checks.add(code == 0, "after the loops: run.py env exit %d (%.1f s)%s" % (code, secs,
               "" if code == 0 else " -- the environment is not the pinned one after the loops (see the [ENV] lines: bots frozen?)"
               if code == 5 else ""))
    if not still_alive("after the loops"):
        return stop(3)

    # ---- memory ----
    print("\n==== memory (cs2.exe, after each reinject) ====")
    for i, p, w, _ in samples:
        print("loop %2d  private %8.1f MB  working set %8.1f MB" % (i, p or -1, w or -1))
    meas = [s for s in samples[1:] if s[1] is not None and s[2] is not None]
    if len(meas) >= 2:
        dp, dw = meas[-1][1] - meas[0][1], meas[-1][2] - meas[0][2]
        sp, sw = slope([s[1] for s in meas]), slope([s[2] for s in meas])
        checks.add(dp < max_priv, "memory: private bytes grew %.1f MB from loop %d to loop %d (< %.0f MB, provisional)"
                   % (dp, meas[0][0], meas[-1][0], max_priv))
        checks.add(dw < max_ws, "memory: working set grew %.1f MB from loop %d to loop %d (< %.0f MB, provisional)"
                   % (dw, meas[0][0], meas[-1][0], max_ws))
        checks.add(sp < max_slope, "memory: private bytes slope %.2f MB per loop over %d loops (< %.1f, provisional; working set %.2f)"
                   % (sp, len(meas), max_slope, sw))
    elif loops >= 2:
        checks.add(False, "memory: fewer than 2 samples read (OpenProcess / K32GetProcessMemoryInfo failed?)")
    else:
        print("memory: 1 loop only, no growth to judge (loops=2 or more)")

    print("\n==== lifecycle: %d passed, %d failed in %.0f s ====" % (checks.passed, len(checks.failed), time.time() - t_start))
    for f in checks.failed:
        print("FAIL", f)
    return 1 if checks.failed else 0


if __name__ == "__main__":
    sys.exit(main())
