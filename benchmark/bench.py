#!/usr/bin/env python3
"""Download the graphs, run every tool on them under GNU time, compare the bubbles and write the tables.

Usually started through run.sh, which prepares the conda environment and the tools first.
Every finished run is one JSON file, so the same command continues after an interruption.
"""
import argparse
import csv
import datetime
import filecmp
import hashlib
import http.client
import json
import os
import platform
import re
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import compare_bubbles
import make_tables

HERE = Path(__file__).resolve().parent
GB = 1e9
STEPS = ("download", "run", "compare", "tables")
SET_DEFAULTS = {  # repeats, time limit in minutes
    "small": (3, 10),
    "medium": (3, 60),
    "large": (1, 480),
    "huge": (1, 480),    # the HPRC v2 graphs with their paths, which are 95 % of the files
    "extra": (1, 480),
}


class Tool:
    """One program and mode. `command` builds its arguments; `sets` names the bubble sets read from its output."""

    def __init__(self, name, binary, fmt, sets, command, stdout=False, threads=False, rgfa=False, option=None):
        self.name, self.binary, self.fmt, self.sets, self.command = name, binary, fmt, sets, command
        self.stdout = stdout      # the result comes on standard output
        self.threads = threads    # can use more than one thread
        self.rgfa = rgfa          # needs a graph with stable coordinates (minigraph)
        self.missing = False
        self.option = option      # skipped if the program does not know this option


BF_STACK = "483183820800"  # stack size used by the BubbleFinder authors for all their runs

def bubblegun2(program, graph, output, threads):
    return [program, "-g", graph, "--log_file", f"{output}.tool.log", "bchains", "--bubble_json", output] \
        + (["--threads", str(threads)] if threads > 1 else [])


TOOLS = [
    Tool("bubblegun2", "BG2", "bubblegun", ["bubblegun2"], bubblegun2),
    Tool("bubblegun2-cyclic", "BG2", "bubblegun", ["bubblegun2-cyclic", "bubblegun2-hairpin"],
         lambda *args: bubblegun2(*args) + ["--cyclic"], option="--cyclic"),
    Tool("bf-ultra", "BF", "bubblefinder", ["bf-ultra"], threads=True,
         command=lambda b, g, o, t: [b, "ultrabubbles", "-g", g, "-o", o, "-j", str(t), "-m", BF_STACK]),
    Tool("bf-dbub", "BF", "bubblefinder", ["bf-dbub"], threads=True,
         command=lambda b, g, o, t: [b, "d-bubbles", "-g", g, "-o", o, "-j", str(t), "-m", BF_STACK]),
    Tool("billi", "BILLI", "billi", ["billi", "billi-hairpin"], stdout=True,
         command=lambda b, g, o, t: [b, "decompose", "-w", "-i", g]),
    Tool("vg", "VG", "vg", ["vg-ultra", "vg-other"], stdout=True, threads=True,
         command=lambda b, g, o, t: [b, "snarls", "-n", "-t", str(t), g]),
    Tool("bubblegun", "BUBBLEGUN", "bubblegun", ["bubblegun"],
         lambda b, g, o, t: [b, "-g", g, "--log_file", f"{o}.tool.log", "bchains", "--bubble_json", o]),
    Tool("gfatools", "GFATOOLS", "gfatools", ["gfatools"], stdout=True, rgfa=True,
         command=lambda b, g, o, t: [b, "bubble", g]),
]


def say(message):
    print(f"[{datetime.datetime.now():%H:%M:%S}] {message}", flush=True)


def size_text(n):
    return f"{n / GB:.1f} GB" if n >= GB / 10 else f"{n / 1e6:.1f} MB"


def write_json(path, data):
    partial = path.with_name(f"{path.name}.{platform.node()}.{os.getpid()}.part")
    partial.write_text(json.dumps(data, indent=1) + "\n")
    partial.rename(path)


# ---------------------------------------------------------------- graphs

def read_datasets():
    with open(HERE / "datasets.tsv", newline="") as handle:
        rows = [r for r in csv.DictReader(handle, delimiter="\t") if not r["set"].startswith("#")]
    first = {}
    for row in rows:
        # Graphs made from the same file share the download.
        row["archive_set"] = first.setdefault(row["url"], row["set"])
        row["bytes"], row["gfa_bytes"] = int(row["bytes"]), int(row["gfa_bytes"])
        row["options"] = set(filter(None, (row["options"] or "").split(",")))
    return rows


