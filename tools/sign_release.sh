#!/usr/bin/env bash
# Signs the files of a release for the Windows updater (client/update_signature.h).
#
#   tools/sign_release.sh keygen ~/ecps_release_key.pem      once. Prints the public key for client/update_signature.h
#   tools/sign_release.sh public ~/ecps_release_key.pem      prints it again
#   tools/sign_release.sh sign ~/ecps_release_key.pem ecps_v1.2.80.7z ecps_update_1.2.79_to_1.2.80.bin
#
# sign writes <file>.sig next to each, upload them with the files. Keep the key off GitHub and have a copy of it: clients
# with the public key take no update without it. Needs OpenSSL 3
set -euo pipefail

usage() { sed -n '2,9p' "$0" >&2; exit 1; }
[[ $# -ge 2 ]] || usage
command=$1 key=$2
shift 2

public_hex() { openssl pkey -in "$key" -pubout -outform DER | tail -c 32 | od -An -v -tx1 | tr -d ' \n'; echo; }

case $command in
  keygen)
    [[ ! -e $key ]] || { echo "$key exists already" >&2; exit 1; }
    (umask 077; openssl genpkey -algorithm ed25519 -out "$key")
    public_hex
    ;;
  public) public_hex ;;
  sign)
    [[ $# -ge 1 ]] || usage
    message=$(mktemp)
    trap 'rm -f "$message"' EXIT
    for file in "$@"; do
      sum=$(openssl dgst -sha256 -r "$file")
      printf 'ecps update 1\n%s\n%s\n' "$(basename "$file")" "${sum%% *}" > "$message"
      openssl pkeyutl -sign -rawin -inkey "$key" -in "$message" -out "$file.sig"
      openssl pkeyutl -verify -rawin -inkey "$key" -in "$message" -sigfile "$file.sig" > /dev/null
      echo "$file.sig"
    done
    ;;
  *) usage ;;
esac
