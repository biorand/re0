#!/bin/sh
# Downloads the dinput8.dll loader from the rolling `loader` release and puts it at
# src/BioRand.RE0/data/dinput8.dll, where the generator embeds it. CI publishes that release from
# every push to staging. For builds that can not compile the loader themselves (Linux, macOS, the
# Docker image). On Windows, src/loader/build.ps1 builds it.
#
# The release is public, so no GitHub login is needed. The DLL is checked against the
# dinput8.dll.sha256 published next to it.
#
#   tools/fetch-loader.sh
#
# BIORAND_RE0_LOADER_URL overrides the release download URL (the directory holding both files).
set -eu

base="${BIORAND_RE0_LOADER_URL:-https://github.com/biorand/re0/releases/download/loader}"
root="$(cd "$(dirname "$0")/.." && pwd)"
dest="$root/src/BioRand.RE0/data/dinput8.dll"

if command -v curl >/dev/null 2>&1; then
    fetch() { curl -fsSL --retry 3 -o "$2" "$1"; }
elif command -v wget >/dev/null 2>&1; then
    fetch() { wget -q -O "$2" "$1"; }
else
    echo "error: curl or wget is required" >&2
    exit 1
fi
if command -v sha256sum >/dev/null 2>&1; then
    sha256() { sha256sum "$1" | cut -d ' ' -f 1; }
elif command -v shasum >/dev/null 2>&1; then
    sha256() { shasum -a 256 "$1" | cut -d ' ' -f 1; }
else
    echo "error: sha256sum or shasum is required" >&2
    exit 1
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# CI replaces the two files one after the other, so a download can briefly see a new DLL with the
# old checksum (or the other way round). Try again before giving up.
attempt=1
while :; do
    fetch "$base/dinput8.dll.sha256" "$tmp/dinput8.dll.sha256"
    fetch "$base/dinput8.dll" "$tmp/dinput8.dll"
    expected="$(cut -d ' ' -f 1 "$tmp/dinput8.dll.sha256")"
    actual="$(sha256 "$tmp/dinput8.dll")"
    if [ -n "$expected" ] && [ "$expected" = "$actual" ]; then
        break
    fi
    if [ "$attempt" -ge 3 ]; then
        echo "error: dinput8.dll does not match dinput8.dll.sha256 (expected $expected, got $actual)" >&2
        exit 1
    fi
    echo "warning: checksum mismatch, retrying" >&2
    attempt=$((attempt + 1))
    sleep 10
done

if [ "$(head -c 2 "$tmp/dinput8.dll")" != "MZ" ]; then
    echo "error: the downloaded dinput8.dll is not a DLL" >&2
    exit 1
fi
mkdir -p "$(dirname "$dest")"
cp "$tmp/dinput8.dll" "$dest"
echo "Fetched dinput8.dll (sha256 $actual) to src/BioRand.RE0/data/dinput8.dll"
