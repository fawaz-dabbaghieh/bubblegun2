"""Tests of the benchmark itself: pytest test_benchmark.py (needs a C++ compiler and GNU time)."""
import hashlib
import http.server
import json
import os
import re
import subprocess
import sys
import threading
import types
from pathlib import Path

import pytest

import bench
import compare_bubbles

HERE = Path(__file__).resolve().parent


@pytest.fixture(scope="session")
def gfa_tool(tmp_path_factory):
    program = tmp_path_factory.mktemp("bin") / "gfa_tool"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-o", program,
                    HERE / "gfa_tool.cpp"], check=True)
    return program


def extract(folder, name, fmt, text, extra=()):
    source = folder / f"{name}.out"
    source.write_text(text)
    files = [folder / f"{n}.tsv" for n in (name, *extra)]
    compare_bubbles.extract(fmt, source, files)
    return dict(zip((name, *extra), files))


def test_all_formats_name_the_same_bubble(tmp_path):
    # 1+ .. 4+ around 2 and 3, and 9- .. 7+ read against the direction of the graph
    sets = extract(tmp_path, "bubblegun2", "bubblegun",
                   '{"1": {"chain_id":1,"ends":["7","1"],"bubbles":[{"type":"simple","id":1,"ends":["4","1"],"inside":["2","3"]},\n'
                   '{"type":"super","id":2,"ends":["9","7"],"inside":["8"]}]}}')
    sets |= extract(tmp_path, "bf-ultra", "bubblefinder", "2\n4- 1+\n7+ 9-\n")
    sets |= extract(tmp_path, "billi", "billi", "CC\tBB\nBB\t0\t1\t-1\t>1\t>4\t-1\nBB\t1\t1\t-1\t<9\t<7\t-1\n"
                    "HP\t0\t<5\t>5\t-1\n", ["billi-hairpin"])
    result, different = compare_bubbles.compare(sets)
    assert {n: s["end_pairs"] for n, s in result["sets"].items()} == \
        {"bubblegun2": 2, "bf-ultra": 2, "billi": 2, "billi-hairpin": 1}
    assert result["sets"]["billi"]["only_this"] == result["sets"]["billi"]["only_reference"] == 0
    assert result["with_sides"]["bf-ultra billi"] == {"shared": 2, "only bf-ultra": 0, "only billi": 0}
    assert different == [["5", "5", "--", "billi-hairpin"]]


def test_same_nodes_with_other_sides_differ(tmp_path):
    sets = extract(tmp_path, "bubblegun2", "bubblegun", '{"ends":["a","b"],"inside":["x"]}')
    sets |= extract(tmp_path, "bf-ultra", "bubblefinder", "1\na+ b-\n")
    sets |= extract(tmp_path, "bf-dbub", "bubblefinder", "2\na+ b-\nb+ a-\n")
    result, different = compare_bubbles.compare(sets)
    assert result["sets"]["bf-dbub"] == {"bubbles": 2, "end_pairs": 1, "shared": 1, "only_reference": 0, "only_this": 0}
    assert result["with_sides"]["bf-ultra bf-dbub"] == {"shared": 1, "only bf-ultra": 0, "only bf-dbub": 1}
    assert different == [["a", "b", "-+", "bubblegun2,bf-dbub"]]


def test_cyclic_bubbles_and_hairpins(tmp_path):
    text = ('{"1": {"chain_id":1,"ends":[],"bubbles":['
            '{"type":"simple","id":1,"ends":["1","4"],"inside":["2","3"]},'
            '{"type":"complex","id":2,"cycle":true,"inversion":false,"walk_ends":["<9","<7"],"ends":["9","7"],"inside":["8"]},'
            '{"type":"complex","id":3,"cycle":true,"inversion":false,"walk_ends":[">5",">6"],"ends":["5","6"],"inside":["x"]},'
            '{"type":"hairpin","id":4,"cycle":false,"inversion":true,"walk_ends":[">12","<12"],"ends":["12","12"],"inside":[]}]}}')
    sets = extract(tmp_path, "bubblegun2", "bubblegun", '{"ends":["1","4"],"inside":["2","3"]}')
    sets |= extract(tmp_path, "bubblegun2-cyclic", "bubblegun", text, ["bubblegun2-hairpin"])
    sets |= extract(tmp_path, "billi", "billi", "BB\t0\t1\t-1\t>1\t>4\t-1\nBB\t1\t1\t-1\t<9\t<7\t-1\n"
                    "BB\t2\t1\t-1\t>5\t<6\t-1\nHP\t0\t>12\t<12\t-1\n", ["billi-hairpin"])
    result, different = compare_bubbles.compare(sets)
    assert result["sets"]["bubblegun2-cyclic"]["only_this"] == result["sets"]["billi"]["only_this"] == 2
    assert result["also"] == {
        "bubblegun2-cyclic billi": {"shared": 2, "only_first": 1, "only_second": 1},  # 5 and 6 with other sides
        "bubblegun2-hairpin billi-hairpin": {"shared": 1, "only_first": 0, "only_second": 0}}
    assert ["12", "12", "++", "bubblegun2-hairpin,billi-hairpin"] in different and len(different) == 4


