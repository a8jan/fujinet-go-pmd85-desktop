#!/usr/bin/env python3
"""Run the Windows build's tests on a real Windows machine over SSH.

tools/dev-windows.sh vm-test calls this after a build. The tests come from
ctest (build-win/, configured with Wine as the emulator); each runs natively
on the machine instead, which Wine cannot stand in for everywhere (FujiNet's
shutdown after the web UI's Restart hangs under Wine; drivewire_smoke checks
it here, PMD85_TEST_RESTART=1).

The machine gets the files the tests name at the same absolute paths, under
C:\\ (a path the build compiled in, /srv/... say, is C:\\srv\\... there):
the test programs, the FujiNet runtime the build made, and the files and
folders the test commands take as arguments. A test run by a host tool
(paste_probe, Python) runs only when the machine has Python (py -3).

Environment:
  PMD85_WIN_VM      user@host of the machine (OpenSSH server; required)
  PMD85_WIN_VM_KEY  the SSH key to use (optional)

Usage: windows-vm-test.py <build dir> [test name regex]

SPDX-License-Identifier: GPL-3.0-or-later
"""

import io
import json
import os
import re
import subprocess
import sys
import tarfile

DEFAULT_TIMEOUT = 600


def die(msg):
    print(f"vm-test: {msg}", file=sys.stderr)
    sys.exit(2)


def win(path):
    """A POSIX absolute path as the machine sees the mirrored copy."""
    return "C:" + path.replace("/", "\\")


def ps_quote(text):
    return "'" + str(text).replace("'", "''") + "'"


def ssh_base():
    host = os.environ.get("PMD85_WIN_VM")
    if not host:
        die("set PMD85_WIN_VM=user@host (a Windows machine with the OpenSSH server)")
    cmd = ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10"]
    key = os.environ.get("PMD85_WIN_VM_KEY")
    if key:
        cmd += ["-i", key]
    return cmd + [host]


