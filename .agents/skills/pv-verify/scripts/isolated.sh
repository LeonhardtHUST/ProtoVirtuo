#!/usr/bin/env bash
# Linux non-GUI tests only. Preserve the command's exit code and the caller's HOME.
set -euo pipefail
if (( $# == 0 )); then
  echo 'usage: bash isolated.sh COMMAND [ARG ...]' >&2
  exit 2
fi
umask 077
root=$(mktemp -d /tmp/pv-domain.XXXXXXXX)
trap 'rm -rf -- "$root"' EXIT
for key in XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME XDG_RUNTIME_DIR \
           PV_DATA_DIR PV_DOCUMENT_OPERATIONS_DIR DE_HISTORY_DIR DE_PARTS_DIR DE_LIVE_DIR; do
  mkdir "$root/$key"
  export "$key=$root/$key"
done
export DE_NO_LIVE=1 SDL_VIDEO_DRIVER=dummy
"$@"
