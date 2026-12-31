#!/bin/sh
# Compile quad.hlsl into shaders.h with the Windows SDK's fxc. Run it after
# a change to quad.hlsl; shaders.h is committed, so a build needs no fxc.
set -e
cd "$(dirname "$0")"
FXC=${FXC:-$(ls "/c/Program Files (x86)/Windows Kits/10/bin/"*/x64/fxc.exe | tail -n 1)}
out=shaders.h
tmp=$(mktemp -d)
printf '// Made by shaders.sh from quad.hlsl. Do not edit.\n' > "$out"
for entry in vs_quad:vs_5_0 ps_quad:ps_5_0 vs_full:vs_5_0 ps_composite:ps_5_0 ps_turned:ps_5_0 ps_shrink:ps_5_0 ps_across:ps_5_0 ps_down:ps_5_0; do
    name=${entry%%:*}
    profile=${entry#*:}
    "$FXC" //nologo //O3 //Qstrip_debug //Qstrip_reflect //T "$profile" //E "$name" //Vn "g_$name" //Fh "$tmp/$name.h" quad.hlsl > /dev/null
    sed -n '/^const BYTE/,/^};/p' "$tmp/$name.h" >> "$out"
done
rm -rf "$tmp"
