#!/bin/sh
# Baut CLI und macOS-App. Die eigentlichen Regeln stehen im Makefile.
# Aufruf: ./build.sh [cli|app|all] [--test] [--force]
set -eu
cd "$(dirname "$0")"

usage() {
    cat <<'TEXT'
Aufruf: ./build.sh [cli|app|all] [--test] [--force]

  cli      aiquota, auf Apple Silicon zusaetzlich aiquota-mac
  app      build/AIQuota.app (nur auf dem Mac)
  all      beides (Vorgabe; unter Linux nur die CLI)
  --test   danach mit nachgebauten CLIs testen (braucht python3)
  --force  alles neu bauen, auch wenn sich nichts geaendert hat
TEXT
}
die() { echo "build.sh: $*" >&2; exit 1; }

target=all test=0 force=
for arg; do
    case $arg in
        cli|app|all) target=$arg ;;
        --test) test=1 ;;
        --force) force=-B ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; die "unbekannte Option: $arg" ;;
    esac
done

os=$(uname -s)
if [ "$os" != Darwin ]; then
    [ "$target" != app ] || die "die App laesst sich nur auf dem Mac bauen"
    target=cli
fi
command -v make >/dev/null || die "make fehlt"
if [ "$os" = Darwin ]; then
    xcrun --find clang >/dev/null 2>&1 || die "Compiler fehlt: xcode-select --install"
fi
[ $test = 0 ] || command -v python3 >/dev/null || die "--test braucht python3"

if [ $target != app ]; then
    echo "== CLI"
    make $force aiquota
    if [ "$os-$(uname -m)" = Darwin-arm64 ]; then make $force mac; fi
fi
if [ $target != cli ]; then
    echo "== App"
    make $force mac-app
fi

if [ $test = 1 ]; then
    echo "== Tests"
    if [ $target != app ]; then make test; fi
    if [ $target != cli ]; then make test-app; fi
fi

echo "== Fertig"
if [ $target != app ]; then
    echo "CLI: ./aiquota"
    if [ "$os-$(uname -m)" = Darwin-arm64 ]; then echo "     ./aiquota-mac"; fi
fi
if [ $target != cli ]; then echo "App: open build/AIQuota.app"; fi
