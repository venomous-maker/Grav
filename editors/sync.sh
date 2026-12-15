#!/usr/bin/env bash
# Regenerates the TextMate grammar and refreshes the copies bundled into each
# editor package, so every editor ships the same index and highlighting.
set -euo pipefail
cd "$(dirname "$0")"
python3 grammar/build.py
{ echo "// NOTE: copy of editors/lsp/grav-index.js, bundled so the packaged .vsix is self-contained (editors/sync.sh)."
  cat lsp/grav-index.js; } > vscode/grav-index.js
echo "synced vscode/grav-index.js"
{ echo "// NOTE: copy of editors/lsp/grav-template.js, bundled so the packaged .vsix is self-contained (editors/sync.sh)."
  cat lsp/grav-template.js; } > vscode/grav-template.js
echo "synced vscode/grav-template.js"
cp vscode/template-language-configuration.json jetbrains/textmate/
echo "synced jetbrains/textmate/template-language-configuration.json"
mkdir -p nvim/lua/grav/server
cp lsp/server.js lsp/grav-index.js lsp/grav-template.js nvim/lua/grav/server/
echo "synced nvim/lua/grav/server (the language server Neovim starts)"
