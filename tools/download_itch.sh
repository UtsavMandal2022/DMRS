#!/usr/bin/env bash
# Download a full-day NASDAQ TotalView-ITCH 5.0 sample file published by NASDAQ
# (several GB compressed, ~10 GB+ uncompressed; ~400M messages, ~8,000 symbols).
#
#   tools/download_itch.sh 01302019     # -> data/01302019.NASDAQ_ITCH50
#
# Available dates are listed at https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/
# Check NASDAQ's terms of use for the sample data before using it.
set -euo pipefail
DATE="${1:-01302019}"
NAME="${DATE}.NASDAQ_ITCH50"
URL="https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/${NAME}.gz"
mkdir -p data
if [[ ! -f "data/${NAME}" ]]; then
  echo "downloading ${URL}"
  curl -fL --retry 3 -o "data/${NAME}.gz" "${URL}"
  gunzip "data/${NAME}.gz"
fi
ls -lh "data/${NAME}"
echo
echo "examples:"
echo "  build/tr_bench  --file data/${NAME} --symbols AAPL,MSFT --model models/mid.gbdt"
echo "  build/tr_replay --file data/${NAME} --symbols AAPL --fill queue --latency-us 20"
