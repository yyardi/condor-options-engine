#!/usr/bin/env bash
# Fetches what the IBKR gateway build needs into engine/third_party/ (git-ignored):
#
#   engine/third_party/twsapi/client/   the IB TWS API C++ client sources (GPLv3)
#   engine/third_party/intelbid/libbid.a  Intel Decimal FP library the client links
#
# IB ships the macOS API as an install4j DMG; this script pulls the C++ client
# straight out of the installer payload so nothing has to be clicked through.
# Run from anywhere: scripts/fetch_tws_api.sh
# Then configure with: cmake -S engine -B engine/build -DCONDOR_WITH_IBKR=ON
set -euo pipefail

DEST="$(cd "$(dirname "$0")/.." && pwd)/engine/third_party"
case "$(uname -m)" in
  arm64) TWS_DMG_URL="https://download2.interactivebrokers.com/installers/tws-api/stable/tws-api-stable-macos-arm.dmg" ;;
  *)     TWS_DMG_URL="https://download2.interactivebrokers.com/installers/tws-api/stable/tws-api-stable-macosx-x64.dmg" ;;
esac
INTEL_URL="https://www.netlib.org/misc/intel/IntelRDFPMathLib20U2.tar.gz"

work="$(mktemp -d)"
mount_point=""
cleanup() {
  [ -n "$mount_point" ] && hdiutil detach "$mount_point" -quiet || true
  rm -rf "$work"
}
trap cleanup EXIT

# --- TWS API C++ client --------------------------------------------------------
if [ -d "$DEST/twsapi/client" ]; then
  echo "TWS API already in $DEST/twsapi/client (delete it to re-fetch)"
else
  echo "downloading TWS API ($TWS_DMG_URL)..."
  curl -fsSL "$TWS_DMG_URL" -o "$work/twsapi.dmg"
  mount_point="$(hdiutil attach -nobrowse -readonly "$work/twsapi.dmg" | awk -F'\t' '/\/Volumes\// {print $NF}')"
  app_dir="$(find "$mount_point" -maxdepth 4 -type d -name app -path '*Resources*' | head -1)"
  [ -n "$app_dir" ] || { echo "no installer payload found in the DMG" >&2; exit 1; }

  found=""
  for dat in "$app_dir"/*.dat; do
    # payloads are LZMA-compressed zips; the C++ client lives in one of them
    if ! /usr/bin/python3 -c "
import lzma, sys
try:
    data = lzma.open(sys.argv[1]).read()
except Exception:
    sys.exit(1)
open(sys.argv[2], 'wb').write(data)
" "$dat" "$work/payload.zip"; then
      continue
    fi
    # list to a file: grep -q closing a pipe early would fail under pipefail
    unzip -l "$work/payload.zip" >"$work/listing.txt" 2>/dev/null || continue
    if grep -q "source/cppclient/client/EClientSocket.cpp" "$work/listing.txt"; then
      unzip -q -o "$work/payload.zip" -d "$work/payload" || [ $? -eq 1 ]  # 1 = warnings only
      src="$(find "$work/payload" -type d -path '*source/cppclient' | head -1)"
      mkdir -p "$DEST/twsapi"
      cp -R "$src/client" "$DEST/twsapi/client"
      found="yes"
      break
    fi
  done
  [ -n "$found" ] || { echo "could not find cppclient in the installer payload" >&2; exit 1; }
  hdiutil detach "$mount_point" -quiet
  mount_point=""
  echo "TWS API client extracted to $DEST/twsapi/client"
fi

# --- Intel Decimal Floating Point library --------------------------------------
if [ -f "$DEST/intelbid/libbid.a" ]; then
  echo "libbid.a already in $DEST/intelbid (delete it to rebuild)"
else
  echo "downloading Intel RDFP math library ($INTEL_URL)..."
  curl -fsSL "$INTEL_URL" -o "$work/intel.tar.gz"
  tar -xzf "$work/intel.tar.gz" -C "$work"
  lib_dir="$(find "$work" -maxdepth 2 -type d -name LIBRARY | head -1)"
  # build flags per the TWS API's own Intel_lib_build.txt; modern clang makes
  # implicit declarations (K&R-era code in this library) a hard error
  make -C "$lib_dir" CC="cc -Wno-implicit-function-declaration" \
       CALL_BY_REF=0 GLOBAL_RND=0 GLOBAL_FLAGS=0 \
       UNCHANGED_BINARY_FLAGS=0 -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)" >"$work/intel_build.log" 2>&1 \
    || { tail -30 "$work/intel_build.log" >&2; exit 1; }
  mkdir -p "$DEST/intelbid"
  cp "$lib_dir/libbid.a" "$DEST/intelbid/libbid.a"
  echo "libbid.a built into $DEST/intelbid"
fi

echo "done: configure with -DCONDOR_WITH_IBKR=ON"
