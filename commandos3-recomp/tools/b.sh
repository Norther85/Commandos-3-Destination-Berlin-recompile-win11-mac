#!/bin/bash
# Build, printing only what matters.
cd "$(dirname "$0")/.."; cmd //c '.\build.cmd' > work/build.log 2>&1; r=$?; grep -E 'error|warning C|FAILED' work/build.log | cut -c1-250 | head; exit $r
