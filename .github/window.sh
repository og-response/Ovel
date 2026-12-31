#!/usr/bin/env bash
# window.sh GALLERY PNG: opens the gallery in a window, takes a picture of the
# screen after a few seconds, and fails if the program is gone by then.
set -euo pipefail
"$1" --window &
pid=$!
sleep 5
case $(uname -s) in
  Linux) import -window root "$2" ;;
  Darwin) screencapture -x "$2" ;;
  *)
    powershell -NoProfile -Command "
      \$ErrorActionPreference = 'Stop'
      Add-Type -AssemblyName System.Windows.Forms, System.Drawing
      \$b = [System.Windows.Forms.SystemInformation]::VirtualScreen
      \$i = New-Object System.Drawing.Bitmap \$b.Width, \$b.Height
      [System.Drawing.Graphics]::FromImage(\$i).CopyFromScreen(\$b.Location, [System.Drawing.Point]::Empty, \$b.Size)
      \$i.Save('$(cygpath -w "$PWD/$2")')"
    ;;
esac
if ! kill -0 "$pid" 2>/dev/null; then
  code=0; wait "$pid" || code=$?
  echo "::error::The gallery closed by itself, with code $code"
  exit 1
fi
kill "$pid"
