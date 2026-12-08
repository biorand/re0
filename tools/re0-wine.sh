#!/usr/bin/env bash
# Runs Resident Evil 0 HD (re0hd.exe, MasterRelease Jan 28 2025) on Linux under plain Wine, without
# the Steam client. See https://github.com/biorand/re0/wiki/Linux-and-Wine.
#
#   tools/re0-wine.sh [options] [GAME_DIR] [-- GAME_ARGS...]
#
# GAME_DIR (or RE0_GAME_DIR) is the Steam install folder (re0hd.exe, steam_api.dll, nativePC/). It is
# only read. The game runs from <work>/game, which holds copies of the files in GAME_DIR and symlinks
# to its folders. Seeds are installed there (--seed) and the loader log is <work>/game/biorand.log.
#
# Steam is replaced by the gbe_fork emulator in steamclient mode: its ColdClientLoader starts the
# unmodified re0hd.exe and its SteamStub patch DLL lets the DRM stub decrypt the game without Steam.
# The loader (dinput8.dll) is installed with WINEDLLOVERRIDES="dinput8=n,b".
#
# Options:
#   --headless      Run on a private Xvfb display. Prints DISPLAY=:N; take screenshots with
#                   `import -display :N -window root shot.png` (ImageMagick).
#   --size WxH      Wine virtual desktop size (default 1280x720). The game's config.ini is set to
#                   fullscreen at this size, so it fills the desktop.
#   --no-desktop    No virtual desktop: the game opens a window on the current display.
#   --loader FILE   Loader to install (default: src/BioRand.RE0/data/dinput8.dll, downloaded with
#                   tools/fetch-loader.sh if it is missing).
#   --no-loader     Run the game without the loader.
#   --seed ZIP      Install a seed zip (its dinput8.dll and its mods/ or biorand/ folder) and use its
#                   loader. The seed stays installed until the next --seed or --no-seed.
#   --no-seed       Remove an installed seed (the mods/ and biorand/ folders) before starting.
#   --setup         Set everything up, but do not start the game.
#   --kill          Stop a running game (wineserver -k on the prefix) and exit.
#
# Environment:
#   RE0_GAME_DIR    Game folder, if GAME_DIR is not given.
#   RE0_WINE_DIR    Work folder: prefix, game folder, downloads (default ~/.local/share/biorand-re0-wine).
#   WINE            Wine binary (default: wine on PATH). WINEDEBUG and WINEDLLOVERRIDES are passed on.
#
# Needs wine (tested with 11.20 in WoW64 mode), curl, sha256sum, bsdtar or 7z, and the GStreamer
# elements asfdemux, avdec_wmv3, avdec_wmav2, deinterlace and videoflip: without them the game waits
# forever on its first WMV logo movie. They come from gst-plugins-good, gst-plugins-ugly and gst-libav;
# when they are missing and pacman is present, the script unpacks just those plugins into the work
# folder, so no root is needed on Arch.
set -euo pipefail

GBE_TAG=release-2026_09_27
GBE_ASSET=emu-win-release-vs22.7z
GBE_SHA256=300186c34f49a9ea75b33ce2af299267cc1dad0225cf45e81a229578d4e11c85
GBE_URL="https://github.com/Detanup01/gbe_fork/releases/download/$GBE_TAG/$GBE_ASSET"
EXE_SHA256=67418c3a307b49e9bde8123df4cad1fa910f3a29adc3e4c0ba64eb96524bc14b
APP_ID=339340
GST_ELEMENTS=(asfdemux avdec_wmv3 avdec_wmav2 deinterlace videoflip)

root="$(cd "$(dirname "$0")/.." && pwd)"
headless=0 desktop=1 size=1280x720 loader=auto setup_only=0 kill=0 seed= no_seed=0
game_dir="${RE0_GAME_DIR:-}"
game_args=()

