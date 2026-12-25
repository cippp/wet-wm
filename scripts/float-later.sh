#!/bin/sh
# Run by a rule's `spawn` with the client id as the last argument. It reads the
# window's app_id from `state` and adds `rule = <app_id> * float` to the runtime
# rules file, so later windows of the same app float.
#
# In the config:
#   rule = chromium * spawn float-later.sh
#
# Copy this file to `$XDG_CONFIG_HOME/wet/scripts/` (or `~/.config/wet/scripts/`)
# where a bare name in a rule's `spawn` is looked for.
set -eu

id=${1:?usage: float-later.sh <client id>}
runtime=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
state="$runtime/wet/state"
rules="$runtime/wet/rules"

line=$(awk -v id="$id" '$1 == "client" && $2 == id { print; exit }' "$state")
if [ -z "$line" ]; then
	echo "float-later: no client $id in $state" >&2
	exit 1
fi

app_id=$(printf '%s\n' "$line" | awk '
	{
		for (i = 1; i < NF; i++) {
			if ($i == "app_id") {
				print $(i + 1)
				exit
			}
		}
	}')
if [ -z "$app_id" ] || [ "$app_id" = "-" ]; then
	echo "float-later: client $id has no app_id yet" >&2
	exit 1
fi

rule="rule = $app_id * float"
grep -Fxq "$rule" "$rules" 2>/dev/null || printf '%s\n' "$rule" >> "$rules"

# Apply the file now instead of waiting for the one-second watcher tick. A busy
# control channel is not an error here: the watcher still applies it.
if command -v wet >/dev/null 2>&1; then
	wet --tick >/dev/null 2>&1 || true
fi
