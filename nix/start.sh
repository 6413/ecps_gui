#!@shell@
# What `ecps` runs in the Nix package; package.nix fills in the @names@
dir="${XDG_DATA_HOME:-$HOME/.local/share}/ecps"
mkdir -p "$dir"

# "Update" in the app builds the new version beside this one, which can't be changed. One installed with
# `nix profile add` is started again the next time, so it hands over to that update when it is the newer one.
# After `nix profile upgrade` this one can be the newer again. ECPS_INSTALLED=1 starts this one in any case
value() { # file, key: the number in it, else 0
  local line
  while IFS= read -r line; do
    case $line in "$2="*[!0-9]*|"$2=") ;; "$2="*) echo "${line#*=}"; return ;; esac
  done 2>/dev/null < "$1"
  echo 0
}
update=$dir/ecps_update_result
if [ "${ECPS_INSTALLED:-0}" != 1 ] && [ -x "$update/bin/ecps" ] && [ -x "$update/libexec/ecps" ] && [ -r "$update/share/ecps/build-info" ]; then
  mine=@out@/share/ecps/build-info theirs=$update/share/ecps/build-info
  ecps=$(value $mine ecps_time) new_ecps=$(value "$theirs" ecps_time)
  # 0: built from a folder with changes in it, the one who started it wants that one
  if [ "$ecps" != 0 ] && { [ "$new_ecps" -gt "$ecps" ] ||
    { [ "$new_ecps" = "$ecps" ] && [ "$(value "$theirs" fan_time)" -gt "$(value $mine fan_time)" ]; }; }; then
    exec "$(readlink -f "$update")/bin/ecps" "$@"
  fi
fi

# fan loads assets relative to the working directory and writes its settings
# there, so run from a writable per-user dir that links the read-only assets
for f in @out@/share/ecps/*; do ln -sfn "$f" "$dir/"; done
cd "$dir"
exec @out@/libexec/ecps "$@"
