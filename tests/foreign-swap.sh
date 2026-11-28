#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Only qualification uses util-linux. The runtime provider receives host I/O.
set -eu
driver=$1
module=$2
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
for page in 4096 8192 16384 32768 65536; do
    for order in little big; do
        file="$work/foreign.$page.$order"
        truncate -s "$((16*page))" "$file"
        chmod 600 "$file"
        number=1
        if [ "$order" = big ]; then number=2; fi
        mkswap --pagesize "$page" --endianness "$order" -L foreign \
            -U 12345678-9abc-4def-a123-456789abcdef "$file" >/dev/null
        "$driver" "$module" "$file" "$page" "$number"
        test "$(blkid -p -s TYPE -o value "$file")" = swap
        test "$(blkid -p -s LABEL -o value "$file")" = 'swap-☃'
        test "$(blkid -p -s UUID -o value "$file")" = 12345678-9abc-4def-a123-456789abcdef
    done
done
