#!/bin/bash
# Scarica gli header pubblici di VLC 3.0.x (LGPL-2.1+) dal mirror GitHub
# ufficiale di VideoLAN, seguendo ricorsivamente gli #include <vlc_*.h>.
# Uso: ./fetch-sdk.sh   (crea sdk/include)
set -e
cd "$(dirname "$0")"
B=https://raw.githubusercontent.com/videolan/vlc/3.0.x/include
queue=(vlc_common.h vlc_plugin.h vlc_access.h vlc_block.h vlc_dialog.h)
declare -A seen
mkdir -p sdk/include
while [ ${#queue[@]} -gt 0 ]; do
	h=${queue[0]}; queue=("${queue[@]:1}")
	[ -n "${seen[$h]}" ] && continue
	seen[$h]=1
	code=$(curl -s -o "sdk/include/$h" -w "%{http_code}" "$B/$h")
	if [ "$code" != 200 ]; then echo "errore $code: $h" >&2; rm -f "sdk/include/$h"; exit 1; fi
	for inc in $(grep -oE '#\s*include\s*[<"]vlc_[^>"]+[>"]' "sdk/include/$h" |
		     sed -E 's/.*[<"](.*)[>"]/\1/'); do
		queue+=("$inc")
	done
done
echo "header VLC 3.0.x in sdk/include: ${#seen[@]} file"
