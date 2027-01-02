#!/bin/bash
# Runs flow tests against the INSTALLED gnome-software, which must be built
# with -Dui_trace=true, and checks each trace with check.py. See README.md.
#
# usage: run.sh [--log DIR] [--headless] (--all | FLOW...)
#   FLOW is a name such as f3-uninstall, or a path to a .flow file.
#   --headless runs each flow in a headless Mutter (headless-session.sh).
# env:   GS_BIN                the application (default: gnome-software)
#        FLOW_HEADLESS         the same as --headless
#        MESA_SHADER_CACHE_DIR the GPU shader cache, kept across flows
#                              (default: ~/.cache/gnome-software-flow-tests/)
#        FLOW_SESSION_WRAPPER  runs each flow in its own session; it must
#                              provide a session bus and a display
#                              (default: dbus-run-session --, which needs a
#                              display already)
#        FLOW_TIME_SCALE       multiplies the time bounds (default: 1)
#        FLOWS                 comma separated names, instead of arguments
#        FLOW_FRAME_BUDGET_MS  the longest a frame may take (default: 250;
#                              empty to only report the longest)
#        FLOW_REPLAY           flow-replay from the build (-Dui_trace): replays
#                              each flow's store messages and checks them
#        FLOW_NO_RETRY         set to run a flow which fails only on the frame
#                              budget (I5) once, instead of again
# exit:  0 all flows passed or failed as expected, 1 otherwise
set -u
here=$(dirname "$(readlink -f "$0")")
log=
flows=()