def piece_size(total):
    return max(16 << 20, -(-total // 64))


def download(url, path, total, connections):
    """Fetch a file in pieces over several connections. Finished pieces are listed in PATH.done, to continue later."""
    done_file, size = Path(f"{path}.done"), piece_size(total)
    done = set(map(int, done_file.read_text().split())) if path.exists() and done_file.exists() else set()
    if not done:
        done_file.write_text("")
        path.write_bytes(b"")
    lock = threading.Lock()

    def fetch(piece):
        at, end = piece * size, min(total, (piece + 1) * size)
        tries = 0
        while at < end:
            before = at
            try:
                request = urllib.request.Request(url, headers={"Range": f"bytes={at}-{end - 1}"})
                with urllib.request.urlopen(request, timeout=60) as answer:
                    if answer.status != 206 or int(answer.headers["Content-Range"].split("/")[1]) != total:
                        raise RuntimeError(f"{url} is not the expected file of {total} bytes")
                    while block := answer.read(1 << 20):
                        os.pwrite(out.fileno(), block, at)
                        at += len(block)
                if at == before:
                    raise OSError("empty answer")
                tries = 0
            except (OSError, http.client.HTTPException) as error:
                tries += 1
                if tries > 8 or getattr(error, "code", 0) in (403, 404, 410):
                    raise RuntimeError(f"downloading {url} failed: {error}") from error
                time.sleep(min(300, 5 * 2 ** tries))
        with lock, open(done_file, "a") as log:
            log.write(f"{piece}\n")

    with open(path, "r+b") as out, ThreadPoolExecutor(connections) as pool:
        try:
            for job in [pool.submit(fetch, i) for i in range(-(-total // size)) if i not in done]:
                job.result()
        except BaseException:
            pool.shutdown(wait=False, cancel_futures=True)
            raise


class Graphs:
    def __init__(self, args):
        self.args = args

    def gfa(self, data):
        return self.args.graphs / data["set"] / f"{data['name']}.gfa"

    def archive(self, data):
        """The downloaded file; it is the GFA itself when the source is not compressed."""
        name = data["url"].removesuffix("/content").rsplit("/", 1)[1]
        return self.gfa(data) if name.endswith(".gfa") else self.args.graphs / data["archive_set"] / name

    def ready(self, data):
        gfa = self.gfa(data)
        stamp = Path(f"{gfa}.ok")
        return gfa.exists() and stamp.exists() and stamp.read_text().strip() == str(gfa.stat().st_size)

    def missing_bytes(self, data):
        """Bytes still to download, and to unpack."""
        if self.ready(data):
            return 0, 0
        archive, gfa = self.archive(data), self.gfa(data)
        have = archive.stat().st_size if archive.exists() else 0
        done = Path(f"{archive}.part.done")
        if done.exists():
            have = len(done.read_text().split()) * piece_size(data["bytes"])
        return max(0, data["bytes"] - have), 0 if archive == gfa or gfa.exists() else data["gfa_bytes"]

    def checksum(self, path, expected):
        """md5:<hex>, or etag:<hex>-<parts>, the S3 checksum of a file uploaded in parts of 8 MiB."""
        kind, value = expected.split(":")
        whole, parts = hashlib.md5(), []
        with open(path, "rb") as handle:
            while block := handle.read(8 << 20):
                if kind == "etag":
                    parts.append(hashlib.md5(block).digest())
                else:
                    whole.update(block)
        if kind == "etag":
            return f"{hashlib.md5(b''.join(parts)).hexdigest()}-{len(parts)}" == value
        return whole.hexdigest() == value

    def fetch(self, data):
        if self.ready(data):
            return
        archive, gfa = self.archive(data), self.gfa(data)
        for path in (archive, gfa):
            path.parent.mkdir(parents=True, exist_ok=True)
        if not (archive.exists() and archive.stat().st_size == data["bytes"]):
            say(f"{data['name']}: downloading {size_text(data['bytes'])}")
            part = Path(f"{archive}.part")
            download(data["url"], part, data["bytes"], self.args.connections)
            part.rename(archive)
            Path(f"{part}.done").unlink()
        say(f"{data['name']}: checking {archive.name}")
        if not self.checksum(archive, data["checksum"]):
            archive.rename(f"{archive}.bad")
            raise RuntimeError(f"wrong checksum, kept as {archive}.bad: start again to download it once more")
        if archive != gfa:
            unpack = (["zstd", "-dcq", "--long=31"] if archive.suffix == ".zst" else ["gzip", "-dc"]) + [str(archive)]
            if gfa.exists():  # unpacked by somebody else: check it and leave it alone
                check = subprocess.Popen(unpack, stdout=subprocess.PIPE)
                same = subprocess.run(["cmp", "-", str(gfa)], stdin=check.stdout).returncode == 0
                check.stdout.close()
                if check.wait() != 0 or not same:
                    raise RuntimeError(f"{gfa} differs from {archive}; move it away and start again")
            else:
                say(f"{data['name']}: unpacking to about {size_text(data['gfa_bytes'])}")
                part = Path(f"{gfa}.part")
                with open(part, "wb") as out:
                    if "nopaths" in data["options"]:
                        first = subprocess.Popen(unpack, stdout=subprocess.PIPE)
                        last = subprocess.run([str(self.args.gfa_tool), "strip"], stdin=first.stdout, stdout=out)
                        first.stdout.close()
                        codes = (first.wait(), last.returncode)
                    else:
                        codes = (subprocess.run(unpack, stdout=out).returncode,)
                if any(codes):
                    raise RuntimeError(f"unpacking {archive} failed")
                part.rename(gfa)
        Path(f"{gfa}.ok").write_text(f"{gfa.stat().st_size}\n")

    def drop(self, data):
        """Free the disk after the runs; the archive stays, so the graph can be unpacked again."""
        gfa = self.gfa(data)
        if self.archive(data) != gfa and gfa.exists():
            gfa.unlink()
            Path(f"{gfa}.ok").unlink(missing_ok=True)


def check_disk(args, graphs, datasets):
    missing = [graphs.missing_bytes(data) for data in datasets]
    load = sum({graphs.archive(data): need for data, (need, _) in zip(datasets, missing)}.values())
    unpacked = [need for _, need in missing]
    need = load + (max(unpacked, default=0) if args.clean else sum(unpacked))
    # The outputs of all tools together have about 0.5 kB per bubble, and the comparison needs 1.5 times as much for
    # a while. That is at most the size of the graph, of which no more than 25 GB are not paths.
    outputs = [min(d["gfa_bytes"], 25 * GB) for d in datasets]
    outputs = int(sum(outputs) + 1.5 * max(outputs, default=0))
    args.graphs.mkdir(parents=True, exist_ok=True)
    free = shutil.disk_usage(args.graphs).free
    say(f"disk: {size_text(load)} to download, {size_text(need)} for graphs, up to about {size_text(outputs)} "
        f"for results; {size_text(free)} free")
    if need + outputs > 0.95 * free and not args.force:
        raise SystemExit("Not enough free disk space. Use --graphs on a larger disk, --clean to keep only one unpacked "
                         "graph at a time, fewer graphs with --graph, or --force to try anyway.")


# ---------------------------------------------------------------- machine

def fastest_cpus():
    """The cores of the fastest kind, for machines that mix fast and slow ones (many ARM chips); otherwise None.

    The whole group is used, not a single core, so that runs with several threads are not slowed down.
    """
    speeds = {}
    for cpu in sorted(os.sched_getaffinity(0)):
        try:
            speeds[cpu] = int(Path(f"/sys/devices/system/cpu/cpu{cpu}/cpufreq/cpuinfo_max_freq").read_text())
        except (OSError, ValueError):
            return None
    fast = [c for c, s in speeds.items() if s > 0.9 * max(speeds.values())]
    return ",".join(map(str, fast)) if len(fast) < len(speeds) else None


def memory_bytes(key="MemTotal"):
    return int(re.search(rf"{key}:\s+(\d+)", Path("/proc/meminfo").read_text()).group(1)) * 1024


def machine(args):
    def output(*command):
        try:
            return subprocess.run(command, capture_output=True, text=True).stdout.strip()
        except OSError:
            return ""
    release = Path("/etc/os-release")
    name = re.search(r'PRETTY_NAME="(.*)"', release.read_text()) if release.exists() else None
    lscpu = output("lscpu")
    return {
        "arch": platform.machine(),
        "cpu": " + ".join(dict.fromkeys(re.findall(r"Model name:\s+(.*)", lscpu))),
        "cores": os.cpu_count(),
        "memory_gb": round(memory_bytes() / GB),
        "os": name.group(1) if name else platform.system(),
        "kernel": platform.release(),
        "graph_disk": output("df", "--output=source,fstype", str(args.graphs)).splitlines()[-1:],
        "lscpu": lscpu,
    }


# ---------------------------------------------------------------- runs

def find_tools(args):
    """Path, version and checksum of every program."""
    default = {
        "BG2": args.work / "tools/bubblegun2/build/bubblegun_cpp",
        "BF": args.work / "tools/bubblefinder/build/BubbleFinder",
        "BILLI": args.work / "tools/billi/billi",
        "GFATOOLS": args.work / "tools/gfatools/gfatools",
        "VG": args.work / "env/bin/vg",
        "BUBBLEGUN": args.work / "env/bin/BubbleGun",
    }
    found = {}
    for key, path in default.items():
        own = os.environ.get(key)
        path = Path(own).resolve() if own else path
        if not path.exists():
            raise SystemExit(f"{path} is missing; run ./run.sh, or set {key} to the program")
        digest = hashlib.sha256()
        with open(path, "rb") as handle:
            while block := handle.read(1 << 22):
                digest.update(block)
        flags = {"BF": ["--version"], "BG2": ["--version"], "BUBBLEGUN": ["--version"],
                 "VG": ["version"], "GFATOOLS": ["version"]}.get(key)
        text = ""
        if flags:
            run = subprocess.run([str(path), *flags], capture_output=True, text=True, cwd=args.work)
            text = next((x for x in (run.stdout + run.stderr).splitlines() if re.search(r"\d", x)), "")
        built = path.parent / ".built" if (path.parent / ".built").exists() else path.parent.parent / ".built"
        if key == "BUBBLEGUN" and not own:
            built = args.work / "tools/bubblegun/.built"
        commit, *options = built.read_text().split() if built.exists() else [""]
        if key == "BUBBLEGUN":  # only a start script, the same for every version
            digest.update(commit.encode())
        found[key] = {"path": str(path), "sha256": digest.hexdigest()[:16], "version": text.strip(),
                      "commit": commit[:9], "build": " ".join(o for o in options if o != "-")}
    options = subprocess.run([found["BG2"]["path"], "bchains", "--help"], capture_output=True, text=True).stdout
    for tool in TOOLS:
        if tool.binary == "BG2":  # versions differ in what they can do
            tool.threads = "--threads" in options
            tool.missing = tool.option is not None and tool.option not in options
    return found


def children(pid):
    found = []
    try:
        for task in os.listdir(f"/proc/{pid}/task"):
            for child in Path(f"/proc/{pid}/task/{task}/children").read_text().split():
                found += [int(child)] + children(int(child))
    except OSError:
        pass
    return found


def own_memory(pids):
    """Memory the processes allocated, in bytes. Mapped file pages, which the system can drop, are left out."""
    total = 0
    for pid in pids:
        try:
            text = Path(f"/proc/{pid}/status").read_text()
        except OSError:
            continue
        total += sum(int(x) for x in re.findall(r"Rss(?:Anon|Shmem):\s+(\d+)", text)) * 1024
    return total


def prepare_cache(gfa, mode):
    """warm: the whole file is in the page cache before the run; cold: none of it is."""
    with open(gfa, "rb", buffering=0) as handle:
        if mode == "warm":
            buffer = bytearray(16 << 20)
            while handle.readinto(buffer):
                pass
        else:
            os.fsync(handle.fileno())
            os.posix_fadvise(handle.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)


def measure(command, prefix, stdout, threads, limit_s, limit_bytes, cpus):
    """Run one command under GNU time and stop it at the limits."""
    timing, log = Path(f"{prefix}.time"), Path(f"{prefix}.log")
    timing.unlink(missing_ok=True)
    wrapped = (["taskset", "-c", cpus] if cpus else []) + ["time", "-v", "-o", str(timing), *command]
    env = dict(os.environ, OMP_NUM_THREADS=str(threads), RAYON_NUM_THREADS=str(threads), LC_ALL="C")
    status, peak = None, 0
    with open(log, "wb") as log_file, open(stdout or os.devnull, "wb") as out_file:
        start = time.monotonic()
        process = subprocess.Popen(wrapped, stdout=out_file if stdout else log_file, stderr=log_file,
                                   stdin=subprocess.DEVNULL, env=env, cwd=log.parent, start_new_session=True)
        try:
            while process.poll() is None:
                elapsed = time.monotonic() - start
                pids = children(process.pid)
                memory = own_memory(pids)
                peak = max(peak, memory)
                if status is None and (elapsed > limit_s or memory > limit_bytes):
                    status = "timeout" if elapsed > limit_s else "out of memory"
                if status:
                    for pid in pids:  # not GNU time itself, which still reports the time and memory used
                        try:
                            os.kill(pid, signal.SIGKILL)
                        except OSError:
                            pass
                time.sleep(0.01 if elapsed < 5 else 0.1)
        except BaseException:
            os.killpg(process.pid, signal.SIGKILL)
            raise
        wall = time.monotonic() - start
    text = timing.read_text(errors="replace") if timing.exists() else ""
    tail = log.read_bytes()[-20000:].decode(errors="replace")
    value = lambda pattern: (re.search(pattern, text) or [None, "0"])[1]
    if status is None:
        if process.returncode == 0:
            status = "ok"
        elif re.search(r"bad_alloc|MemoryError|[Cc]annot allocate|out of memory", tail) or "signal 9" in text \
                or process.returncode in (-9, 137):
            status = "out of memory"
        else:
            status = "failed"
    clock = value(r"Elapsed.*?:\s+([\d:.]+)\n").split(":")
    timed = sum(float(x) * 60 ** i for i, x in enumerate(reversed(clock)))
    record = {
        "status": status, "exit_code": process.returncode,
        "wall_s": round(timed or wall, 2),
        "user_s": float(value(r"User time.*?:\s+([\d.]+)")), "sys_s": float(value(r"System time.*?:\s+([\d.]+)")),
        "max_rss_kb": int(value(r"Maximum resident set size.*?:\s+(\d+)")), "max_own_kb": peak // 1024,
        "major_faults": int(value(r"Major.*?faults:\s+(\d+)")), "read_blocks": int(value(r"File system inputs:\s+(\d+)")),
    }
    if status == "failed":
        lines = [x.strip() for x in tail.splitlines() if x.strip()]
        wanted = [x for x in lines if re.search(r"what\(\)|[Ee]rror|abort|assert", x)] or lines[-1:]
        record["message"] = wanted[-1][:300] if wanted else ""
    return record


def reusable(path, sha, limit_s, limit_bytes, retry):
    if not path.exists():
        return None
    record = json.loads(path.read_text())
    if record["tool_sha256"] != sha or (retry and record["status"] != "ok"):
        return None
    if record["status"] == "timeout" and record["limit_s"] < limit_s:
        return None
    if record["status"] == "out of memory" and record["limit_gb"] < limit_bytes / GB * 0.99:
        return None
    return record


def plan_runs(args, data, tools):
    """(tool, threads, repeat) in the order of the runs: the tools alternate, so slow drifts hit all of them."""
    wanted = [t for t in tools if not t.missing and (not t.rgfa or "rgfa" in data["options"])]
    repeats = args.repeats or SET_DEFAULTS[data["set"]][0]
    runs = [(t, 1, r) for r in range(1, repeats + 1) for t in wanted]
    if args.threads > 1:
        runs += [(t, args.threads, r) for r in range(1, repeats + 1) for t in wanted if t.threads]
    return runs


def run_graph(args, graphs, data, tools, programs):
    gfa = graphs.gfa(data).resolve()
    folder = args.results / data["name"]
    folder.mkdir(parents=True, exist_ok=True)
    limit_s = 60 * (args.time_limit or SET_DEFAULTS[data["set"]][1])
    limit_bytes = args.mem_limit * GB
    mode = args.cache
    if mode == "auto":  # a file that takes much of the memory would be pushed out while a tool runs
        mode = "warm" if data["gfa_bytes"] < 0.25 * memory_bytes() else "cold"
    given_up = {}
    for tool, threads, repeat in plan_runs(args, data, tools):
        program = programs[tool.binary]
        base = folder / f"{tool.name}.t{threads}.r{repeat}"
        path = Path(f"{base}.json")
        record = reusable(path, program["sha256"], limit_s, limit_bytes, args.retry)
        if record is None:
            if (tool.name, threads) in given_up:
                continue
            if not graphs.ready(data):
                graphs.fetch(data)
            stats_file = folder / "graph.json"
            if not stats_file.exists():
                text = subprocess.run([str(args.gfa_tool), "stats", str(gfa)], capture_output=True, text=True,
                                      check=True).stdout.splitlines()
                stats = dict(zip(text[0].split("\t"), map(int, text[1].split("\t"))))
                write_json(stats_file, dict(stats, bytes=gfa.stat().st_size))
            # Only the output of the first repeat is kept.
            output = folder / f"{tool.name}.t{threads}.{'out' if repeat == 1 else 'again'}"
            command = tool.command(program["path"], str(gfa), str(output), threads)
            prepare_cache(gfa, mode)
            load = os.getloadavg()[0]
            started = datetime.datetime.now().isoformat(timespec="seconds")
            record = {"graph": data["name"], "tool": tool.name, "threads": threads, "repeat": repeat}
            record |= measure(command, base, str(output) if tool.stdout else None, threads, limit_s, limit_bytes,
                              args.cpus)
            record |= {
                "limit_s": limit_s, "limit_gb": round(args.mem_limit, 1), "cache": mode, "cpus": args.cpus or "all",
                "load_before": round(load, 1), "started": started, "host": platform.node(), "arch": platform.machine(),
                "tool_sha256": program["sha256"], "tool_version": program["version"], "tool_commit": program["commit"],
                "tool_build": program["build"],
                "command": shlex.join(command) + (f" > {output}" if tool.stdout else ""),
            }
            write_json(path, record)
            if repeat > 1:
                output.unlink(missing_ok=True)
                Path(f"{output}.tool.log").unlink(missing_ok=True)
            say(f"{data['name']}: {tool.name}, {threads} thread{'s' * (threads > 1)}, repeat {repeat}: "
                f"{record['status']}, {record['wall_s']:.1f} s, {record['max_rss_kb'] * 1024 / GB:.2f} GB"
                + (f" ({record['message']})" if record.get("message") else ""))
        if record["status"] != "ok":
            given_up[tool.name, threads] = record["status"]


# ---------------------------------------------------------------- comparison

def compare_graph(args, graphs, data):
    """Compare the outputs of the first repeats, of all tools and not only those selected this time."""
    folder = args.results / data["name"]
    pairs, done = folder / "pairs", folder / "comparison.json"

    def finished(tool, threads):
        record, output = folder / f"{tool.name}.t{threads}.r1.json", folder / f"{tool.name}.t{threads}.out"
        if output.exists() and record.exists() and json.loads(record.read_text())["status"] == "ok":
            return record, output
        return None

    def extract(tool, threads, output):
        say(f"{data['name']}: reading the bubbles of {tool.name}" + f" with {threads} threads" * (threads > 1))
        files = {name: pairs / f"{name}.t{threads}.tsv" for name in tool.sets}
        if not all(f.exists() and f.stat().st_mtime > output.stat().st_mtime for f in files.values()):
            compare_bubbles.extract(tool.fmt, output, list(files.values()), vg=args.vg)
        return files

    outputs = {tool: found[1] for tool in TOOLS if (found := finished(tool, 1))}
    parallel = {tool: found for tool in TOOLS if args.threads > 1 and tool in outputs
                and (found := finished(tool, args.threads))}
    if not outputs:
        return
    up_to_date = False
    if done.exists() and all(done.stat().st_mtime > f.stat().st_mtime for f in outputs.values()):
        old = json.loads(done.read_text())
        up_to_date = old.get("version") == compare_bubbles.VERSION \
            and set(old["sets"]) == {name for tool in outputs for name in tool.sets}
    if up_to_date and not parallel:
        return
    pairs.mkdir(parents=True, exist_ok=True)
    sets = {}
    for tool, output in outputs.items():
        if not up_to_date or tool in parallel:
            sets |= extract(tool, 1, output)
    for tool, (record, output) in parallel.items():
        files = extract(tool, args.threads, output)
        same = all(filecmp.cmp(f, sets[name], shallow=False) for name, f in files.items())
        write_json(record, dict(json.loads(record.read_text()), same_as_one_thread=same))
        if same:  # nothing new in it
            output.unlink()
            Path(f"{output}.tool.log").unlink(missing_ok=True)
        else:
            say(f"{data['name']}: {tool.name} gives other bubbles with {args.threads} threads; kept as {output}.different")
            output.rename(f"{output}.different")
        for f in files.values():
            f.unlink()
    if not up_to_date:
        say(f"{data['name']}: comparing {', '.join(sets)}")
        result, different = compare_bubbles.compare(sets)
        (folder / "differences.tsv").unlink(missing_ok=True)
        if different:
            graphs.fetch(data)
            described = subprocess.run([str(args.gfa_tool), "describe", str(graphs.gfa(data))], check=True, text=True,
                                       input="".join("\t".join(x) + "\n" for x in different),
                                       capture_output=True).stdout
            with open(folder / "differences.tsv", "w") as out:
                out.write("end1\tend2\tsides\tfound_by\tnodes\tbases\tkind\n" + described)
            compare_bubbles.count_kinds(result, described)
        write_json(done, result)
    shutil.rmtree(pairs)  # as large as the outputs, and quickly made again


# ---------------------------------------------------------------- SLURM

def write_slurm(args, datasets, tools, given):
    """One job per graph and tool, on a whole node each, and one that makes the tables."""
    folder = args.work / "slurm"
    folder.mkdir(parents=True, exist_ok=True)
    keep, skip = [], False
    for word in given:  # the user's own options, without those that each job sets itself
        if skip:
            skip = False
        elif word in ("--slurm", "--dry-run", "--clean"):
            pass
        elif word in ("--set", "--graph", "--tool", "--only", "--slurm-args", "--work"):
            skip = True
        elif not re.match(r"--(set|graph|tool|only|slurm-args|work)=", word):
            keep.append(word)
    base = [str(HERE / "run.sh"), "--work", str(args.work), *keep]
    submit = ["#!/usr/bin/env bash", "# Run on a login node: prepares tools and graphs there, then submits the jobs.",
              "set -euo pipefail",
              shlex.join(base + ["--only", "download", "--graph", ",".join(d["name"] for d in datasets)]), "jobs="]
    for data in datasets:
        for tool in tools:
            runs = [r for r in plan_runs(args, data, [tool])]
            if not runs:
                continue
            minutes = (args.time_limit or SET_DEFAULTS[data["set"]][1]) * len(runs) + 60
            name = f"{data['name']}.{tool.name}"
            command = base + ["--only", "run", "--graph", data["name"], "--tool", tool.name]
            (folder / f"{name}.sh").write_text(
                f"#!/usr/bin/env bash\n#SBATCH --job-name={name}\n#SBATCH --output={folder}/{name}.%j.log\n"
                f"#SBATCH --time={int(minutes)}\n#SBATCH --nodes=1\n#SBATCH --exclusive\n#SBATCH --mem=0\n"
                f"{shlex.join(command)}\n")
            submit.append(f"jobs=$jobs:$(sbatch --parsable {args.slurm_args} {shlex.quote(str(folder / name))}.sh)")
    names = ",".join(d["name"] for d in datasets)
    (folder / "tables.sh").write_text(
        f"#!/usr/bin/env bash\n#SBATCH --job-name=bubble-tables\n#SBATCH --output={folder}/tables.%j.log\n"
        f"#SBATCH --time=720\n#SBATCH --nodes=1\n#SBATCH --exclusive\n#SBATCH --mem=0\n"
        f"{shlex.join(base + ['--only', 'compare,tables', '--graph', names])}\n")
    submit.append(f"sbatch --dependency=afterany$jobs {args.slurm_args} {shlex.quote(str(folder / 'tables.sh'))}")
    path = folder / "submit.sh"
    path.write_text("\n".join(submit) + "\n")
    path.chmod(0o755)
    say(f"wrote {len(submit) - 6} job scripts; submit them with {path}")


# ---------------------------------------------------------------- main

def main():
    parser = argparse.ArgumentParser(prog="run.sh", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--set", default=None, help="small, medium, large, huge or extra; several with commas (default small)")
    parser.add_argument("--graph", default=None, help="only these graphs (names from datasets.tsv, with commas)")
    parser.add_argument("--tool", default=None, help="only these tools: " + ", ".join(t.name for t in TOOLS))
    parser.add_argument("--work", type=Path, default=HERE / "work", help="folder for the environment, tools and results")
    parser.add_argument("--graphs", type=Path, default=None, help="folder for the graphs (default: WORK/graphs)")
    parser.add_argument("--connections", type=int, default=8, help="parallel connections of a download (default 8)")
    parser.add_argument("--repeats", type=int, default=None, help="default 3 for small and medium, 1 for the others")
    parser.add_argument("--threads", type=int, default=8, help="threads of the second table; 1 leaves it out (default 8)")
    parser.add_argument("--time-limit", type=float, default=None, metavar="MIN",
                        help="per run; default 10 (small), 60 (medium), 480 (others) minutes")
    parser.add_argument("--mem-limit", type=float, default=None, metavar="GB", help="per run; default 95 %% of the memory")
    parser.add_argument("--cache", choices=("auto", "warm", "cold"), default="auto",
                        help="graph in the page cache before each run; auto: warm if it is below 25 %% of the memory")
    parser.add_argument("--cpus", default=None, help="cores to use, e.g. 0-7 (default: all, or the fastest kind)")
    parser.add_argument("--only", default=",".join(STEPS), help="steps to do, with commas (default: %(default)s)")
    parser.add_argument("--clean", action="store_true", help="delete each unpacked graph after its runs, keep the archive")
    parser.add_argument("--retry", action="store_true", help="repeat runs that failed or reached a limit")
    parser.add_argument("--force", action="store_true", help="start even if the disk looks too small")
    parser.add_argument("--slurm", action="store_true", help="write SLURM job scripts instead of running")
    parser.add_argument("--slurm-args", default="", help="extra sbatch options, e.g. '-p long -A account'")
    parser.add_argument("--note", default="", help="sentence added to every table caption, e.g. that times are preliminary")
    parser.add_argument("--dry-run", action="store_true", help="show the graphs, runs and disk space, then stop")
    args = parser.parse_args()

    args.work = args.work.resolve()
    args.graphs = (args.graphs or args.work / "graphs").resolve()
    args.results = args.work / "results"
    args.gfa_tool = args.work / "tools/gfa_tool"
    args.mem_limit = args.mem_limit or 0.95 * memory_bytes() / GB
    args.cpus = args.cpus or fastest_cpus()
    steps = args.only.split(",")
    if unknown := set(steps) - set(STEPS):
        parser.error(f"unknown step {', '.join(unknown)}")

    datasets = read_datasets()
    if args.graph:
        names = args.graph.split(",")
        if unknown := set(names) - {d["name"] for d in datasets}:
            parser.error(f"unknown graph {', '.join(unknown)}")
        datasets = [d for d in datasets if d["name"] in names and (not args.set or d["set"] in args.set.split(","))]
    else:
        wanted = (args.set or "small").split(",")
        if unknown := set(wanted) - set(SET_DEFAULTS):
            parser.error(f"unknown set {', '.join(unknown)}")
        datasets = [d for d in datasets if d["set"] in wanted]
    tools = [t for t in TOOLS if not args.tool or t.name in args.tool.split(",")]
    if not tools:
        parser.error("no such tool")

    graphs = Graphs(args)
    if args.slurm:
        write_slurm(args, datasets, tools, sys.argv[1:])
        return
    if "download" in steps or args.dry_run:
        check_disk(args, graphs, datasets)
    if args.dry_run:
        for data in datasets:
            print(f"{data['set']}\t{data['name']}\t{size_text(data['gfa_bytes'])}\t"
                  f"{len(plan_runs(args, data, tools))} runs")
        return
    # A plain kill, or a cancelled cluster job, also stops the tool that is running.
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("stopped"))
    args.results.mkdir(parents=True, exist_ok=True)
    programs = find_tools(args) if {"run", "compare"} & set(steps) else {}
    args.vg = programs.get("VG", {}).get("path")
    if "run" in steps:
        info = args.results / f"machine.{platform.node()}.json"
        write_json(info, dict(machine(args), tools=programs))
        for key, program in programs.items():
            if key in os.environ:
                say(f"using {key}={program['path']} from the environment")
        if args.cpus:
            say(f"using cores {args.cpus}")
    problems = []
    for data in datasets:
        try:
            if "download" in steps:
                graphs.fetch(data)
            if "run" in steps:
                run_graph(args, graphs, data, tools, programs)
            if "compare" in steps:
                compare_graph(args, graphs, data)
            if args.clean:
                graphs.drop(data)
        except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError) as error:
            say(f"{data['name']}: {error}")
            problems.append(data["name"])
    if "tables" in steps:
        make_tables.write_tables(args.results, args.work / "tables", read_datasets(), args.note)
        say(f"tables are in {args.work / 'tables'}")
    if problems:
        raise SystemExit(f"Not finished: {', '.join(problems)}. Start the same command again to continue.")


if __name__ == "__main__":
    main()
