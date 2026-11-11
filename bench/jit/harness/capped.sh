#!/bin/sh
exec systemd-run --user --scope -q -p MemoryMax=${CAP:-4G} -p MemorySwapMax=0 "$@"
