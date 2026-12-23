#!/bin/sh
exec python3 "$(dirname "$(readlink -f "$0")")/tools/port.py" "$@"
