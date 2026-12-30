#!/usr/bin/env bash
# Benchmark of BubbleGun2 against other bubble finders. See README.md, or: ./run.sh --help
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WORK=$HERE/work
args=("$@")
for ((i = 0; i < ${#args[@]}; i++)); do
    case ${args[i]} in
        --work) WORK=${args[i + 1]:?--work needs a directory} ;;
        --work=*) WORK=${args[i]#--work=} ;;
        -h | --help) exec python3 "$HERE/bench.py" --help ;;
    esac
done
mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
bash "$HERE/setup.sh" "$WORK"
export PATH=$WORK/env/bin:$PATH
exec "$WORK/env/bin/python" "$HERE/bench.py" "$@" --work "$WORK"
