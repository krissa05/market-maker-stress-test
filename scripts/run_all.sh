#!/usr/bin/env bash
# Rebuilds everything: program, tests, data, results, charts, animation and paper. A few minutes.
# Quick look instead: ./scripts/run_all.sh 500       (500 sessions per experiment, so noisier numbers)
# With LONG=1 it also downloads six months of trades (about 2.9 GB) and runs the walk-forward replay
# (about half an hour on 8 cores).
set -euo pipefail
cd "$(dirname "$0")/.."
sessions=${1:-10000}

cmake -S . -B build
cmake --build build -j"$(nproc)"
ctest --test-dir build -j"$(nproc)" --output-on-failure

if bash scripts/download_data.sh; then
    ./build/calibrate results data/quiet-*.csv
    ./build/replay --tune 2 data/BTCUSDT-aggTrades-2026-12-1[4-8].zip
    if [ "${LONG:-0}" = 1 ] && bash scripts/download_long.sh 2026-06-01 2026-12-21; then
        ./build/replay_long --tune 14 --test 7 $(ls data/BTCUSDT-aggTrades-2026-*.zip | sort)
    fi
else
    echo "Could not download the Binance data. Using the saved fit in results/calibration.csv."
fi
./build/experiments results "$sessions" | tee results/summary.txt
./build/make_charts results
./build/animate results/book.gif

if command -v pdflatex >/dev/null && command -v rsvg-convert >/dev/null; then
    for chart in results/charts/*.svg; do rsvg-convert -f pdf -o "${chart%.svg}.pdf" "$chart"; done
    (cd paper && pdflatex -interaction=nonstopmode -halt-on-error paper.tex >/dev/null && pdflatex -interaction=nonstopmode -halt-on-error paper.tex >/dev/null)
    echo "wrote paper/paper.pdf"
else
    echo "Skipping the paper: it needs pdflatex and rsvg-convert (sudo apt install texlive-latex-recommended texlive-fonts-recommended librsvg2-bin)."
fi