def main():
    if len(sys.argv) < 2:
        die("usage: windows-vm-test.py <build dir> [test name regex]")
    build = os.path.abspath(sys.argv[1])
    only = re.compile(sys.argv[2]) if len(sys.argv) > 2 else None
    ssh = ssh_base()

    info = json.loads(subprocess.run(["ctest", "--show-only=json-v1"], cwd=build, check=True,
                                     capture_output=True, text=True).stdout)
    tests, files = [], set()
    out_dir = os.path.join(build, "fujinet-work", "out")
    if os.path.isdir(out_dir):
        files.add(out_dir)                      # the FujiNet runtime the tests load
    for t in info["tests"]:
        if only and not only.search(t["name"]):
            continue
        props = {p["name"]: p["value"] for p in t.get("properties", [])}
        cmd = list(t.get("command", []))
        if not cmd:
            continue
        host_tool = None
        if os.path.basename(cmd[0]) == "wine":
            cmd = cmd[1:]
        elif os.path.basename(cmd[0]).startswith("python"):
            host_tool = "python"
            cmd = [a for a in cmd[1:] if a != "-I"]
        else:
            continue
        for arg in cmd:
            if arg.startswith("/") and os.path.exists(arg):
                files.add(arg)
        wd = props.get("WORKING_DIRECTORY", build)
        tests.append({
            "name": t["name"],
            "exe": win(cmd[0]) if host_tool is None else "py",
            "args": ([] if host_tool is None else ["-3", "-I", win(cmd[0])]) +
                    [win(a) if a.startswith("/") else a for a in cmd[1:]],
            "wd": win(wd),
            "timeout": int(float(props.get("TIMEOUT", DEFAULT_TIMEOUT))),
            "skip": int(props.get("SKIP_RETURN_CODE", -1)),
            "tool": host_tool or "",
        })
        files.add(wd)
    if not tests:
        die("no test matches")

    # the runner, beside the build's mirror
    lines = ["$ErrorActionPreference = 'Continue'",
             "$env:PMD85_TEST_RESTART = '1'",
             "$hasPy = [bool](Get-Command py -ErrorAction SilentlyContinue)",
             "$tests = @("]
    for t in tests:
        args = "@(" + ", ".join(ps_quote(a) for a in t["args"]) + ")"
        lines.append(f"  @{{ n={ps_quote(t['name'])}; exe={ps_quote(t['exe'])}; a={args}; "
                     f"wd={ps_quote(t['wd'])}; to={t['timeout']}; skip={t['skip']}; "
                     f"tool={ps_quote(t['tool'])} }},")
    lines[-1] = lines[-1].rstrip(",")
    lines += [")",
              "foreach ($t in $tests) {",
              "  if ($t.tool -eq 'python' -and -not $hasPy) { Write-Output \"RESULT SKIP $($t.n) 0 (no Python: py -3)\"; continue }",
              "  New-Item -ItemType Directory -Force -Path $t.wd | Out-Null",
              "  $log = Join-Path $env:TEMP ('pmd85-' + $t.n + '.out'); $err = $log + '.err'",
              "  $sw = [Diagnostics.Stopwatch]::StartNew()",
              "  $sp = @{ FilePath=$t.exe; WorkingDirectory=$t.wd; NoNewWindow=$true; PassThru=$true;",
              "          RedirectStandardOutput=$log; RedirectStandardError=$err }",
              "  if ($t.a.Count -gt 0) { $sp.ArgumentList = $t.a }",
              "  $p = Start-Process @sp",
              "  $null = $p.Handle",
              "  if (-not $p.WaitForExit($t.to * 1000)) {",
              "    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue",
              "    $st = 'TIMEOUT'",
              "  } else {",
              "    $p.WaitForExit()",
              "    $st = if ($p.ExitCode -eq 0) { 'PASS' } elseif ($p.ExitCode -eq $t.skip) { 'SKIP' } else { 'FAIL' }",
              "  }",
              "  $secs = [math]::Round($sw.Elapsed.TotalSeconds, 1)",
              "  Write-Output \"RESULT $st $($t.n) $secs\"",
              "  if ($st -eq 'FAIL' -or $st -eq 'TIMEOUT' -or $st -eq 'SKIP') {",
              "    Write-Output '----8<----'",
              "    Get-Content $log, $err -Tail 40 -ErrorAction SilentlyContinue | Write-Output",
              "    Write-Output '---->8----'",
              "  }",
              "}"]
    runner = "\r\n".join(lines) + "\r\n"
    runner_path = os.path.join(build, "vm-test.ps1")

    # one tar of everything, extracted at C:\ (paths without their leading /)
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        # Windows' tar makes no missing parent folder: each one goes in first
        parents = set()
        for path in list(files) + [runner_path]:
            d = os.path.dirname(path.rstrip("/")) if not os.path.isdir(path) else path.rstrip("/")
            while d and d != "/":
                parents.add(d)
                d = os.path.dirname(d)
        for d in sorted(parents):
            ti = tarfile.TarInfo(d.lstrip("/"))
            ti.type = tarfile.DIRTYPE
            ti.mode = 0o755
            tar.addfile(ti)
        for path in sorted(files):
            if os.path.isdir(path):
                tar.add(path, arcname=path.lstrip("/"),
                        filter=lambda ti: None if "/.git" in ti.name or ti.name.endswith(".o") else ti)
            else:
                tar.add(path, arcname=path.lstrip("/"))
        data = runner.encode("utf-8")
        ti = tarfile.TarInfo(runner_path.lstrip("/"))
        ti.size = len(data)
        tar.addfile(ti, io.BytesIO(data))
    print(f"vm-test: copying {buf.tell() // 1024} KB to {os.environ['PMD85_WIN_VM']}", flush=True)
    subprocess.run(ssh + ["tar -xzf - -C C:\\"], input=buf.getvalue(), check=True)

    print(f"vm-test: running {len(tests)} test(s)", flush=True)
    proc = subprocess.run(ssh + [f"powershell -NoProfile -ExecutionPolicy Bypass -File {win(runner_path)}"],
                          capture_output=True, text=True, errors="replace")
    counts, failed, in_log = {}, [], False
    for line in proc.stdout.splitlines():
        if line.startswith("RESULT "):
            _, st, name, secs = (line.split(" ", 4) + [""])[:4]
            counts[st] = counts.get(st, 0) + 1
            if st in ("FAIL", "TIMEOUT"):
                failed.append(name)
            print(f"  {st:7} {name} ({secs} s)")
        elif line == "----8<----":
            in_log = True
        elif line == "---->8----":
            in_log = False
        elif in_log:
            print(f"      | {line}")
    if proc.returncode != 0 or proc.stderr.strip():
        print(proc.stderr.strip(), file=sys.stderr)
    print("vm-test: " + ", ".join(f"{n} {s.lower()}" for s, n in sorted(counts.items())))
    return 1 if failed or proc.returncode != 0 else 0


if __name__ == "__main__":
    sys.exit(main())
