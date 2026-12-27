#!/usr/bin/env bash
set -euo pipefail

DIR=/data/local/tmp/mvpu_linux
adb shell "mkdir -p $DIR"
adb push build/mvpu_linux "$DIR/mvpu_linux"
adb push build/mvpu25.dtb "$DIR/mvpu25.dtb"
adb push guest/Image "$DIR/Image"
adb shell "su -c 'chmod 755 $DIR/mvpu_linux && $DIR/mvpu_linux -f $DIR/Image -b $DIR/mvpu25.dtb -s 2000000 $*'"
