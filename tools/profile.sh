#!/usr/bin/env bash
# CPU sampling profiler for the VS Code "Profile:" tasks: perf records a process
# with DWARF call stacks (no frame pointers or root needed) and Hotspot shows it.
#
#   profile.sh attach <executable name | pid> [seconds]
#   profile.sh editor [seconds]     start the editor on Zombie.workspace and record it
#   profile.sh stop                 end the recording in progress (the process keeps running)
#   profile.sh open [capture]       open a capture in Hotspot (default: the newest)
#
# A recording ends on Ctrl+C in its terminal, "profile.sh stop", the time limit,
# or when the process exits. Captures go to profiles/ (not in git).
# PROFILE_FREQ (Hz, default 999) and PROFILE_STACK (stack bytes copied per
# sample, default 16384; deeper stacks show up truncated) tune the recording.
set -euo pipefail

ZOMBIE_HOME=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
TRAKTOR_HOME=${TRAKTOR_HOME:-$(cd "$ZOMBIE_HOME/../traktor" && pwd)}
OUT_DIR="$ZOMBIE_HOME/profiles"
PID_FILE="$OUT_DIR/.recording.pid"
HOTSPOTRC="${XDG_CONFIG_HOME:-$HOME/.config}/hotspotrc"

die() { echo "profile.sh: $*" >&2; exit 1; }

# Pid of the perf recording in progress, if any (the pid file outlives a killed terminal).
recording_pid()
{
	local pid; pid=$(cat "$PID_FILE" 2>/dev/null) || return 0
	[[ $(cat "/proc/$pid/comm" 2>/dev/null) == perf ]] && echo "$pid"
	return 0
}

# Newest process of ours whose executable has this file name.
find_pid()
{
	local name=$1 pid
	if [[ $name =~ ^[0-9]+$ ]]; then
		[[ -d /proc/$name ]] && echo "$name"
		return 0
	fi
	# pgrep -x compares the kernel's process name, which is cut at 15 characters.
	for pid in $(pgrep -u "$(id -u)" -x -- "${name:0:15}" | sort -rn); do
		[[ $(basename "$(readlink "/proc/$pid/exe" 2>/dev/null)") == "$name" ]] && { echo "$pid"; return 0; }
	done
	return 0
}

# Let Hotspot's "Open in editor" jump into VS Code, unless another editor was chosen there.
setup_hotspot()
{
	grep -q '^\[CodeNavigation\]' "$HOTSPOTRC" 2>/dev/null && return
	printf '\n[CodeNavigation]\nCustomCommand=code -r -g %%f:%%l:%%c\nIDE=-1\n' >> "$HOTSPOTRC"
	echo "Hotspot: \"Open in editor\" now opens VS Code (Settings > Code Navigation to change)."
}

# perf hard-links its ~/.debug copies to the libraries, and builds and editor deploys
# rewrite those in place; give the capture's entries their own files to keep its symbols.
unlink_buildid_cache()
{
	local id path elf
	perf buildid-list -i "$1" 2> /dev/null | while read -r id path; do
		elf="${PERF_BUILDID_DIR:-$HOME/.debug}$path/$id/elf"
		[[ -f $elf && $(stat -c %h "$elf") -gt 1 ]] || continue
		cp -p "$elf" "$elf.tmp" && mv -f "$elf.tmp" "$elf"
	done || true
}

