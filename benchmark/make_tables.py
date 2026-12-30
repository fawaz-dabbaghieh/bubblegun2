#!/usr/bin/env python3
"""Write the results as TSV, Markdown and LaTeX (booktabs) tables. Called by bench.py."""
import csv
import json
import re
import statistics
from collections import defaultdict

LABELS = {"bubblegun2": "BubbleGun2", "bubblegun2-cyclic": "BubbleGun2 --cyclic", "bf-ultra": "BubbleFinder ultrabubbles", "bf-dbub": "BubbleFinder d-bubbles",
          "billi": "Billi", "vg": "vg snarls", "bubblegun": "BubbleGun", "gfatools": "gfatools"}
SETS = {"bubblegun2": "BubbleGun2", "bubblegun": "BubbleGun", "bf-ultra": "BubbleFinder ultrabubbles",
        "vg-ultra": "vg ultrabubbles", "bubblegun2-cyclic": "BubbleGun2 --cyclic", "bf-dbub": "BubbleFinder d-bubbles", "billi": "Billi panbubbles",
        "bubblegun2-hairpin": "BubbleGun2 hairpins", "billi-hairpin": "Billi hairpins", "vg-other": "vg other snarls", "gfatools": "gfatools"}
STATUS = {"timeout": "TO", "out of memory": "OOM", "failed": "failed"}
GB = 1e9


class Bold(str):
    pass


def duration(seconds):
    if seconds < 60:
        return f"{seconds:.2f} s" if seconds < 10 else f"{seconds:.1f} s"
    seconds = round(seconds)
    if seconds < 3600:
        return f"{seconds // 60}:{seconds % 60:02d}"
    return f"{seconds // 3600}:{seconds // 60 % 60:02d}:{seconds % 60:02d}"


def gigabytes(kb):
    value = kb * 1024 / GB
    return f"{value:.2f}" if value < 10 else f"{value:.1f}"


def memory(run):
    text = gigabytes(run["max_rss_kb"])
    own = gigabytes(run["max_own_kb"])
    mapped = run["max_rss_kb"] - run["max_own_kb"]
    return f"{text} ({own})" if mapped > 0.1 * run["max_rss_kb"] and mapped > 1e5 and run["wall_s"] >= 1 else text


def escape(text):
    for a, b in (("\\", r"\textbackslash{}"), ("%", r"\%"), ("_", r"\_"), ("&", r"\&"), ("#", r"\#")):
        text = text.replace(a, b)
    return text.replace("--", "-{}-")  # not a dash


def write_table(folder, name, caption, header, rows, groups=None):
    """groups: [(title, number of columns)] for a second header line above the columns after the first."""
    top = [""] + [t if i == 0 else "" for t, n in groups for i in range(n)] if groups else None
    lines = [f"**{caption}**", ""]
    flat = [f"{t} {h}".strip() for t, h in zip([""] + [t for t, n in groups for _ in range(n)], header)] if groups else header
    lines += ["| " + " | ".join(flat) + " |", "|" + "|".join(["---"] + ["---:"] * (len(header) - 1)) + "|"]
    lines += ["| " + " | ".join(f"**{c}**" if isinstance(c, Bold) else str(c) for c in row) + " |" for row in rows]
    (folder / f"{name}.md").write_text("\n".join(lines) + "\n")

    tex = [r"\begin{table}[ht]", r"\centering", rf"\caption{{{escape(caption)}}}", rf"\label{{tab:{name}}}",
           r"\resizebox{\linewidth}{!}{%", rf"\begin{{tabular}}{{l{'r' * (len(header) - 1)}}}", r"\toprule"]
    if top:
        tex.append(" & " + " & ".join(rf"\multicolumn{{{n}}}{{c}}{{{escape(t)}}}" for t, n in groups) + r" \\")
        column = 2
        rules = []
        for _, n in groups:
            rules.append(rf"\cmidrule(lr){{{column}-{column + n - 1}}}")
            column += n
        tex.append("".join(rules))
    # Long names take two lines, so that the table does not have to shrink as much.
    names = [r"\shortstack[r]{%s\\%s}" % tuple(map(escape, h.split(" ", 1))) if len(h) > 12 and " " in h else escape(h)
             for h in header]
    tex += [" & ".join(names) + r" \\", r"\midrule"]
    tex += [" & ".join(rf"\textbf{{{escape(c)}}}" if isinstance(c, Bold) else escape(str(c)) for c in row) + r" \\"
            for row in rows]
    tex += [r"\bottomrule", r"\end{tabular}}", r"\end{table}"]
    (folder / f"{name}.tex").write_text("\n".join(tex) + "\n")


def write_tsv(path, rows):
    keys = list(dict.fromkeys(k for row in rows for k in row))
    with open(path, "w", newline="") as handle:
        writer = csv.DictWriter(handle, keys, delimiter="\t", lineterminator="\n", restval="")
        writer.writeheader()
        writer.writerows(rows)