die() { echo "error: $*" >&2; exit 1; }
info() { echo "re0-wine: $*" >&2; }
usage() { sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --headless) headless=1 ;;
        --size) [ $# -ge 2 ] || die "--size needs WxH"; size="$2"; shift ;;
        --no-desktop) desktop=0 ;;
        --loader) [ $# -ge 2 ] || die "--loader needs a file"; loader="$2"; shift ;;
        --no-loader) loader=none ;;
        --seed) [ $# -ge 2 ] || die "--seed needs a zip"; seed="$2"; shift ;;
        --no-seed) no_seed=1 ;;
        --setup) setup_only=1 ;;
        --kill) kill=1 ;;
        -h | --help) usage ;;
        --) shift; game_args=("$@"); break ;;
        -*) echo "unknown option: $1" >&2; usage 1 >&2 ;;
        *) game_dir="$1" ;;
    esac
    shift
done
[[ "$size" =~ ^[0-9]+x[0-9]+$ ]] || die "--size must look like 1280x720"
if [ -n "$seed" ]; then
    [ -f "$seed" ] || die "seed zip not found: $seed"
    seed="$(cd "$(dirname "$seed")" && pwd)/$(basename "$seed")"
fi

work="${RE0_WINE_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/biorand-re0-wine}"
export WINEPREFIX="$work/prefix"
wine="${WINE:-wine}"
command -v "$wine" >/dev/null || die "wine not found (set WINE or install wine)"
wineserver="$(dirname "$(command -v "$wine")")/wineserver"
[ -x "$wineserver" ] || wineserver=wineserver

if [ "$kill" = 1 ]; then
    "$wineserver" -k 2>/dev/null || true
    exit 0
fi

[ -n "$game_dir" ] || die "give the game folder as an argument or in RE0_GAME_DIR"
game_dir="$(cd "$game_dir" && pwd)" || die "no such folder: $game_dir"
[ -f "$game_dir/re0hd.exe" ] || die "re0hd.exe not found in $game_dir"
for c in curl sha256sum; do command -v "$c" >/dev/null || die "$c is required"; done
if command -v bsdtar >/dev/null; then
    extract7z() { bsdtar -xf "$1" -C "$2"; }
elif command -v 7z >/dev/null; then
    extract7z() { 7z x -y -o"$2" "$1" >/dev/null; }
else
    die "bsdtar (libarchive) or 7z is required to unpack $GBE_ASSET"
fi
sha256() { sha256sum "$1" | cut -d ' ' -f 1; }

mkdir -p "$work/downloads"
if [ "$(sha256 "$game_dir/re0hd.exe")" != "$EXE_SHA256" ]; then
    info "warning: re0hd.exe is not the Steam build this was tested with (MasterRelease Jan 28 2025)"
fi

# 1. Wine prefix (64-bit, the default). Skip the Mono and Gecko installers, the game needs neither.
#    No display: a Wine session started here would be reused by the game, with this display's monitors.
if [ ! -f "$WINEPREFIX/system.reg" ]; then
    info "creating Wine prefix $WINEPREFIX"
    env -u DISPLAY -u WAYLAND_DISPLAY WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all \
        "$wine" wineboot -i >/dev/null 2>&1
    "$wineserver" -w
fi

# 2. Steam emulator (gbe_fork, steamclient mode) in C:\biorand-steam.
gbe_archive="$work/downloads/gbe_fork-$GBE_TAG-$GBE_ASSET"
gbe_dir="$work/downloads/gbe_fork-$GBE_TAG"
if [ ! -d "$gbe_dir/release/steamclient_experimental" ]; then
    if [ ! -f "$gbe_archive" ]; then
        info "downloading gbe_fork $GBE_TAG"
        curl -fsSL --retry 3 -o "$gbe_archive.part" "$GBE_URL"
        mv "$gbe_archive.part" "$gbe_archive"
    fi
    [ "$(sha256 "$gbe_archive")" = "$GBE_SHA256" ] || die "$gbe_archive does not match its sha256; delete it and retry"
    rm -rf "$gbe_dir.part"
    mkdir -p "$gbe_dir.part"
    extract7z "$gbe_archive" "$gbe_dir.part"
    mv "$gbe_dir.part" "$gbe_dir"
