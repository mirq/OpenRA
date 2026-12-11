#!/bin/bash
# native/tests/world/csref.sh -- a cached run of the C# reference (OpenRA.WorldHarness).
#
#   csref.sh SUPPORTDIR MAPDIR ORDERS TICKS OUT.trace [nolua]      (run from the repository root, like
#                                                                  `dotnet bin/OpenRA.WorldHarness.dll`)
#
# Same arguments, output file, stdout/stderr and exit code as the harness. The C# side is frozen (AGENTS.md:
# the engine and mods are never changed for the port), so its trace is a pure function of its inputs: the
# harness and engine assemblies, mods/d2k + mods/common, the support directory, the map, the order file, the
# tick count and the nolua flag. The key hashes all of them (contents; the support directory by name + size);
# a hit restores the stored trace instead of running .NET (~15 s per 10000 ticks -> ~0.5 s). A miss runs the
# harness and stores the result. Everything cached was produced by C#: this never derives expected output from
# the native code under test (AGENTS.md / PORTING-TESTS.md).
#
# Cache: $CSREF_DIR (default $D2K_DATA/csref, i.e. the main checkout's gamedata/csref, shared by worktrees;
# never in git). CSREF=off runs the harness unconditionally (and does not store).
set -u
[ $# -ge 5 ] || { echo "usage: csref.sh SUPPORTDIR MAPDIR ORDERS TICKS OUT.trace [nolua]" >&2; exit 2; }
support=$1 map=$2 orders=$3 ticks=$4 out=$5 nolua=${6:-}
harness() { dotnet bin/OpenRA.WorldHarness.dll "$@"; }
[ "${CSREF:-on}" = off ] && { harness "$@"; exit $?; }

if [ -z "${D2K_DATA:-}" ]; then
	D2K_DATA="$(cd "$(git rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata"
fi
dir=${CSREF_DIR:-$D2K_DATA/csref}
mkdir -p "$dir" || { harness "$@"; exit $?; }

key=$( {
	echo "csref v1 ticks=$ticks nolua=$nolua"
	sha256sum bin/OpenRA.dll bin/OpenRA.Game.dll bin/OpenRA.Mods.Common.dll bin/OpenRA.Mods.Cnc.dll \
		bin/OpenRA.Mods.D2k.dll bin/OpenRA.WorldHarness.dll 2>&1 | cut -c1-64
	find mods/d2k mods/common -type f -print0 | sort -z | xargs -0 sha256sum | cut -c1-64
	find -L "$support" -type f -printf '%P %s\n' 2>/dev/null | sort
	find "$map" -type f -print0 | sort -z | xargs -0 sha256sum | cut -c1-64
	sha256sum < "$orders" | cut -c1-64
} | sha256sum | cut -c1-40 )

base=$dir/$key
<<<<<<< HEAD
[ "${CSREF_PRINT:-}" = 1 ] && { echo "$base"; exit 0; } # debugging: which cache entry these arguments map to
=======
>>>>>>> wins-atreides
if [ -f "$base.done" ]; then
	zstd -q -d -f "$base.trace.zst" -o "$out" || { harness "$@"; exit $?; }
	cat "$base.log"
	exit "$(cat "$base.rc")"
fi

tmp=$base.$$.tmp
<<<<<<< HEAD
# The harness writes a private file, copied to OUT afterwards: OUT may be a path another process writes at the
# same time (the gates' old fixed /tmp/opencode names interleaved two C# runs in one file, and the cache stored it).
harness "$support" "$map" "$orders" "$ticks" "$tmp.trace" ${nolua:+"$nolua"} > "$tmp.log" 2>&1
rc=$?
cat "$tmp.log"
[ -f "$tmp.trace" ] && cp -f "$tmp.trace" "$out"
# Store only complete runs (a full disk or a killed harness must not poison the cache).
if [ -s "$tmp.trace" ] && zstd -q -3 -f "$tmp.trace" -o "$tmp.trace.zst" && ! grep -q 'Unhandled exception' "$tmp.log"; then
=======
harness "$@" > "$tmp.log" 2>&1
rc=$?
cat "$tmp.log"
# Store only complete runs (a full disk or a killed harness must not poison the cache).
if [ -s "$out" ] && zstd -q -3 -f "$out" -o "$tmp.trace.zst" && ! grep -q 'Unhandled exception' "$tmp.log"; then
>>>>>>> wins-atreides
	echo $rc > "$tmp.rc"
	mv -f "$tmp.trace.zst" "$base.trace.zst" && mv -f "$tmp.log" "$base.log" && mv -f "$tmp.rc" "$base.rc" &&
		touch "$base.done"
fi
<<<<<<< HEAD
rm -f "$tmp.log" "$tmp.trace" "$tmp.trace.zst" "$tmp.rc"
=======
rm -f "$tmp.log" "$tmp.trace.zst" "$tmp.rc"
>>>>>>> wins-atreides
exit $rc
