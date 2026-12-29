#!/bin/bash
# nix/start.sh: which version `ecps` starts after an update in the app. No Nix needed, the packages are made up
set -e
here=$(cd "$(dirname "$0")" && pwd); t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
export HOME="$t/a home"; unset XDG_DATA_HOME ECPS_INSTALLED
data="$HOME/.local/share/ecps"; mkdir -p "$data"
package() { # name, ecps_time, fan_time (none: a version from before they were written)
  local p=$t/$1; rm -rf "$p"; mkdir -p "$p/bin" "$p/libexec" "$p/share/ecps"
  { printf 'ecps=%040d\nfan=%040d\n' 1 2; [ -z "$2" ] || printf 'ecps_time=%s\nfan_time=%s\n' "$2" "$3"; } > "$p/share/ecps/build-info"
  sed -e "s|@shell@|$BASH|" -e "s|@out@|$p|g" "$here/../nix/start.sh" > "$p/bin/ecps"
  printf '#!%s\necho "%s in $PWD:" "$@"\n' "$BASH" "$1" > "$p/libexec/ecps"
  chmod +x "$p/bin/ecps" "$p/libexec/ecps"
}
bad=0
check() { # what, the version that should start
  local got; got=$("$t/installed/bin/ecps" "a b" c 2>&1) || true
  if [ "$got" = "$2 in $data: a b c" ] && [ "$(readlink "$data/build-info")" = "$t/$2/share/ecps/build-info" ]; then echo "  ok      $1"
  else echo "  FAILED  $1: $got"; bad=1; fi
}
echo "the version that starts on Nix"
package installed 200 50; check "without an update the installed one" installed
ln -sfn "$t/update" "$data/ecps_update_result"
check "a link to an update that is gone: the installed one" installed
package update 300 40; check "a newer update" update
ECPS_INSTALLED=1 check "not when the installed one is asked for" installed
package update 200 60; check "an update with only a newer fan" update
package update 200 50; check "the same version: the installed one" installed
package update 100 90; check "installed one upgraded since: the installed one" installed
package update; check "an update from before the times: the installed one" installed
package update 300 40; chmod -x "$t/update/libexec/ecps"; check "a broken update: the installed one" installed
package update 300 x; check "a newer update with a broken fan time" update
package update "3 0" 60; check "a broken time: the installed one" installed
package installed 0 0; package update 300 40; check "a build of changed files: itself" installed
package installed 200 50; package update 300 40
got=$("$t/update/bin/ecps"); case $got in "update in "*) echo "  ok      the update starts itself, no loop" ;; *) echo "  FAILED  loop: $got"; bad=1 ;; esac
[ $bad = 0 ]
