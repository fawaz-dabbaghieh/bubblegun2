# Benchmark

Runs BubbleGun2, BubbleGun, BubbleFinder, Billi, vg and gfatools on the same graphs, measures time and memory, compares the bubbles they find, and writes the tables. It needs Linux on x86-64 or ARM, conda (for example [Miniforge](https://conda-forge.org/download/)), and an internet connection.

```bash
./run.sh --set small                          # 15 graphs up to 105 MB
./run.sh --set medium                         # 5 graphs up to 2.5 GB
./run.sh --set large --graphs /big/disk       # whole-genome graphs
./run.sh --set small,medium,large --dry-run   # only show the graphs, runs and disk space
```

The first start creates a conda environment and builds the pinned tools in `work/`. After an interruption, start the same command again: finished downloads and runs are kept. `./run.sh --help` lists all options.

| Set | Graphs | Download | Disk for the graphs |
|---|---|---|---|
| small | published sets of BubbleFinder and Billi | 0.3 GB | 0.8 GB |
| medium | 1000GP chr22, *E. coli*, tomato chr2, mouse chr19, HPRC v1 PGGB chr22 | 2.7 GB | 1.5 GB |
| large | 1000GP chr1 and chr10, primates chr6, HPRC v1 minigraph, PGGB and PGGB chr1, HPRC v1.1 MC, HPRC v2 PGGB chr1 and v2.1 MC | 108 GB | 66 GB |
| huge | the HPRC graphs with their paths | the same files | 610 GB more |

The `P` and `W` lines are left out of the medium and large graphs. They make up as much as 95 % of the files and do not change the bubbles, but BubbleFinder `d-bubbles`, vg and BubbleGun load them: on the HPRC v1 PGGB graph, `d-bubbles` needs 19 GB without them and more than 108 GB with them. `--clean` keeps only one unpacked graph at a time. The results need more space, at most 100 GB for `large`; the start of every run compares the need with the free disk.

## Your own server

- `--work DIR` and `--graphs DIR` choose the folders. Use a fast local disk.
- `--time-limit MIN` and `--mem-limit GB` apply to every single run. The defaults are 8 hours for large graphs and 95 % of the memory, or of the share that a SLURM job or a cgroup allows.
- `--cpus 0-7` keeps all runs on these cores. By default, machines that mix fast and slow cores use only the fast ones, and all others leave the choice to the system.
- `BG2=/path/to/bubblegun_cpp ./run.sh ...` tests another build, `BG2_REF=branch` another version. The same works for `BF`, `BILLI`, `VG`, `GFATOOLS` and `BUBBLEGUN`. Runs are repeated when the program changed, so after an update of BubbleGun2 the same command, or the faster `--tool bubblegun2,bubblegun2-cyclic`, runs only BubbleGun2 again and compares it with the kept results.

## SLURM

`slurm.sh` is one script for the whole benchmark: a job array with one job for each large graph, and one for the small and medium graphs. Edit its header (partition, account, time, memory, cores) and the folder `WORK`, which all nodes have to see. Then, in this folder:

```bash
./slurm.sh prepare          # on a node with internet access: builds the tools, downloads the graphs
sbatch --array=0 slurm.sh   # a trial with the small and medium graphs
sbatch slurm.sh             # everything; submit it again after a time limit
./slurm.sh tables           # when the jobs have ended
```

- BubbleFinder is built for the processor it is built on. If the login node has another one than the compute nodes, start `prepare` on a compute node with internet access, or with `BF_NATIVE=OFF`.
- All jobs should run on the same kind of node (`--constraint`), alone on it (`--exclusive`).
- With at least 100 GB of memory, all graphs are in the page cache before each run, and the speed of the disk does not matter.

## What is measured

- The tools: BubbleGun2 as it is and with `--cyclic`, BubbleGun `bchains`, BubbleFinder `ultrabubbles` and `d-bubbles`, Billi `decompose -w`, `vg snarls`, and `gfatools bubble` for graphs made by minigraph.
- One tool at a time under GNU time: wall time, CPU time and peak memory. Small and medium graphs run 3 times with the tools alternating, and the tables show the fastest run. Large graphs run once.
- All tools read the same uncompressed GFA. Before each run the file is read completely, so it is in the page cache. If it is larger than a quarter of the memory it is instead removed from the cache, so that every run reads it from disk. The column `cache` in `results.tsv` tells which.
- The main comparison uses one thread. A second table shows 8 threads (`--threads N`) for the tools that can use them, and whether they still find the same bubbles is checked.
- BubbleFinder maps the GFA into memory, and these pages count for its peak memory although the system can drop them. `max_own_kb` and the brackets in the memory table give the memory without them, sampled every 0.01 to 0.1 s.
- A run that reaches the time or memory limit is stopped and shown as `TO` or `OOM`, one that ends with an error as `failed`; its message is in `summary.tsv`.
- All tools leave out trivial bubbles (a single link), and each writes its normal output to a file. BubbleGun and BubbleGun2 also write the nodes inside every bubble, the others only the ends.

Bubbles are compared by their two end nodes, and by the sides of these nodes where both tools report them (BubbleFinder, Billi, vg, and the bubbles that only `--cyclic` finds). BubbleGun2 without options is compared with every tool, and with `--cyclic` also with Billi's panbubbles and hairpins. `gfa_tool describe` then looks at what the differing bubbles contain (cycles, inversions, dead ends, links to the outside).

## Results

In `work/tables`: `results.tsv` (every run with its exact command), `summary.tsv`, `comparison.tsv`, and the tables `versions`, `graphs`, `time`, `memory`, `threads`, `counts`, `differences` and `cyclic` as `.md` and `.tex` (needs the LaTeX packages `booktabs` and `graphicx`). In `work/results`: the output and log of every tool, `machine.*.json` with the hardware and program versions, and `differences.tsv` for each graph with up to 1,000 differing bubbles for each combination of tools. The kinds in `comparison.tsv` are counted from these lists, the other numbers are complete.

## Differences from the BubbleFinder benchmark

The graphs of the small, medium and large sets, here without paths, include those of [BubbleFinder-experiments](https://github.com/algbio/BubbleFinder-experiments) except HPRC v2.0 MC, which was replaced by v2.1. The options are the same (`-j 1`, `-m 483183820800`) with these exceptions:

- BubbleFinder is built with `-march=native`, its own default. Their ultrabubble benchmark switched it off (`BF_NATIVE=OFF` does the same here).
- Billi runs with `-w`, as in their d-bubble benchmark, so that it does not spend time on printing alleles.
- vg runs with `-n`, which names the nodes as in the GFA, and like all tools without trivial bubbles.
- GBZ input is not tested, as only vg and BubbleFinder read it.
- BubbleGun2 is built with libdeflate, which only matters for bgzip files; the benchmark reads uncompressed ones.
- Newer versions of all tools, see `versions.sh` and `environment.yml`.

## Files

`run.sh` starts `setup.sh` (environment and tools, versions in `versions.sh` and `environment.yml`) and `bench.py` (downloads and runs); `slurm.sh` starts it on a cluster. `compare_bubbles.py` compares the bubbles and also works on its own, `make_tables.py` writes the tables, `gfa_tool.cpp` is a small helper, and `datasets.tsv` lists the graphs. `pytest test_benchmark.py` tests them.
