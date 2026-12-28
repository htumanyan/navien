#!/bin/sh
set -eu

test_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
source_dir="$test_dir/../esphome/components/navien"
test_case=all

usage() {
  echo "Usage: $0 [--source COMPONENT_DIR] [--case all|lengths|packets|history|strict|corpus|commands|failures]"
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --source|--case)
      if [ "$#" -lt 2 ]; then
        usage >&2
        exit 2
      fi
      case "$1" in
        --source) source_dir=$2 ;;
        --case) test_case=$2 ;;
      esac
      shift 2
      ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
  esac
done

case "$test_case" in
  all|lengths|packets|history|strict|corpus|commands|failures) ;;
  *) usage >&2; exit 2 ;;
esac

if [ "${SANITIZERS+x}" != x ]; then
  SANITIZERS=address,undefined
  case "$(uname -s):$(uname -r):${CXX:-c++}" in
    Darwin:27.0.*:c++)
      SANITIZERS=undefined
      echo 'Warning: using UBSan only; the system AddressSanitizer may hang on Darwin 27.0.' >&2
      ;;
  esac
fi

build_dir=$(mktemp -d "${TMPDIR:-/tmp}/navien-test.XXXXXX")
trap 'rm -rf -- "$build_dir"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

mkdir -p "$build_dir/esphome/core" "$build_dir/esphome/components/sensor" \
  "$build_dir/esphome/components/uart"
for header in esphome.h esphome/core/component.h \
  esphome/components/sensor/sensor.h esphome/components/uart/uart.h; do
  printf '#pragma once\n' > "$build_dir/$header"
done
cat > "$build_dir/esphome/core/helpers.h" <<'EOF'
#pragma once
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdint>
#include <sys/types.h>
extern uint32_t navien_test_millis;
inline uint32_t millis() { return navien_test_millis; }
EOF
cat > "$build_dir/esphome/core/log.h" <<'EOF'
#pragma once
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGV(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
EOF

# Isolate the parser from ESPHome entities; keep the production method bodies intact.
if [ "$(grep -c '^#include "navien.h"$' "$source_dir/navien_link.cpp")" != 1 ]; then
  echo 'Expected exactly one navien.h include in navien_link.cpp' >&2
  exit 1
fi
sed 's/^#include "navien.h"$/#include "navien_link.h"/' \
  "$source_dir/navien_link.cpp" > "$build_dir/navien_link.cpp"

# Some Apple Command Line Tools installations omit the SDK libc++ search path.
if [ "$(uname -s)" = Darwin ] && ! printf '#include <cassert>\n' | "${CXX:-c++}" -x c++ -E - >/dev/null 2>&1; then
  export CPLUS_INCLUDE_PATH="$(xcrun --show-sdk-path)/usr/include/c++/v1${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
fi

python3 "$test_dir/history.py" > "$build_dir/history_data.h"

"${CXX:-c++}" -std=c++17 -g \
  "-fsanitize=$SANITIZERS" -fno-sanitize-recover=all -fno-omit-frame-pointer \
  -I"$build_dir" -I"$source_dir" \
  "$build_dir/navien_link.cpp" "$source_dir/navien_bus.cpp" \
  "$source_dir/navien_device.cpp" "$source_dir/navien_cmd.cpp" \
  "$test_dir/regression.cpp" -o "$build_dir/regression"
perl -e '
  $SIG{ALRM} = sub { kill "KILL", $pid; waitpid $pid, 0; die "Test timed out after 15 seconds\n" };
  $pid = fork();
  defined $pid or die "Cannot fork test: $!\n";
  if (!$pid) { exec @ARGV or die "Cannot run test: $!\n"; }
  alarm 15;
  waitpid $pid, 0;
  alarm 0;
  exit(($? & 127) ? 128 + ($? & 127) : $? >> 8);
' "$build_dir/regression" "$test_case" "$test_dir/240a2.hex"
