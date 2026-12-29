#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
commit=93c601f898e96996250b66547a3c79762ce7e539
sha=ae913de062335d543a96c676fc47ff8457de8002b0781b62a3cad020a0437262
archive=.cache/lampsmart.tar.gz
dir=.cache/esp-lampsmart-ble
mkdir -p "$dir"
if [[ ! -s "$archive" ]]; then
    curl --fail --location --retry 2 --output "$archive.part" \
        "https://codeload.github.com/QB4-dev/esp-lampsmart-ble/tar.gz/$commit"
    mv "$archive.part" "$archive"
fi
echo "$sha  $archive" | sha256sum --check
tar -xzf "$archive" --strip-components=1 -C "$dir" \
    "esp-lampsmart-ble-$commit/"{CMakeLists.txt,include,src}
# Normalize upstream CRLF before applying the pinned LampSmart Pro changes.
sed -i 's/\r$//' "$dir/src/lampsmart_ble.c" "$dir/include/lampsmart_ble.h"
patch --batch --forward --fuzz=0 -p1 -d "$dir" < scripts/lampsmart-pro.patch
