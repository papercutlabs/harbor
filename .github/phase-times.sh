#!/usr/bin/env bash
set -e
T0=$SECONDS; P=$SECONDS
ph() { echo "PHASE $1: $((SECONDS - P)) s"; P=$SECONDS; }
./make.sh deps -y; ph "deps (apt, ccache, tools)"
J=$(nproc)
mkdir -p build; cd build
cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local; ph "configure (cmake)"
echo "targets:"; make help | grep -iE "cgo|td|sg|wm|tg|nchat|harbor" | head -30
cmd="make -s -j$J"
G=$($cmd help 2>/dev/null | true; make help | sed -n 's/^\.\.\. //p' | grep -E '^cgo' | tr '\n' ' ')
echo "go targets: $G"
if [ -n "$G" ]; then $cmd $G; fi; ph "Go (cgo) build: $G"
TD=$(make help | sed -n 's/^\.\.\. //p' | grep -iE '^(td|tdjson|tdutils)' | tr '\n' ' ')
echo "td targets: $TD"
if [ -n "$TD" ]; then $cmd $TD; fi; ph "tdlib build: $TD"
$cmd; ph "remaining C++ compile and link"
cd ..
ctest_dir=build; (cd build && ctest --output-on-failure); ph "ctest"
help2man -n "ncurses chat" -N -o src/nchat.1 ./build/bin/nchat || true; ph "man page"
(cd build && sudo make install/fast); ph "install"
echo "TOTAL: $((SECONDS - T0)) s"
