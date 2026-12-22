#!/usr/bin/env bash
# Downloads every day of Bitcoin trades from FIRST to LAST (default 1 June to 21 December 2026, about 2.9 GB)
# from Binance's public archive, checks each file against Binance's checksum, and keeps it in data/.
# Safe to stop and run again: finished days are skipped. Four downloads run at once.
#   scripts/download_long.sh [first last]
set -euo pipefail
cd "$(dirname "$0")/.."
first=${1:-2026-06-01} last=${2:-2026-12-21}
base=${BINANCE_ARCHIVE:-https://data.binance.vision}/data/spot/daily/aggTrades/BTCUSDT
mkdir -p data
fetch() {
    local file=BTCUSDT-aggTrades-$1.zip
    [ -s "data/$file" ] && return 0
    for attempt in 1 2 3; do
        if curl -fsSL "$base/$file" -o "data/$file.part" && curl -fsSL "$base/$file.CHECKSUM" -o "data/$file.CHECKSUM" \
           && (cd data && sed "s/$file/$file.part/" "$file.CHECKSUM" | sha256sum -c --quiet -); then
            mv "data/$file.part" "data/$file"; rm -f "data/$file.CHECKSUM"; echo "$1 ok"; return 0
        fi
        echo "$1 failed, attempt $attempt"; rm -f "data/$file.part" "data/$file.CHECKSUM"; sleep $((attempt * 5))
    done
    return 1
}
export -f fetch; export base
d=$first; days=()
while [ "$(date -d "$d" +%s)" -le "$(date -d "$last" +%s)" ]; do days+=("$d"); d=$(date -d "$d + 1 day" +%F); done
printf '%s\n' "${days[@]}" | xargs -P 4 -I{} bash -c 'fetch {}'
echo "done: $(ls data/BTCUSDT-aggTrades-*.zip | wc -l) day files in data/"
