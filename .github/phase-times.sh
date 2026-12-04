#!/usr/bin/env bash
set -e
T0=$SECONDS; P=$SECONDS
ph() { echo "PHASE $1: $((SECONDS - P)) s"; P=$SECONDS; }
./make.sh deps -y; ph "deps (apt, ccache, tools)"
J=$(nproc)
mkdir -p build; cd build
cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local; ph "configure (cmake)"
cmd="make -s -j$J"
G=$($cmd help 2>/dev/null | true; make help | sed -n 's/^\.\.\. //p' | grep -E '^cgo' | tr '\n' ' ')
echo "go targets: $G"
if [ -n "$G" ]; then $cmd $G; fi; ph "Go (cgo) build: $G"
ccache -z >/dev/null; ccache -s | grep -E "Hits|Misses" | head -2
$cmd; ph "everything else: tdlib, C++ compile, link"; ccache -s | grep -E "Hits|Misses" | head -2
cd ..
ctest_dir=build; (cd build && ctest --output-on-failure); ph "ctest"
help2man -n "ncurses chat" -N -o src/nchat.1 ./build/bin/nchat || true; ph "man page"
(cd build && sudo make install/fast); ph "install"
echo "TOTAL: $((SECONDS - T0)) s"