open_capture()
{
	local capture=${1:-$(ls -t "$OUT_DIR"/*.perf.data 2>/dev/null | head -n 1)}
	[[ -n $capture && -f $capture ]] || die "no capture found in $OUT_DIR"
	command -v hotspot > /dev/null || die "hotspot is not installed (sudo apt install hotspot)"
	setup_hotspot
	echo "Opening $capture in Hotspot"
	setsid -f hotspot "$capture" > /dev/null 2>&1
}

record()
{
	local pid=$1 label=$2 secs=${3:-}
	[[ -z $(recording_pid) ]] || die "a recording is already running (run 'profile.sh stop' first)"
	mkdir -p "$OUT_DIR"
	local capture="$OUT_DIR/$(date +%Y%m%d-%H%M%S)-$label.perf.data"

	# --user-callchains: kernel stacks are refused at perf_event_paranoid 2, and so is
	# the whole event without it. --no-buildid-mmap: keep the build-id table and the
	# ~/.debug copies, so symbols stay right after the game is redeployed or rebuilt.
	local args=(-F "${PROFILE_FREQ:-999}" -e cycles:u --call-graph "dwarf,${PROFILE_STACK:-16384}"
		--user-callchains --no-buildid-mmap -p "$pid" -o "$capture")
	# Larger per-CPU buffers lose fewer samples, if the memlock limit allows them.
	local memlock; memlock=$(ulimit -l)
	if [[ $memlock == unlimited ]] || (( memlock > 8192 * $(nproc) + 1024 )); then args+=(-m 8M); fi

	echo "Recording $label (pid $pid) to $capture"
	echo "Stop with Ctrl+C here or the 'Profile: Stop' task${secs:+, or wait $secs s}. Closing the process also stops it."
	local perf_pid
	if [[ -n $secs ]]; then
		perf record "${args[@]}" -- sleep "$secs" &
	else
		perf record "${args[@]}" &
	fi
	perf_pid=$!
	echo "$perf_pid" > "$PID_FILE"

	# Stay alive until perf has written the capture; Ctrl+C reaches perf as well.
	trap 'kill -INT "$perf_pid" 2>/dev/null; echo " stopping..."' INT TERM
	while kill -0 "$perf_pid" 2>/dev/null; do wait "$perf_pid" || true; done
	trap - INT TERM
	rm -f "$PID_FILE"

	[[ -s $capture ]] || die "nothing was recorded"
	unlink_buildid_cache "$capture"
	open_capture "$capture"
}

start_editor()
{
	local bin="$TRAKTOR_HOME/bin/latest/linux/releaseshared"
	[[ -x $bin/Traktor.Editor.App ]] || die "editor not found in $bin"
	mkdir -p "$OUT_DIR"
	# Same environment as the "Editor - ReleaseShared" launch configuration; its own
	# session, so Ctrl+C or the stop task ends only the recording.
	(
		cd "$TRAKTOR_HOME"
		export TRAKTOR_HOME LD_LIBRARY_PATH="$bin"
		export GSETTINGS_SCHEMA_DIR=/usr/share/glib-2.0/schemas
		export XDG_DATA_DIRS=/usr/share/ubuntu:/usr/share/gnome:/usr/local/share/:/usr/share/:/var/lib/snapd/desktop
		export GTK_PATH= GTK_EXE_PREFIX=/usr GIO_MODULE_DIR=/usr/lib/x86_64-linux-gnu/gio/modules
		export GDK_PIXBUF_MODULE_FILE=/usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0/loaders.cache
		export GDK_PIXBUF_MODULEDIR= GTK_IM_MODULE_FILE=
		exec setsid "$bin/Traktor.Editor.App" "$ZOMBIE_HOME/Zombie.workspace"
	) > "$OUT_DIR/editor.log" 2>&1 &
	local pid=$! i
	# Attaching while the subshell is still exec'ing can record nothing; wait for the editor.
	for (( i = 0; i < 500; ++i )); do
		[[ $(readlink "/proc/$pid/exe" 2>/dev/null) == */Traktor.Editor.App ]] && { echo "$pid"; return; }
		kill -0 "$pid" 2>/dev/null || break
		sleep 0.01
	done
	die "the editor did not start (see $OUT_DIR/editor.log)"
}

case "${1:-}" in
	attach)
		[[ -n ${2:-} ]] || die "usage: profile.sh attach <executable name | pid> [seconds]"
		pid=$(find_pid "$2")
		[[ -n $pid ]] || die "no running process named $2 (start it first)"
		record "$pid" "$(basename "$(readlink "/proc/$pid/exe")" .App)" "${3:-}"
		;;
	editor)
		pid=$(start_editor)
		record "$pid" Traktor.Editor "${2:-}"
		;;
	stop)
		pid=$(recording_pid)
		[[ -n $pid ]] || die "no recording is running"
		kill -INT "$pid"
		;;
	open)
		open_capture "${2:-}"
		;;
	*)
		sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
		exit 1
		;;
esac
