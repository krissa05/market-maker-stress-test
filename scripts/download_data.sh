#!/usr/bin/env bash
# Downloads five days of Bitcoin trades from Binance's public archive (about 115 MB), checks them, and keeps
# only the quietest two hours of each day in data/. Run it after building.
set -euo pipefail
cd "$(dirname "$0")/.."
base=${BINANCE_ARCHIVE:-https://data.binance.vision}/data/spot/daily/aggTrades/BTCUSDT
mkdir -p data
for date in 2026-12-14 2026-12-15 2026-12-16 2026-12-17 2026-12-18; do
    out=data/quiet-$date.csv
    [ -s "$out" ] && continue
    file=BTCUSDT-aggTrades-$date.zip
    echo "downloading $date"
    curl -fsSL "$base/$file" -o "data/$file"
    curl -fsSL "$base/$file.CHECKSUM" -o "data/$file.CHECKSUM"
    (cd data && sha256sum -c --quiet "$file.CHECKSUM")
    unzip -p "data/$file" | ./build/extract_quiet_hours > "$out.part"
    mv "$out.part" "$out"
    rm "data/$file" "data/$file.CHECKSUM"
done