def test_long_json_is_read_in_blocks(tmp_path):
    inside = json.dumps([str(i) for i in range(30)])
    text = "".join(f'{{"ends": ["{i}", "{i + 1}"], "inside": {inside}}},\n' for i in range(100000))
    assert len(text) > 2 << 23
    sets = extract(tmp_path, "bubblegun2", "bubblegun", text)
    assert compare_bubbles.compare(sets)[0]["sets"]["bubblegun2"]["bubbles"] == 100000


def test_truncated_result_is_an_error(tmp_path):
    with pytest.raises(ValueError):
        extract(tmp_path, "bf-ultra", "bubblefinder", "3\na+ b-\n")


GRAPH = """H\tVN:Z:1.0
S\t1\tAA
S\t2\tC
S\t3\tGGG
S\t4\tA
S\t5\tT
S\t6\tT
S\t7\tT
S\t8\t*\tLN:i:7
P\tx\t1+,2+,4+\t*
L\t1\t+\t2\t+\t0M
L\t1\t+\t3\t+\t0M
L\t2\t+\t4\t+\t0M
L\t3\t+\t4\t+\t0M
L\t4\t+\t5\t+\t0M
L\t5\t-\t4\t-\t0M
L\t5\t+\t5\t+\t0M
L\t5\t+\t6\t+\t0M
L\t6\t+\t7\t+\t0M
L\t7\t+\t7\t-\t0M
W\ts\t1\tc\t0\t5\t>1>3>4
"""


def test_gfa_tool(gfa_tool, tmp_path):
    graph = tmp_path / "graph.gfa"
    graph.write_text(GRAPH)
    lines = subprocess.run([gfa_tool, "stats", graph], capture_output=True, text=True, check=True).stdout.splitlines()
    assert dict(zip(lines[0].split(), map(int, lines[1].split()))) == \
        {"nodes": 8, "links": 9, "bases": 17, "paths": 2, "components": 2, "tips": 3}
    pairs = "1\t4\t+-\tA\n4\t1\t..\tB\n4\t6\t+-\tC\n6\t6\t++\tD\n1\t2\t+-\tE\n2\t4\t+-\tF\n"
    text = subprocess.run([gfa_tool, "describe", graph], input=pairs, capture_output=True, text=True, check=True).stdout
    assert [x.split("\t")[3:] for x in text.splitlines()] == [
        ["A", "2", "4", "acyclic"], ["B", "2", "4", "acyclic"], ["C", "1", "1", "cycle"],
        ["D", "1", "1", "one end"], ["E", "5", "7", "cycle+inversion+link to outside"],
        ["F", "2", "5", "dead end+link to outside"]]
    stripped = subprocess.run([gfa_tool, "strip"], input=GRAPH, capture_output=True, text=True, check=True).stdout
    assert stripped == re.sub(r"[PW]\t.*\n", "", GRAPH)


@pytest.mark.parametrize("code, limit_s, limit_gb, status", [
    ("print('fine')", 20, 1, "ok"),
    ("import time; time.sleep(30)", 0.5, 1, "timeout"),
    ("import time; x = b'1' * 400_000_000; time.sleep(30)", 20, 0.3, "out of memory"),
    ("raise MemoryError", 20, 1, "out of memory"),
    ("raise ValueError('bad graph')", 20, 1, "failed"),
])
def test_measure(tmp_path, code, limit_s, limit_gb, status):
    record = bench.measure([sys.executable, "-c", code], tmp_path / "run", None, 1, limit_s, limit_gb * 1e9, None)
    assert record["status"] == status
    assert record["max_rss_kb"] > 1000 and record["wall_s"] < 10
    assert "bad graph" in record.get("message", "bad graph")