while [ $# -gt 0 ]; do
	case $1 in
	--log) log=$2; shift 2 ;;
	--headless) FLOW_HEADLESS=1; shift ;;
	--all) for f in "$here"/*.flow; do flows+=("$f"); done; shift ;;
	--one) shift; one=$1; shift ;;
	*) flows+=("$1"); shift ;;
	esac
done
if [ -n "${FLOWS:-}" ]; then
	IFS=, read -r -a names <<<"$FLOWS"
	for n in "${names[@]}"; do flows+=("$n"); done
fi
[ -n "$log" ] || log=$(mktemp -d /tmp/gs-flows-XXXXXX)
export FLOW_FRAME_BUDGET_MS=${FLOW_FRAME_BUDGET_MS-250}
mkdir -p "$log"

# Each flow gets a fresh XDG_CACHE_HOME, and with it a cold shader cache of
# the GPU driver: its first frames would then measure compiling shaders
# against the frame budget. Mesa's cache persists across flows and runs.
if [ -z "${MESA_SHADER_CACHE_DIR:-}" ]; then
	export MESA_SHADER_CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/gnome-software-flow-tests/mesa-shader-cache"
fi
mkdir -p "$MESA_SHADER_CACHE_DIR"

# --headless: each flow in a headless compositor of its own (headless-session.sh)
if [ -n "${FLOW_HEADLESS:-}" ] && [ -z "${FLOW_SESSION_WRAPPER:-}" ]; then
	FLOW_SESSION_WRAPPER="dbus-run-session -- $here/headless-session.sh"
fi

flow_path () {
	local match
	case $1 in
	*.flow) readlink -f "$1" ;;
	*)
		# the first flow whose name starts so, or nothing
		for match in "$here"/"$1"*.flow; do
			[ -e "$match" ] && echo "$match"
			break
		done
		;;
	esac
}

# The value of <key> in the [flatpak] group of a flow file
flatpak_key () {
	sed -n '/^\[flatpak\]/,/^\[/p' "$1" | sed -n "s/^$2=//p" | head -1
}

# For a flow with a [flatpak] group instead of a [catalog]: the real Flatpak
# plugin, with a user installation which has the test repository of
# plugins/flatpak/tests named by remote= as its remote "test", the apps of
# installed= (space separated IDs) installed from it, and the plugin's test
# delays of metadata_delay_ms=, list_delay_ms=, install_tail_ms=,
# silo_rebuild_ms= and refresh_delay_ms=. remote_without_summary= adds
# another remote of that name, a copy of the repository without its
# summary, which flatpak can never download data for. component_without_id=
# adds a component of that name, without an ID, to the catalogue of "test".
# bundle= is a bundle of plugins/flatpak/tests which is installed as well.
# flatpakref= names another of the test repositories: the file
# @TMP@/chiron.flatpakref is of org.test.Chiron in it, suggests the name
# "extra" for it, and has the runtime in the remote "test". It says so,
# unless flatpakref_without_runtime_repo=true.
setup_flatpak () {
	local flow=$1 tmp=$2 remote without_summary without_id catalogue id bundle ref
	remote=$(flatpak_key "$flow" remote)
	tar -C "$tmp" -xzf "$here/../../plugins/flatpak/tests/flatpakrepos.tar.gz" "$remote/repo" || return 1

	# an empty system installation of its own: flatpak creates the
	# repository of a user installation, but not of a system one
	XDG_DATA_HOME=$tmp/system flatpak --user remotes || return 1
	export FLATPAK_SYSTEM_DIR=$tmp/system/flatpak
	# the exported desktop files, as flatpak's profile script adds them
	export XDG_DATA_DIRS=$XDG_DATA_HOME/flatpak/exports/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}
	flatpak --user remote-add --no-gpg-verify test "file://$tmp/$remote/repo" || return 1
	flatpak --user update --noninteractive --appstream test || return 1
	without_summary=$(flatpak_key "$flow" remote_without_summary)
	if [ -n "$without_summary" ]; then
		# remote-add wants the summary, so it goes after
		cp -r "$tmp/$remote/repo" "$tmp/$without_summary" || return 1
		flatpak --user remote-add --no-gpg-verify "$without_summary" "file://$tmp/$without_summary" || return 1
		rm -rf "$tmp/$without_summary"/summar* || return 1
	fi
	without_id=$(flatpak_key "$flow" component_without_id)
	if [ -n "$without_id" ]; then
		catalogue=$XDG_DATA_HOME/flatpak/appstream/test/$(flatpak --default-arch)/active/appstream.xml.gz
		zcat "$catalogue" >"$tmp/catalogue.xml" || return 1
		sed -i "s|</components>|<component type=\"desktop\"><id/><name>$without_id</name><summary>$without_id</summary></component>&|" "$tmp/catalogue.xml" || return 1
		grep -q "<id/><name>$without_id<" "$tmp/catalogue.xml" || return 1
		# replaced and not written to, as flatpak may share the file
		gzip -c "$tmp/catalogue.xml" >"$catalogue.new" && mv -f "$catalogue.new" "$catalogue" || return 1
	fi
	for id in $(flatpak_key "$flow" installed); do
		flatpak --user install --noninteractive test "$id" || return 1
	done
	bundle=$(flatpak_key "$flow" bundle)
	if [ -n "$bundle" ]; then
		flatpak --user install --noninteractive --bundle "$here/../../plugins/flatpak/tests/$bundle" || return 1
	fi
	ref=$(flatpak_key "$flow" flatpakref)
	if [ -n "$ref" ]; then
		tar -C "$tmp" -xzf "$here/../../plugins/flatpak/tests/flatpakrepos.tar.gz" "$ref/repo" || return 1
		printf '[Flatpak Repo]\nTitle=Runtimes\nUrl=%s\n' "file://$tmp/$remote/repo" >"$tmp/runtimes.flatpakrepo"
		cat >"$tmp/chiron.flatpakref" <<-EOF
		[Flatpak Ref]
		Title=Chiron
		Name=org.test.Chiron
		Branch=master
		Url=file://$tmp/$ref/repo
		SuggestRemoteName=extra
		IsRuntime=false
		EOF
		if [ "$(flatpak_key "$flow" flatpakref_without_runtime_repo)" != true ]; then
			echo "RuntimeRepo=file://$tmp/runtimes.flatpakrepo" >>"$tmp/chiron.flatpakref"
		fi
	fi

	export GS_TEST_FLATPAK_METADATA_DELAY_MS GS_TEST_FLATPAK_LIST_DELAY_MS GS_TEST_FLATPAK_INSTALL_TAIL_MS
	export GS_TEST_FLATPAK_SILO_REBUILD_MS GS_TEST_FLATPAK_REFRESH_DELAY_MS
	GS_TEST_FLATPAK_METADATA_DELAY_MS=$(flatpak_key "$flow" metadata_delay_ms)
	GS_TEST_FLATPAK_LIST_DELAY_MS=$(flatpak_key "$flow" list_delay_ms)
	GS_TEST_FLATPAK_INSTALL_TAIL_MS=$(flatpak_key "$flow" install_tail_ms)
	GS_TEST_FLATPAK_SILO_REBUILD_MS=$(flatpak_key "$flow" silo_rebuild_ms)
	GS_TEST_FLATPAK_REFRESH_DELAY_MS=$(flatpak_key "$flow" refresh_delay_ms)
	export GNOME_SOFTWARE_PLUGINS_ALLOWLIST=appstream,flatpak,generic-updates,hardcoded-blocklist,os-release,provenance,provenance-license
}

# Gives the flow a system bus of its own, with no service on it. On that of
# the machine, an install from a flow's Flatpak source asks for a password and
# adds the source to the system. The compositor runs already and keeps the bus
# it has.
start_system_bus () {
	local bus
	mapfile -t bus < <(dbus-daemon --config-file="$here/system-bus.conf" --fork --print-address=1 --print-pid=1)
	[ ${#bus[@]} = 2 ] || return 1
	export DBUS_SYSTEM_BUS_ADDRESS=${bus[0]}
	# shellcheck disable=SC2064
	trap "kill ${bus[1]}" EXIT
}

# The value of <key> in the [firmware] group of a flow file, or the default
firmware_key () {
	local value
	value=$(sed -n '/^\[firmware\]/,/^\[/p' "$1" | sed -n "s/^$2=//p" | head -1)
	echo "${value:-$3}"
}

# Every flow gets a mokutil and a pkexec of its own, first in its PATH, so
# that no flow can read or change the firmware of the machine it runs on, or
# ask the person at it for a password. They answer as the [firmware] group of
# the flow says: secure_boot=true (off without it), key=not-enrolled, pending,
# enrolled or missing (the state of the key of DKMS; missing without it) and
# pkexec=ok, dismissed (the person closes the password window) or fails. A
# pkexec which is let through does what the store's helper asks the firmware
# for: the key is pending from then on.
setup_firmware () {
	local flow=$1 bin=$2/bin answer
	mkdir -p "$bin"
	if [ "$(firmware_key "$flow" secure_boot false)" = true ]; then
		echo 'SecureBoot enabled' >"$bin/secure-boot"
	else
		echo 'SecureBoot disabled' >"$bin/secure-boot"
	fi
	case $(firmware_key "$flow" key missing) in
	not-enrolled) answer='is not enrolled' ;;
	pending) answer='is already in the enrollment request' ;;
	enrolled) answer='is already enrolled' ;;
	*) answer='' ;;
	esac
	echo "$answer" >"$bin/key"
	firmware_key "$flow" pkexec ok >"$bin/pkexec-answer"
	cat >"$bin/mokutil" <<-'EOF'
	#!/bin/sh
	# The mokutil of a flow test (tests/flows/run.sh).
	here=$(dirname "$0")
	case "$1" in
	--sb-state) cat "$here/secure-boot" ;;
	--test-key)
		answer=$(cat "$here/key")
		if [ -n "$answer" ]; then
			echo "$2 $answer"
		else
			echo "Failed to get file status, $2"
		fi
		;;
	*) exit 1 ;;
	esac
	EOF
	cat >"$bin/pkexec" <<-'EOF'
	#!/bin/sh
	# The pkexec of a flow test (tests/flows/run.sh): it runs nothing.
	here=$(dirname "$0")
	case $(cat "$here/pkexec-answer") in
	dismissed) exit 126 ;;
	fails)
		echo 'mokutil did not take the key: Failed to enroll new keys' >&2
		exit 1
		;;
	esac
	echo 'is already in the enrollment request' >"$here/key"
	EOF
	chmod +x "$bin/mokutil" "$bin/pkexec"
	PATH=$bin:$PATH
	# the desktop whose restart is one call to the session manager, which a
	# flow's own session bus does not have: no flow can restart the machine
	export XDG_CURRENT_DESKTOP=GNOME
}

# Inside the session of one flow: start the app with the flow's catalogue and
# script, wait for it to quit, and keep its trace and stderr.
run_one () {
	local flow=$1 name tmp rc
	name=$(basename "$flow" .flow)
	# never on the machine's: without one of its own, the flow fails
	start_system_bus || {
		echo "run.sh: the flow's system bus did not start" >&2
		echo 125 >"$log/$name.rc"
		return 0
	}
	tmp=$(mktemp -d /tmp/gs-flow-XXXXXX)
	export XDG_CONFIG_HOME=$tmp/config XDG_CACHE_HOME=$tmp/cache XDG_DATA_HOME=$tmp/data
	mkdir -p "$XDG_CONFIG_HOME/glib-2.0/settings" "$XDG_DATA_HOME/applications"

	# It is between 12 and 1 pm for the app, at any time of the day: the
	# update monitor does not check for updates before 6 am, and up to
	# 11 am it depends on a random number.
	TZ=$(printf 'FLOW%+d' $(($(date -u +%-H) - 12)))
	export TZ

	# No automatic downloads, no reviews from the network, no first-run
	# dialog, and no background check for updates unless the flow asks.
	cat >"$XDG_CONFIG_HOME/glib-2.0/settings/keyfile" <<-EOF
	[org/gnome/software]
	download-updates=false
	first-run=false
	review-server=''
	check-timestamp=int64 $(date +%s)
	EOF
	# and the flow's own [settings], such as a packaging-format-preference
	sed -n '/^\[settings\]$/,/^\[/{/^\[/d;/^#/d;/^$/d;p}' "$flow" >>"$XDG_CONFIG_HOME/glib-2.0/settings/keyfile"
	export GSETTINGS_BACKEND=keyfile

	export GS_TEST_APPSTREAM_XML='<?xml version="1.0"?><components version="0.14" origin="flow-tests"/>'
	if grep -q '^\[flatpak\]' "$flow"; then
		setup_flatpak "$flow" "$tmp" >"$log/$name.setup" 2>&1 || {
			echo 125 >"$log/$name.rc"
			rm -rf "$tmp"
			return 0
		}
	else
		# The catalogue is the part of the flow file from [catalog] on;
		# its files, such as screenshots, are named from the flow's
		# directory.
		sed -n '/^\[catalog\]/,$p' "$flow" >"$tmp/catalog.ini"
		export GS_TEST_DUMMY_CATALOG=$tmp/catalog.ini
		GS_TEST_DUMMY_CATALOG_DIR=$(dirname "$(readlink -f "$flow")")
		export GS_TEST_DUMMY_CATALOG_DIR
		export GNOME_SOFTWARE_PLUGINS_ALLOWLIST=appstream,dummy-catalog,generic-updates,hardcoded-blocklist,os-release,provenance,provenance-license
	fi
	setup_firmware "$flow" "$tmp"
	export GS_UI_TRACE=$log/$name.jsonl GS_UI_SCRIPT=$flow
	# a script which names the directory of this run is run from there
	if grep -q '^[^#]*@TMP@' "$flow"; then
		sed "s|@TMP@|$tmp|g" "$flow" >"$tmp/script.flow"
		GS_UI_SCRIPT=$tmp/script.flow
	fi
	unset GS_TEST_DUMMY_ENABLE G_MESSAGES_DEBUG http_proxy https_proxy HTTP_PROXY HTTPS_PROXY

	timeout -s ABRT "$(awk "BEGIN { print int(120 * ${FLOW_TIME_SCALE:-1}) }")" \
		"${GS_BIN:-gnome-software}" --verbose >"$log/$name.out" 2>"$log/$name.err"
	rc=$?
	echo "$rc" >"$log/$name.rc"
	rm -rf "$tmp"
	return 0
}

if [ -n "${one:-}" ]; then
	run_one "$one"
	exit 0
fi

[ ${#flows[@]} -gt 0 ] || { echo "usage: run.sh [--log DIR] (--all | FLOW...)" >&2; exit 2; }

# Whether a report fails only on the frame budget (I5)
i5_only () {
	[ "$(head -1 "$1")" = FAIL ] && ! tail -n +2 "$1" | grep -v -e '^I5:' -e '^$' -q
}

# Runs the flow $path in a session of its own and checks its trace: sets
# result, rc and secs
run_check () {
	local start replay_opt=
	start=$(date +%s.%N)
	# shellcheck disable=SC2086
	${FLOW_SESSION_WRAPPER:-dbus-run-session --} "$0" --log "$log" --one "$path" >"$log/$name.session" 2>&1
	# LC_ALL=C: with a decimal comma, the sum of two times would be wrong
	secs=$(LC_ALL=C awk "BEGIN { printf \"%.1f\", $(date +%s.%N) - $start }")
	# the store's message log, replayed through the reducer (flow-replay.c)
	if [ -n "${FLOW_REPLAY:-}" ] && [ -x "$FLOW_REPLAY" ]; then
		"$FLOW_REPLAY" "$log/$name.jsonl" >"$log/$name.replay" 2>&1
		replay_opt="--replay $log/$name.replay"
	fi
	# shellcheck disable=SC2086
	result=$(python3 "$here/check.py" --flow "$path" --trace "$log/$name.jsonl" \
		--stderr "$log/$name.err" --rc "$(cat "$log/$name.rc" 2>/dev/null || echo 125)" \
		--report "$log/$name.report" $replay_opt)
	rc=$?
}

fail=0 total_start=$(date +%s.%N)
: >"$log/results.tsv"
for f in "${flows[@]}"; do
	path=$(flow_path "$f")
	if [ -z "$path" ] || [ ! -f "$path" ]; then
		echo "flow: no such flow '$f'"
		fail=1
		continue
	fi
	name=$(basename "$path" .flow)
	run_check
	# A frame over the budget can be a slow moment of the machine, which
	# the flows share with whatever else runs. A flow which fails only on
	# that (I5) runs once more, and is FLAKY if it passes then; a slow frame
	# which the code causes fails both runs. The first run's files are kept
	# as <flow>.try1.*.
	if [ $rc != 0 ] && [ -z "${FLOW_NO_RETRY:-}" ] && i5_only "$log/$name.report"; then
		for ext in setup session jsonl out err rc replay report; do
			[ ! -f "$log/$name.$ext" ] || mv "$log/$name.$ext" "$log/$name.try1.$ext"
		done
		first_secs=$secs
		run_check
		secs=$(LC_ALL=C awk "BEGIN { printf \"%.1f\", $first_secs + $secs }")
		if [ $rc = 0 ]; then
			result=FLAKY
			sed -n 's/^I5: a frame/I5 (first run): a frame/p' "$log/$name.try1.report" >>"$log/$name.report"
		fi
	fi
	printf 'flow: %-8s %-28s %6ss\n' "$result" "$name" "$secs"
	if [ $rc = 0 ]; then
		grep '^I5' "$log/$name.report" | sed 's/^/flow:   /'
	else
		sed 's/^/flow:   /' "$log/$name.report" | head -40
	fi
	printf 'flow:%s\t%s\t%ss\n' "$name" "$result" "$secs" >>"$log/results.tsv"
	[ $rc = 0 ] || fail=1
done
total=$(LC_ALL=C awk "BEGIN { printf \"%.1f\", $(date +%s.%N) - $total_start }")
echo "flow: ${#flows[@]} flows in ${total}s, log $log"
exit $fail
