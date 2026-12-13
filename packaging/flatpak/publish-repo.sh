#!/usr/bin/env bash
# Adds a flatpak-builder build of Vantise to the update repo that Flatpak
# installs follow (a GPG-signed OSTree repo, served from GitHub Pages), and
# writes the files that point Flatpak at it.
#
#   publish-repo.sh <built repo> <site dir> <gpg key id> <site url>
#
# <built repo>  flatpak-builder's --repo output.
# <site dir>    the site to update: its repo/ keeps earlier releases (the
#               last few, pruned), or it's created.
# GNUPGHOME must hold the signing key. BRANCH (default stable) is the branch
# published; SRC_BRANCH (default: the same) is the one taken from the build.
# Only the app and its translations are published, not the debug symbols.
set -euo pipefail
src=$1 site=$2 key=$3 url=${4%/}
branch=${BRANCH:-stable}
src_branch=${SRC_BRANCH:-$branch}
here=$(cd "$(dirname "$0")" && pwd)
app=io.github.bizeemark.Vantise
repo="$site/repo"
sign=(--gpg-sign="$key" --gpg-homedir="$GNUPGHOME")

mkdir -p "$site"
if [ ! -f "$repo/config" ]; then
    if command -v ostree >/dev/null; then
        ostree --repo="$repo" init --mode=archive-z2
    else # flatpak-builder's own repo, emptied of its refs
        cp -a "$src" "$repo"
        find "$repo/refs/heads" -type f -delete
    fi
fi
# A repo restored from the gh-pages branch lacks OSTree's empty folders (git
# keeps no empty directories), and flatpak build-update-repo fails without them.
mkdir -p "$repo"/{objects,refs/heads,refs/mirrors,refs/remotes,state,tmp/cache,extensions}

refs=()
for kind in "app/$app" "runtime/$app.Locale"; do
    if [ -f "$src/refs/heads/$kind/x86_64/$src_branch" ]; then
        refs+=("$kind/x86_64/$branch")
        flatpak build-commit-from "${sign[@]}" --no-update-summary --src-repo="$src" \
            --src-ref="$kind/x86_64/$src_branch" "$repo" "$kind/x86_64/$branch"
    fi
done
[ ${#refs[@]} -gt 0 ] || { echo "no $app build on branch $src_branch in $src" >&2; exit 1; }

# Keep the last three releases, with deltas so an update downloads a few
# files rather than thousands.
flatpak build-update-repo "${sign[@]}" --title=Vantise --default-branch="$branch" \
    --generate-static-deltas --prune --prune-depth=3 "$repo"

gpgkey=$(base64 -w0 "$here/vantise-repo.gpg")
cat > "$site/vantise.flatpakrepo" <<EOF
[Flatpak Repo]
Title=Vantise
Url=$url/repo/
Homepage=https://github.com/bizeemark/vantise
Comment=Vantise releases
DefaultBranch=$branch
GPGKey=$gpgkey
EOF
cat > "$site/vantise.flatpakref" <<EOF
[Flatpak Ref]
Title=Vantise
Name=$app
Branch=$branch
Url=$url/repo/
SuggestRemoteName=vantise
RuntimeRepo=https://dl.flathub.org/repo/flathub.flatpakrepo
IsRuntime=false
GPGKey=$gpgkey
EOF
cat > "$site/index.html" <<EOF
<!doctype html>
<meta charset="utf-8">
<title>Vantise Flatpak repo</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>body{font:16px/1.5 system-ui,sans-serif;max-width:46rem;margin:2rem auto;padding:0 1rem}
code,pre{background:#f2f2f2;border-radius:4px;padding:.1em .3em}pre{padding:.8em;overflow:auto}</style>
<h1>Vantise Flatpak repo</h1>
<p>Install Vantise so that Flatpak (and Discover or GNOME Software) keeps it up to date:</p>
<pre>flatpak install --user $url/vantise.flatpakref</pre>
<p>Or add the repo, then install from it:</p>
<pre>flatpak remote-add --user --if-not-exists vantise $url/vantise.flatpakrepo
flatpak install --user vantise $app</pre>
<p>Releases and source: <a href="https://github.com/bizeemark/vantise">github.com/bizeemark/vantise</a></p>
EOF
echo "published ${refs[*]} to $repo"
