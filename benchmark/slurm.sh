#!/usr/bin/env bash
# The whole benchmark on a SLURM cluster. Edit the header and the two folders below, then, in this folder:
#   ./slurm.sh prepare           builds the tools and downloads the graphs (needs internet access)
#   sbatch --array=0 slurm.sh    a trial with the small and medium graphs
#   sbatch slurm.sh              everything; submit it again after a time limit, finished runs are kept
#   ./slurm.sh tables            writes the tables when the jobs have ended
# Without SLURM, ./slurm.sh runs everything on this machine, one graph after the other.
#
#SBATCH --job-name=bubbles
#SBATCH --array=0-9              # one job for each line of JOBS below
#SBATCH --time=2-00:00:00        # for one graph with all tools; a single run is stopped after 8 hours
#SBATCH --nodes=1
#SBATCH --exclusive              # nothing else on the node, so that the times can be trusted
#SBATCH --cpus-per-task=8
#SBATCH --hint=nomultithread
#SBATCH --mem=500G               # a tool that needs more is stopped and shown as OOM
#SBATCH --output=bubbles.%A_%a.log
# Remove one # to use these. All jobs should run on the same kind of node.
##SBATCH --partition=NAME
##SBATCH --account=NAME
##SBATCH --constraint=NAME
set -euo pipefail
# SLURM runs a copy of this script, but starts it in the folder where it was submitted.
[ -n "${SLURM_JOB_ID:-}" ] || cd "$(dirname "${BASH_SOURCE[0]}")"

WORK=${WORK:-$PWD/work}          # tools and results, up to 110 GB; every node has to see it
GRAPHS=${GRAPHS:-$WORK/graphs}   # 180 GB

JOBS=(
    "--set small,medium"
    "--graph Ultrabubble_dataset_chr10.cleaned.nopaths"
    "--graph Ultrabubble_dataset_chr1.cleaned.nopaths"
    "--graph primates_chr6.cleaned.nopaths"
    "--graph hprc-v1.0-minigraph-chm13"
    "--graph chr1.hprc-v1.0-pggb.nopaths"
    "--graph hprc-v2-pggb-chr1.nopaths"
    "--graph hprc-v1.1-mc-chm13.nopaths"
    "--graph hprc-v1.0-pggb.nopaths"
    "--graph hprc-v2.1-mc-chm13.nopaths"
)

run() { ./run.sh --work "$WORK" --graphs "$GRAPHS" "$@"; }

case ${1:-run} in
    prepare) run --only download --set small,medium,large ;;
    tables) run --only tables ;;
    run)
        for i in ${SLURM_ARRAY_TASK_ID:-${!JOBS[@]}}; do
            # shellcheck disable=SC2086
            run --only run,compare ${JOBS[i]}
        done
        ;;
    *) echo "usage: slurm.sh [prepare | run | tables]" >&2; exit 1 ;;
esac
