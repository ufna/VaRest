#!/usr/bin/env bash
# Only public site inputs come from GitHub. All Python runs from operator-installed copies.
set -euo pipefail
lib=/usr/local/lib/varest-site
root=/var/www/varest.ufna.dev
cd /var/lib/varest-site
export GIT_TERMINAL_PROMPT=0 GIT_LFS_SKIP_SMUDGE=1
if [[ ! -d source.git ]]; then
    git clone -q --bare --single-branch --no-tags --filter=blob:none --depth=1 \
        -b develop https://github.com/ufna/VaRest.git source.git
fi
git -C source.git fetch -q --depth=1 --no-tags origin develop
rev=$(git -C source.git rev-parse FETCH_HEAD)
inputs=$(git -C source.git rev-parse "$rev:site" "$rev:Tools/web-release.js")
if [[ -f $root/current/index.html && -f $root/current/play/duo/index.html && -f published ]] &&
   [[ $(cat published) == "$inputs" ]]; then
    exit 0
fi

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
git -C source.git archive --format=zip -o "$work/inputs.zip" "$rev" site Tools/web-release.js
python3 -IB -m zipfile -e "$work/inputs.zip" "$work"
install -m 0644 "$lib"/{package_site.py,web_release.py} "$work/Tools/"
python3 -IB "$work/Tools/package_site.py" --site-only
python3 -IB "$lib/publish.py" "$work/Artifacts/VaRest2-site.zip"
printf '%s\n' "$inputs" > published
echo "Homepage from $rev"
