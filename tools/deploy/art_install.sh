# Runs on the server for tools/deploy/publish_rosters.ps1: installs the uploaded picture
# packs (the new chunks and every index file) into the served folder so a launcher
# mid-sync never gets a 404. Chunk files no index lists, old or new, go first (the
# previous publish's leftovers), the new chunks arrive next and the index files switch
# last; the chunks they stop listing stay until the next publish.
#
#   sh art_install.sh <served folder> <uploaded folder>
set -e
art=$1 new=$2
mkdir -p "$art"
cd "$art"
listed=$(cat ./*.json "$new"/*.json 2>/dev/null | grep -o '"file": *"[^"]*"' | sed 's/.*"\([^"]*\)"$/\1/')
for f in *.nhlpack *.nhlpack.gz; do
    if [ -e "$f" ] && ! printf '%s\n' "$listed" | grep -qxF "${f%.gz}"; then rm -f "$f"; fi
done
for f in "$new"/*.nhlpack "$new"/*.nhlpack.gz; do
    if [ -e "$f" ]; then mv -f "$f" .; fi
done
# An option the publish no longer has disappears with the switch.
for f in option-*.json; do
    if [ -e "$f" ] && [ ! -e "$new/$f" ]; then rm -f "$f"; fi
done
for f in "$new"/*.json; do
    b=$(basename "$f")
    mv -f "$f" "$b.new"
    mv -f "$b.new" "$b"
done