fi
steam="$WINEPREFIX/drive_c/biorand-steam"
mkdir -p "$steam/extra_dlls" "$steam/steam_settings"
src="$gbe_dir/release/steamclient_experimental"
for f in steamclient.dll steamclient64.dll GameOverlayRenderer.dll GameOverlayRenderer64.dll steamclient_loader_x86.exe; do
    cp -f "$src/$f" "$steam/$f"
done
cp -f "$src/extra_dlls/steamclient_extra_x86.dll" "$steam/extra_dlls/"
[ -f "$steam/steam_settings/steam_appid.txt" ] || echo "$APP_ID" > "$steam/steam_settings/steam_appid.txt"
[ -f "$steam/steam_settings/configs.user.ini" ] ||
    printf '[user::general]\naccount_name=BioRand\nlanguage=english\n' > "$steam/steam_settings/configs.user.ini"
[ -f "$steam/steam_settings/configs.main.ini" ] ||
    printf '[main::connectivity]\ndisable_networking=1\n' > "$steam/steam_settings/configs.main.ini"

# 3. Game folder: copies of the files, symlinks to the folders (nativePC is only read). The loader, a
#    seed (mods/, or biorand/ before #109), the log and debug options in GAME_DIR are left out.
game="$work/game"
mkdir -p "$game"
for p in "$game_dir"/*; do
    name="$(basename "$p")"
    case "${name,,}" in dinput8.dll | mods | biorand | biorand.log | biorand-debug.ini) continue ;; esac
    if [ -d "$p" ]; then
        ln -sfn "$p" "$game/$name"
    elif ! cmp -s "$p" "$game/$name"; then
        cp -f --reflink=auto "$p" "$game/$name"
    fi
done

exe_win="Z:${game//\//\\}\\re0hd.exe" # Wine maps Z: to /
cat > "$steam/ColdClientLoader.ini" <<EOF
[SteamClient]
Exe=$exe_win
ExeRunDir=
ExeCommandLine=
AppId=$APP_ID
SteamClientDll=steamclient.dll
SteamClient64Dll=steamclient64.dll
[Injection]
ForceInjectSteamClient=0
ForceInjectGameOverlayRenderer=0
DllsToInjectFolder=extra_dlls
IgnoreInjectionError=0
IgnoreLoaderArchDifference=0
[Persistence]
Mode=0
[Debug]
ResumeByDebugger=0
EOF

# 4. Seed and loader. A seed zip holds the loader it was made for, so that one is used.
if [ -n "$seed" ] || [ "$no_seed" = 1 ]; then
    rm -rf "$game/mods" "$game/biorand"
fi
if [ -n "$seed" ]; then
    if command -v bsdtar >/dev/null; then
        bsdtar -xf "$seed" -C "$game"
    elif command -v unzip >/dev/null; then
        unzip -qo "$seed" -d "$game"
    else
        die "--seed needs bsdtar or unzip"
    fi
    [ -f "$game/dinput8.dll" ] || die "$seed has no dinput8.dll"
    info "installed seed $(basename "$seed")"
else
    if [ "$loader" = auto ]; then
        loader="$root/src/BioRand.RE0/data/dinput8.dll"
        if [ ! -f "$loader" ]; then
            info "no loader at $loader, fetching it"
            "$root/tools/fetch-loader.sh"
        fi
    fi
    if [ "$loader" = none ]; then
        rm -f "$game/dinput8.dll"
    else
        [ -f "$loader" ] || die "loader not found: $loader"
        cp -f "$loader" "$game/dinput8.dll"
    fi
fi

# 5. GStreamer elements for the WMV movies.
gst_dir="$work/gst"
export GST_PLUGIN_PATH="$gst_dir${GST_PLUGIN_PATH:+:$GST_PLUGIN_PATH}"
missing_gst() {
    command -v gst-inspect-1.0 >/dev/null || { echo "gst-inspect-1.0"; return; }
    for e in "${GST_ELEMENTS[@]}"; do gst-inspect-1.0 --exists "$e" || echo "$e"; done
}
missing="$(missing_gst | tr '\n' ' ')"
if [ -n "$missing" ] && command -v pacman >/dev/null && command -v pacman-conf >/dev/null; then
    # Arch without root: unpack only the needed plugins from the packages matching the installed GStreamer.
    info "missing GStreamer elements ($missing), unpacking them from Arch packages into $gst_dir"
    ver="$(pacman -Q gstreamer | cut -d ' ' -f 2)"
    mirror="$(pacman-conf -r extra Server | head -n 1)"
    mkdir -p "$gst_dir"
    for pkg in gst-plugins-good:libgstdeinterlace.so gst-plugins-good:libgstvideofilter.so \
        gst-plugins-ugly:libgstasf.so gst-libav:libgstlibav.so; do
        name="${pkg%%:*}" so="${pkg#*:}"
        file="$name-$ver-x86_64.pkg.tar.zst"
        [ -f "$work/downloads/$file" ] || curl -fsSL --retry 3 -o "$work/downloads/$file" "$mirror/$file"
        bsdtar -xOf "$work/downloads/$file" "usr/lib/gstreamer-1.0/$so" > "$gst_dir/$so"
    done
    missing="$(missing_gst | tr '\n' ' ')"
fi
if [ -n "$missing" ]; then
    die "GStreamer elements missing: $missing
Without them the game hangs on its first movie. Install gst-plugins-good, gst-plugins-ugly and
gst-libav (Arch) or gstreamer1.0-plugins-good, gstreamer1.0-plugins-ugly and gstreamer1.0-libav
(Debian/Ubuntu)."
fi

# 6. In a virtual desktop, the game runs fullscreen at the desktop size so it fills it. The game
#    writes the rest of config.ini itself.
config="$WINEPREFIX/drive_c/users/${USER:-$(id -un)}/AppData/Local/CAPCOM/RESIDENT EVIL 0 HD REMASTER/config.ini"
if [ "$desktop" = 1 ]; then
    if [ -f "$config" ]; then
        sed -i -E "s/^Resolution=[^\r]*/Resolution=$size/; s/^FullScreen=[^\r]*/FullScreen=ON/" "$config"
    else
        mkdir -p "$(dirname "$config")"
        printf '[DISPLAY]\r\nResolution=%s\r\nAspect=16:9\r\nFullScreen=ON\r\n' "$size" > "$config"
    fi
