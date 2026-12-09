#!/bin/sh
# Compila todo dentro del contenedor de ps2dev.
#   ./build.sh                    -> make all
#   ./build.sh clean all          -> recompila desde cero
#   IMAGE=mi-imagen ./build.sh    -> usar otra imagen de ps2dev
IMAGE="${IMAGE:-ps2dev/ps2dev:latest}"
[ $# -eq 0 ] && set -- all
exec docker run --rm --user "$(id -u):$(id -g)" -v "$(pwd):/src" -w /src "$IMAGE" make "$@"
