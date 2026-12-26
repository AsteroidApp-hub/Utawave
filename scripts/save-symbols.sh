#!/usr/bin/env bash
# リリース後に、クラッシュレポートの「位置 → 関数・行」の解決に使うファイル (Windows の PDB と Mac の dSYM) を
# CI の artifact から取得し、リポジトリ直下の Symbols/ (gitignore 済・Dropbox バックアップ) へ
# 永久保管する。CI artifact は 90 日で消えるため、リリースのたびに 1 回実行すること。
#
# 使い方:
#   ./scripts/save-symbols.sh            # CMakeLists の VERSION を使う
#   ./scripts/save-symbols.sh 0.3.0      # バージョン明示
#
# 前提: gh CLI が AsteroidApp-hub にログイン済み。release-build.yml が version=<VER> で成功していること。
set -euo pipefail

REPO="AsteroidApp-hub/Utawave"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

VER="${1:-}"
if [ -z "$VER" ]; then
  VER=$(grep -m1 -E 'project\(Utawave VERSION' "$ROOT/CMakeLists.txt" | sed -E 's/.*VERSION ([0-9.]+).*/\1/')
fi
[ -n "$VER" ] || { echo "エラー: バージョンを判定できません。引数で指定してください (例: 0.3.0)" >&2; exit 1; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# fetch <artifact 名> <一時フォルダ> : その artifact を持つ最新 (未期限切れ) の run から取る
fetch() {
  local rid
  rid=$(gh api "repos/$REPO/actions/artifacts?name=$1&per_page=100" \
    --jq '[.artifacts[] | select(.expired==false)] | sort_by(.created_at) | last | .workflow_run.id // empty')
  if [ -z "$rid" ]; then
    echo "エラー: artifact '$1' が見つかりません (未ビルド、または 90 日で期限切れ)。" >&2
    echo "  → Actions タブで release-build.yml を version=$VER で実行してから再実行してください。" >&2
    return 1
  fi
  echo "$1 を run $rid から DL 中..."
  gh run download "$rid" -R "$REPO" -n "$1" -D "$2"
}

failed=0
WIN="$ROOT/Symbols/Utawave-${VER}-Windows-x64"
if fetch "Utawave-${VER}-Windows-x64-pdb" "$tmp/win"; then
  mkdir -p "$WIN"
  cp "$tmp/win/Utawave.pdb" "$tmp/win/Utawave.exe" "$WIN"/
  echo "保管しました: $WIN"; ls -lh "$WIN"
else failed=1; fi

MAC="$ROOT/Symbols/Utawave-${VER}-macOS"
if fetch "Utawave-${VER}-macOS-dSYM" "$tmp/mac"; then
  mkdir -p "$MAC"
  ditto -x -k "$tmp/mac/Utawave.dSYM.zip" "$MAC"
  echo "保管しました: $MAC"; dwarfdump --uuid "$MAC/Utawave.dSYM"
else failed=1; fi

echo "※ どちらも、そのビルドの配布物とだけ一致します。リリースごとに保管してください。"
exit $failed
