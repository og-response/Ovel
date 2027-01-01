#!/bin/sh
# Builds the page with the calm look into web/calm/dist. Needs blood and
# wasm-ld from LLVM (BLOOD_WASM_LD names it when it is not on the path).
# Then serve the folder:
#   python -m http.server -d web/calm/dist
set -e
cd "$(dirname "$0")/../.."
mkdir -p web/calm/dist
blood build web/calm --release --target wasm32-unknown-unknown --emit cdylib --opt 3 -o web/calm/dist/calm.wasm
cp web/page.js web/calm/index.html fonts/Inter-Regular.ttf fonts/Inter-SemiBold.ttf fonts/JetBrainsMonoNL-Regular.ttf web/calm/dist/
