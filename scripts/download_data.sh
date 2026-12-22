#!/usr/bin/env bash
# Downloads five days of Bitcoin trades from Binance's public archive (about 115 MB) and checks them.
# Keeps each day's file in data/ for the replay, and the quietest two hours of each day as data/quiet-*.csv
# for the calibration. Run it after building.
set -euo pipefail
cd "$(dirname "$0")/.."
base=${BINANCE_ARCHIVE:-https://data.binance.vision}/data/spot/daily/aggTrades/BTCUSDT
mkdir -p data
for date in 2026-12-14 2026-12-15 2026-12-16 2026-12-17 2026-12-18; do
    out=data/quiet-$date.csv
    file=BTCUSDT-aggTrades-$date.zip
    if [ ! -s "data/$file" ]; then
        echo "downloading $date"
        curl -fsSL "$base/$file" -o "data/$file.part"
        curl -fsSL "$base/$file.CHECKSUM" -o "data/$file.CHECKSUM"
        mv "data/$file.part" "data/$file"
        (cd data && sha256sum -c --quiet "$file.CHECKSUM") || { rm "data/$file"; exit 1; }
        rm "data/$file.CHECKSUM"
    fi
    if [ ! -s "$out" ]; then
        if command -v unzip > /dev/null; then unzip -p "data/$file"
        else python3 -c 'import sys, zipfile, shutil; z = zipfile.ZipFile(sys.argv[1]); shutil.copyfileobj(z.open(z.namelist()[0]), sys.stdout.buffer)' "data/$file"
        fi | ./build/extract_quiet_hours > "$out.part"
        mv "$out.part" "$out"
    fi
done
