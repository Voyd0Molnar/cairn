#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Tests packaging/bin/cairn-system-libs (its path is the argument) with Steam's command lines.
set -u
script=$1
failed=0
check() { # what, expected, got
    if [ "$2" != "$3" ]; then
        printf 'FAIL %s\n  want %s\n  got  %s\n' "$1" "$2" "$3"
        failed=1
    fi
}
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
show="$dir/my launcher" # prints its arguments, one in brackets each
printf '#!/bin/sh\nprintf "[%%s]" "$@"\n' > "$show"
chmod +x "$show"
run() { sh "$script" "$@" 2>/dev/null; }
R="/a b/common/SteamLinuxRuntime"

check sniper "[--][reaper][AppId=1][--][/g/my game][-x][--][y z]" \
    "$(run "$show" -- reaper AppId=1 -- "${R}_sniper/_v2-entry-point" --verb=waitforexitandrun -- "/g/my game" -x -- "y z")"
check "scout in soldier" "[--][/g/game]" \
    "$(run "$show" -- "${R}_soldier/_v2-entry-point" --verb=run -- "$R/scout-on-soldier-entry-point-v2" -- /g/game)"
check "wrapper in between" "[gamemoderun][/g/game][]" \
    "$(run "$show" gamemoderun "${R}_sniper/_v2-entry-point" --verb=run -- /g/game "")"
check "no container" "[--][/g/game][a*b]" "$(run "$show" -- /g/game 'a*b')"
check "unknown form is left" "[${R}_sniper/_v2-entry-point][/g/game]" "$(run "$show" "${R}_sniper/_v2-entry-point" /g/game)"
check "Proton is left" "[${R}_sniper/_v2-entry-point][--][/p/proton][run][g.exe]" \
    "$(run "$show" "${R}_sniper/_v2-entry-point" -- /p/proton run g.exe)"
check "library path" "/mine:/other" \
    "$(LD_LIBRARY_PATH=/s/ubuntu12_32/steam-runtime/lib:/mine::/s/ubuntu12_64:/other run sh -c 'echo "$LD_LIBRARY_PATH"')"
check "library path gone" "unset" \
    "$(LD_LIBRARY_PATH=/s/ubuntu12_32/steam-runtime/lib run sh -c 'echo "${LD_LIBRARY_PATH-unset}"')"
run sh -c 'exit 7'
check "exit code" 7 $?
run
check "no command" 2 $?
exit $failed
