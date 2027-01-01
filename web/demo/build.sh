#!/bin/sh
# Builds the demo into web/demo/dist. Needs blood and wasm-ld from LLVM
# (BLOOD_WASM_LD names it when it is not on the path). Then serve the folder:
#   python -m http.server -d web/demo/dist
set -e
cd "$(dirname "$0")/../.."
mkdir -p web/demo/dist
blood build web/demo --release --target wasm32-unknown-unknown --emit cdylib --opt 3 -o web/demo/dist/demo.wasm
cp web/page.js web/demo/index.html fonts/Inter-Regular.ttf fonts/JetBrainsMonoNL-Regular.ttf web/demo/dist/
