#!/bin/sh
cd "$(dirname "$(readlink -f "$0")")/work/runtime-build" 2>/dev/null && [ -x siren ] || {
    echo "Primero compila el port: ./compilar.sh \"/ruta/a/Forbidden Siren (Spain).iso\"" >&2
    exit 1
}
exec ./siren --data ../generated "$@"
