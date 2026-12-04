"""Run an in-game test from a shell: python tests/run.py <scenario> [key=value ...]

The standard loop for agents and people: edit -> build -> python tests/run.py <scenario>.

  1. CS2 must be running with -insecure (never launched or injected otherwise).
  2. Makes sure the current build is injected: if an older build of ours is loaded
     (%APPDATA%/MollySDK/tests/loaded.txt older than build/bin/cs2_internal.dll) it is
     ejected through run.txt ("eject") and the new one injected with build/bin/sdk_inject.exe
     (a LoadLibrary injector, tests/inject.cpp). The DLL is copied to a unique name in
     %TEMP%/MollySDK first, so the build output is never locked by the game.
     If some copy of the SDK is loaded that doesn't answer (no loaded.txt: an old build or
     a manually mapped one), it stops and asks you to eject it (INSERT in game).
  3. Writes "<scenario> key=value ..." to %APPDATA%/MollySDK/tests/run.txt, prints the
     run's [test] lines from log.txt as they come, until "DONE <scenario> pass=N fail=M
     result=<file>" (the same lines are in the result file).
Exit code: 0 all checks passed, 1 a check failed, 2 CS2 not running / not -insecure,
3 can't inject / another copy loaded, 4 timeout.

Options: --timeout S (default 240), --no-inject (use whatever is loaded), --reinject
(always eject + inject), --eject (only eject and exit), --abort (stop the running test).
"""
import os, re, sys, time, shutil, subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(os.environ.get("APPDATA", ""), "MollySDK")
TESTS = os.path.join(APP, "tests")
LOG = os.path.join(APP, "log.txt")
LOADED = os.path.join(TESTS, "loaded.txt")
RUNTXT = os.path.join(TESTS, "run.txt")
DLL = os.path.join(ROOT, "build", "bin", "cs2_internal.dll")
INJ = os.path.join(ROOT, "build", "bin", "sdk_inject.exe")


def cs2():
    """(pid, command line) of cs2.exe or (None, None)."""
    ps = ("$p = Get-CimInstance Win32_Process -Filter \"name='cs2.exe'\" | Select-Object -First 1; "
          "if ($p) { \"$($p.ProcessId)|$($p.CommandLine)\" }")
    out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True).stdout.strip()
    if not out:
        return None, None
    pid, _, cmd = out.partition("|")
    return int(pid), cmd


def loaded(pid):
    """loaded.txt of our running copy (dict) or None."""
    try:
        with open(LOADED) as f:
            d = dict(l.strip().split("=", 1) for l in f if "=" in l)
        return d if int(d.get("pid", 0)) == pid else None
    except OSError:
        return None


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


def eject():
    request("eject")
    if not wait(lambda: not os.path.exists(LOADED), 20):
        print("eject: the SDK did not unload within 20 s")
        return False
    time.sleep(1.0)
    return True


def inject(pid):
    if not os.path.exists(INJ):
        print("missing", INJ, "- build first (cmake --build build)")
        return False
    tmp = os.path.join(os.environ.get("TEMP", "."), "MollySDK")
    os.makedirs(tmp, exist_ok=True)
    dst = os.path.join(tmp, "cs2_internal_%s.dll" % time.strftime("%H%M%S"))
    shutil.copyfile(DLL, dst)
    r = subprocess.run([INJ, str(pid), dst], capture_output=True, text=True)
    print("inject:", r.stdout.strip() or r.stderr.strip())
    if r.returncode != 0:
        return False
    if not wait(lambda: loaded(pid) is not None, 30):
        print("injected, but the SDK did not report in (loaded.txt) within 30 s: see", LOG)
        return False
    return True


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    opts = {}
    for a in sys.argv[1:]:
        if a.startswith("--"):
            k, _, v = a[2:].partition("=")
            opts[k] = v or "1"
    timeout = float(opts.get("timeout", 240))

    pid, cmd = cs2()
    if not pid:
        print("CS2 is not running (start it yourself with -insecure; this script never launches it)")
        return 2
    if "-insecure" not in (cmd or ""):
        print("CS2 is running WITHOUT -insecure: refusing to inject. Command line:", cmd)
        return 2

    have = loaded(pid)
    if "eject" in opts:
        return 0 if (not have or eject()) else 3
    if "abort" in opts:
        request("abort")
        return 0
    if not args:
        print(__doc__)
        return 2

    ejected = False
    if "no-inject" not in opts:
        if have and ("reinject" in opts or os.path.getmtime(DLL) > os.path.getmtime(LOADED)):
            print("ejecting the loaded build (%s)" % have.get("build", "?"))
            if not eject():
                return 3
            have = None
            ejected = True
        if not have:
            if not ejected and log_alive():
                print("another copy of the SDK is loaded (log.txt is live but no loaded.txt): eject it with INSERT in game first")
                return 3
            if not inject(pid):
                return 3
    elif not have:
        print("--no-inject: no SDK with test support is loaded")
        return 3

    # run
    start = os.path.getsize(LOG) if os.path.exists(LOG) else 0
    line = " ".join(args)
    request(line)
    print("requested:", line)
    pat = re.compile(r"DONE %s pass=(\d+) fail=(\d+) result=(.*)$" % re.escape(args[0]))
    end = time.time() + timeout
    pos = start
    while time.time() < end:
        time.sleep(0.5)
        try:
            size = os.path.getsize(LOG)
            if size < pos:
                pos = 0  # log restarted (re-injected)
            with open(LOG, "r", encoding="utf-8", errors="replace") as f:
                f.seek(pos)
                chunk = f.read()
                pos = f.tell()
        except OSError:
            continue
        for l in chunk.splitlines():
            if "[test]" in l:
                print(l)
            m = pat.search(l)
            if m:
                passed, failed, res = int(m.group(1)), int(m.group(2)), m.group(3).strip()
                print("DONE %s: %d passed, %d failed (result file: %s)" % (args[0], passed, failed, res))
                return 1 if failed else 0
    print("timeout after %.0f s waiting for DONE %s (still running? python tests/run.py --abort)" % (timeout, args[0]))
    return 4


if __name__ == "__main__":
    sys.exit(main())