def kinds_text(kinds):
    return "; ".join(f"{kind}: {n}" for kind, n in kinds.items())


def mark_best(values, texts):
    """Bold for the smallest value of a row; only among at least two finished tools."""
    known = [v for v in values if v is not None]
    return [Bold(t) if len(known) > 1 and v == min(known) else t for v, t in zip(values, texts)]


def write_tables(results, folder, datasets, note=""):
    folder.mkdir(parents=True, exist_ok=True)
    note = f" {note.strip()}" if note.strip() else ""
    runs = [json.loads(p.read_text()) for p in sorted(results.glob("*/*.t*.r*.json"))]
    order = {d["name"]: i for i, d in enumerate(datasets)}
    label = {d["name"]: d["label"] for d in datasets}
    runs = [r for r in runs if r["graph"] in order]
    # After an update of a tool, results of its old version can be left over.
    newest = {}
    for r in runs:
        key = r["graph"], r["tool"], r["threads"]
        newest[key] = max(newest.get(key, r), r, key=lambda x: x["started"])
    runs = [r for r in runs if r["tool_sha256"] == newest[r["graph"], r["tool"], r["threads"]]["tool_sha256"]]
    runs.sort(key=lambda r: (order[r["graph"]], list(LABELS).index(r["tool"]), r["threads"], r["repeat"]))
    if not runs:
        return
    write_tsv(folder / "results.tsv", runs)

    # The fastest repeat stands for a tool; if any repeat did not finish, that is reported instead.
    best = {}
    summary = []
    grouped = defaultdict(list)
    for run in runs:
        grouped[run["graph"], run["tool"], run["threads"]].append(run)
    for key, group in grouped.items():
        bad = [r for r in group if r["status"] != "ok"]
        best[key] = bad[0] if bad else min(group, key=lambda r: r["wall_s"])
        times = [r["wall_s"] for r in group]
        summary.append({"graph": key[0], "tool": key[1], "threads": key[2], "status": best[key]["status"],
                        "repeats": len(group), "wall_s_min": min(times), "wall_s_median": statistics.median(times),
                        "wall_s_max": max(times), "cpu_s_min": round(min(r["user_s"] + r["sys_s"] for r in group), 2),
                        "max_rss_gb": round(max(r["max_rss_kb"] for r in group) * 1024 / GB, 3),
                        "max_own_gb": round(max(r["max_own_kb"] for r in group) * 1024 / GB, 3),
                        "same_as_one_thread": group[0].get("same_as_one_thread", ""),
                        "message": best[key].get("message", "")})
    write_tsv(folder / "summary.tsv", summary)

    versions = {}
    for r in runs:
        number = re.search(r"\d+(\.\d+)+\S*", r["tool_version"])
        build = "" if r.get("tool_build", "").startswith("env=") else r.get("tool_build", "")
        row = versions.setdefault((LABELS[r["tool"]].split()[0], r["tool_sha256"]),
                                  [number[0] if number else "–", r["tool_commit"] or "–", ""])
        row[2] = row[2] or build
    order_tools = [label.split()[0] for label in LABELS.values()]
    rows = [[tool, *row, sha[:12]] for (tool, sha), row in
            sorted(versions.items(), key=lambda x: order_tools.index(x[0][0]))]
    write_table(folder, "versions", "Programs. The last column is the start of the SHA-256 checksum of the program.",
                ["Tool", "Version", "Commit", "Build option", "Checksum"], rows)

    graphs = sorted({r["graph"] for r in runs}, key=order.get)
    tools = [t for t in LABELS if any(r["tool"] == t for r in runs)]
    repeats = max(r["repeat"] for r in runs)
    limits = sorted({round(r["limit_s"] / 60) for r in runs})
    limit_text = (f"TO: stopped after {' or '.join(map(str, limits))} min; OOM: out of memory; failed: stopped with an "
                  "error; –: not run.")

    rows = []
    for name in graphs:
        info_file = results / name / "graph.json"
        if not info_file.exists():
            continue
        info = json.loads(info_file.read_text())
        kind = next(d["type"] for d in datasets if d["name"] == name)
        size = info["bytes"]
        rows.append([label[name], kind, *(f"{info[k]:,}" for k in ("nodes", "links")), f"{info['bases'] / 1e6:,.1f}",
                     f"{info['paths']:,}", f"{size / GB:,.2f}"])
    write_table(folder, "graphs", "Graphs. Links are counted once also where a file lists both directions." ,
                ["Graph", "Type", "Nodes", "Links", "Mbp", "Paths", "GFA (GB)"], rows)

    def cells(threads, columns, value, text):
        rows = []
        for name in graphs:
            values, texts = [], []
            for tool in columns:
                run = best.get((name, tool, threads))
                ok = run is not None and run["status"] == "ok"
                values.append(value(run) if ok else None)
                texts.append(text(run) if ok else "–" if run is None else STATUS[run["status"]])
            rows.append([label[name]] + mark_best(values, texts))
        return rows

    fastest = f"fastest of {repeats} runs" if repeats > 1 else "one run"
    write_table(folder, "time", f"Wall-clock time with one thread ({fastest}). {limit_text}{note}",
                ["Graph"] + [LABELS[t] for t in tools],
                cells(1, tools, lambda r: r["wall_s"], lambda r: duration(r["wall_s"])))
    write_table(folder, "memory", "Peak memory in GB with one thread. In brackets: without the pages of the input file "
                f"that the tool maps into memory, where this is clearly less. {limit_text}{note}",
                ["Graph"] + [LABELS[t] for t in tools], cells(1, tools, lambda r: r["max_rss_kb"], memory))

    many = max((r["threads"] for r in runs), default=1)
    parallel = [t for t in tools if any(r["tool"] == t and r["threads"] == many for r in runs)]
    if many > 1 and parallel:
        rows = []
        for name in graphs:
            row = [label[name]]
            for tool in parallel:
                one, more = best.get((name, tool, 1)), best.get((name, tool, many))
                for run, text in ((one, lambda r: duration(r["wall_s"])), (more, lambda r: duration(r["wall_s"])),
                                  (more, memory)):
                    row.append("–" if run is None else text(run) if run["status"] == "ok" else STATUS[run["status"]])
            rows.append(row)
        write_table(folder, "threads", f"Time with 1 and {many} threads, and peak memory in GB with {many} threads, for the "
                    f"tools that can use several ({fastest}). {limit_text}{note}",
                    ["Graph"] + ["1", str(many), "GB"] * len(parallel), rows, [(LABELS[t], 3) for t in parallel])

    compared = {n: json.loads((results / n / "comparison.json").read_text()) for n in graphs
                if (results / n / "comparison.json").exists()}
    names = [s for s in SETS if any(s in c["sets"] for c in compared.values())]
    if not compared:
        return
    rows, detail = [], []
    for graph, result in compared.items():
        rows.append([label[graph]] + [f"{result['sets'][s]['end_pairs']:,}" if s in result["sets"] else "–" for s in names])
        for s, row in result["sets"].items():
            plain = {k: kinds_text(v) if isinstance(v, dict) else v for k, v in row.items()}
            detail.append({"graph": graph, "set": s, "reference": result["reference"], **plain})
        for pair, row in result["also"].items():
            first, second = pair.split()
            detail.append({"graph": graph, "set": second, "reference": first, "shared": row["shared"],
                           "only_reference": row["only_first"], "only_this": row["only_second"],
                           "only_this_kinds": kinds_text(row.get("only_second_kinds", {})),
                           "only_reference_kinds": kinds_text(row.get("only_first_kinds", {}))})
    write_tsv(folder / "comparison.tsv", detail)
    write_table(folder, "counts", "Number of bubbles with at least one node inside, counted as distinct pairs of end "
                "nodes. –: no result, see the table of times.", ["Graph"] + [SETS[s] for s in names], rows)
    others = [s for s in names if s not in ("bubblegun2", "bubblegun2-cyclic", "bubblegun2-hairpin", "vg-other", "gfatools")]
    rows = []
    for graph, result in compared.items():
        if result["reference"] != "bubblegun2":
            continue
        row = [label[graph]]
        for s in others:
            r = result["sets"].get(s)
            if r is None:
                row.append("–")
            elif s == "billi-hairpin":
                row.append(f"+{r['only_this']:,}")
            else:
                row.append(f"+{r['only_this']:,} / -{r['only_reference']:,}"
                           if r["only_this"] or r["only_reference"] else "same")
        rows.append(row)
    write_table(folder, "differences", "Bubbles of the other tools compared with BubbleGun2, as pairs of end nodes: "
                "+ found only by the other tool, - found only by BubbleGun2.", ["Graph"] + [SETS[s] for s in others], rows)

    rows = []
    for graph, result in compared.items():
        both = [result["also"].get(p) for p in ("bubblegun2-cyclic billi", "bubblegun2-hairpin billi-hairpin")]
        if both[0] is None:
            continue
        row = [label[graph]]
        for r in both:
            row += [f"{r[k]:,}" for k in ("shared", "only_first", "only_second")] if r else ["–"] * 3
        rows.append(row)
    if rows:
        write_table(folder, "cyclic", "BubbleGun2 with --cyclic compared with Billi. Bubbles are equal if their end nodes "
                    "are the same, and also the sides of the end nodes where both tools report them.",
                    ["Graph"] + ["Both", "only BubbleGun2", "only Billi"] * 2, rows,
                    [("Bubbles with two ends", 3), ("Hairpins", 3)])