def test_download_continues(tmp_path):
    content = os.urandom(40 << 20)
    asked = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            first, last = map(int, re.match(r"bytes=(\d+)-(\d+)", self.headers["Range"]).groups())
            asked.append(first)
            self.send_response(206)
            self.send_header("Content-Range", f"bytes {first}-{last}/{len(content)}")
            self.send_header("Content-Length", str(last + 1 - first))
            self.end_headers()
            # The first answer breaks off half way.
            self.wfile.write(content[first:last + 1] if len(asked) > 1 else content[first:(first + last) // 2])

        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url, path = f"http://127.0.0.1:{server.server_port}/graph.gfa", tmp_path / "graph.gfa.part"
    bench.download(url, path, len(content), 2)
    assert path.read_bytes() == content and len(asked) == 4
    (tmp_path / "graph.gfa.part.done").write_text("0\n2\n")
    asked[:] = [0]
    bench.download(url, path, len(content), 2)
    assert path.read_bytes() == content and asked == [0, 16 << 20]

    graphs = bench.Graphs(types.SimpleNamespace(graphs=tmp_path))
    assert graphs.checksum(path, "md5:" + hashlib.md5(content).hexdigest())
    parts = [hashlib.md5(content[i:i + (8 << 20)]).digest() for i in range(0, len(content), 8 << 20)]
    assert graphs.checksum(path, f"etag:{hashlib.md5(b''.join(parts)).hexdigest()}-5")
    assert not graphs.checksum(path, f"etag:{'0' * 32}-5")


@pytest.mark.parametrize("pack, name", [(["gzip", "-c"], "graph.gfa.gz"), (["zstd", "-cq"], "graph.gfa.zst")])
def test_unpack(gfa_tool, tmp_path, pack, name):
    (tmp_path / "large").mkdir()
    archive = tmp_path / "large" / name
    archive.write_bytes(subprocess.run(pack, input=GRAPH.encode(), capture_output=True, check=True).stdout)
    data = {"name": "graph", "set": "large", "archive_set": "large", "url": f"https://example.org/{name}",
            "bytes": archive.stat().st_size, "checksum": "md5:" + hashlib.md5(archive.read_bytes()).hexdigest(),
            "gfa_bytes": 1000, "options": set()}
    graphs = bench.Graphs(types.SimpleNamespace(graphs=tmp_path, gfa_tool=gfa_tool, connections=1))
    no_paths = dict(data, name="graph.nopaths", set="huge", options={"nopaths"})
    assert graphs.missing_bytes(data) == (0, 1000)
    for one in (data, no_paths):
        graphs.fetch(one)
        assert graphs.ready(one)
    assert graphs.gfa(data).read_text() == GRAPH
    assert graphs.gfa(no_paths).read_text() == re.sub(r"[PW]\t.*\n", "", GRAPH)
    graphs.drop(data)
    assert not graphs.ready(data) and archive.exists()
    with pytest.raises(RuntimeError, match="checksum"):
        graphs.fetch(dict(data, checksum="md5:" + "0" * 32))


def test_unpack_without_paths_from_a_plain_file(gfa_tool, tmp_path):
    data = {"name": "graph.nopaths", "set": "medium", "archive_set": "medium", "url": "https://example.org/graph.gfa/content",
            "bytes": len(GRAPH), "checksum": "md5:" + hashlib.md5(GRAPH.encode()).hexdigest(), "gfa_bytes": 1000,
            "options": {"nopaths"}}
    graphs = bench.Graphs(types.SimpleNamespace(graphs=tmp_path, gfa_tool=gfa_tool, connections=1))
    assert graphs.archive(data) == tmp_path / "medium/graph.gfa" != graphs.gfa(data)
    (tmp_path / "medium").mkdir()
    graphs.archive(data).write_text(GRAPH)
    graphs.fetch(data)
    assert graphs.gfa(data).read_text() == re.sub(r"[PW]\t.*\n", "", GRAPH)
    assert graphs.archive(data).read_text() == GRAPH


def test_allowed_memory(tmp_path):
    whole, none = bench.memory_bytes(), tmp_path / "none"
    assert bench.allowed_memory({}, tmp_path, none) == whole
    assert bench.allowed_memory({"SLURM_MEM_PER_NODE": "2048"}, tmp_path, none) == 2 << 30
    assert bench.allowed_memory({"SLURM_MEM_PER_NODE": "0"}, tmp_path, none) == whole  # --mem=0 is the whole node
    assert bench.allowed_memory({"SLURM_MEM_PER_CPU": "512", "SLURM_CPUS_ON_NODE": "8"}, tmp_path, none) == 4 << 30
    own = tmp_path / "cgroup"
    (tmp_path / "job/step").mkdir(parents=True)
    (tmp_path / "job/memory.max").write_text(f"{1 << 30}\n")
    (tmp_path / "job/step/memory.max").write_text("max\n")
    own.write_text("0::/job/step\n")
    assert bench.allowed_memory({}, tmp_path, own) == 1 << 30
    (tmp_path / "memory/job").mkdir(parents=True)
    (tmp_path / "memory/job/memory.limit_in_bytes").write_text(f"{1 << 29}\n")
    own.write_text("5:memory:/job\n3:cpuset:/job\n")
    assert bench.allowed_memory({}, tmp_path, own) == 1 << 29


def test_slurm_script_covers_the_large_graphs():
    text = (HERE / "slurm.sh").read_text()
    jobs = re.findall(r'^    "(--.*)"$', text, re.M)
    graphs = [job.split()[1] for job in jobs if job.startswith("--graph")]
    assert sorted(graphs) == sorted(d["name"] for d in bench.read_datasets() if d["set"] == "large")
    assert re.search(r"--array=0-(\d+)", text)[1] == str(len(jobs) - 1)
