# Runs on the server for tools/deploy/publish_update.ps1: hard-links the files a new
# release has unchanged from the live one (not uploaded again) into the new release's
# folder, with their .gz copies, so its URLs and manifest are as with a full upload.
#
#   sh link_kept.sh <live release folder> <new release folder> <list: one path a line>
set -e
from=$1 to=$2
while IFS= read -r p; do
    [ -n "$p" ] || continue
    mkdir -p "$(dirname "$to/$p")"
    ln -f "$from/$p" "$to/$p"
    if [ -f "$from/$p.gz" ]; then ln -f "$from/$p.gz" "$to/$p.gz"; fi
done < "$3"