fi

info "game folder: $game"
if [ "$setup_only" = 1 ]; then
    exit 0
fi

# 7. Display.
xvfb_pid=
cleanup() {
    "$wineserver" -k 2>/dev/null || true
    [ -z "$xvfb_pid" ] || kill "$xvfb_pid" 2>/dev/null || true
}
trap cleanup EXIT
trap 'exit 130' INT TERM
if [ "$headless" = 1 ]; then
    command -v Xvfb >/dev/null || die "--headless needs Xvfb"
    n=90
    while [ -e "/tmp/.X11-unix/X$n" ] || [ -e "/tmp/.X$n-lock" ]; do n=$((n + 1)); done
    Xvfb ":$n" -screen 0 "${size}x24" -nolisten tcp >/dev/null 2>&1 &
    xvfb_pid=$!
    for _ in $(seq 50); do [ -e "/tmp/.X11-unix/X$n" ] && break; sleep 0.1; done
    [ -e "/tmp/.X11-unix/X$n" ] || die "Xvfb did not start"
    export DISPLAY=":$n"
    unset WAYLAND_DISPLAY
    echo "DISPLAY=:$n"
fi
[ -n "${DISPLAY:-}" ] || [ -n "${WAYLAND_DISPLAY:-}" ] || die "no display; use --headless"

# 8. Start. A game already running in this prefix is stopped first: a new one would join its Wine
#    session and display. wineserver -w then waits for the game to quit.
"$wineserver" -k 2>/dev/null || true
"$wineserver" -w
export WINEDLLOVERRIDES="dinput8=n,b${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}"
export WINEDEBUG="${WINEDEBUG:--all}"
cd "$steam"
if [ "$desktop" = 1 ]; then
    "$wine" explorer "/desktop=RE0,$size" 'C:\biorand-steam\steamclient_loader_x86.exe' "${game_args[@]}"
else
    "$wine" 'C:\biorand-steam\steamclient_loader_x86.exe' "${game_args[@]}"
fi
"$wineserver" -w
