#!/usr/bin/env bash
# Upload a packaged release or one media file using the operator's SSH alias.
set -euo pipefail
host=${1:?Usage: deploy.sh SSH_HOST FILE}
file=${2:?Specify VaRest2-site.zip or a promo file}
name=$(basename -- "$file")
[[ -f $file && ! -L $file && $name =~ ^[a-zA-Z0-9_][a-zA-Z0-9._-]*$ ]] || { echo "Invalid upload" >&2; exit 1; }
case "$name" in
    VaRest2-site.zip) mode= ;;
    *.mp4|*.webm|*.webp|*.jpg|*.png) mode=--media ;;
    *) echo "Expected VaRest2-site.zip or a promo asset" >&2; exit 1 ;;
esac
checksum=$(sha256sum < "$file")
ssh -o BatchMode=yes -o StrictHostKeyChecking=yes -- "$host" \
    "sudo -n -u varest-site python3 -IB /usr/local/lib/varest-site/publish.py $mode --receive ${checksum%% *} $name" < "$file"
