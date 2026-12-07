#!/usr/bin/env bash
# Downloads the dinput8.dll loader from the latest successful CI run on main and puts it at
# src/BioRand.RE0/data/dinput8.dll, where the generator embeds it. For builds that can not
# compile the loader themselves (Linux, macOS). On Windows, src/loader/build.ps1 builds it.
#
# Needs the GitHub CLI (gh), logged in: GitHub only serves workflow artifacts to signed-in users.
#
#   tools/fetch-loader.sh            # latest successful run on main
#   tools/fetch-loader.sh <run id>   # a specific run
set -euo pipefail

repo="${BIORAND_RE0_REPO:-biorand/re0}"
branch="${BIORAND_RE0_BRANCH:-main}"
root="$(cd "$(dirname "$0")/.." && pwd)"
dest="$root/src/BioRand.RE0/data/dinput8.dll"

if ! command -v gh >/dev/null 2>&1; then
    echo "error: the GitHub CLI (gh) is required: https://cli.github.com" >&2
    exit 1
fi

run_id="${1:-}"
if [ -z "$run_id" ]; then
    run_id="$(gh run list -R "$repo" --workflow ci.yml --branch "$branch" --event push --status success \
        --limit 1 --json databaseId --jq '.[0].databaseId')"
fi
if [ -z "$run_id" ] || [ "$run_id" = "null" ]; then
    echo "error: no successful CI run found on $repo $branch" >&2
    exit 1
fi

case "$run_id" in
    *[!0-9]*) echo "error: run id must be a number: $run_id" >&2; exit 1 ;;
esac
# Only take the DLL from a successful run of the CI workflow, and say where it came from.
run_info="$(gh run view "$run_id" -R "$repo" --json conclusion,workflowName,event,headBranch,headSha \
    --jq '[.conclusion, .workflowName, .event, .headBranch, .headSha] | join(" ")')"
read -r conclusion workflow event head_branch head_sha <<<"$run_info"
if [ "$conclusion" != "success" ] || [ "$workflow" != "CI" ]; then
    echo "error: run $run_id is not a successful CI run ($run_info)" >&2
    exit 1
fi
if [ "$event" != "push" ]; then
    echo "warning: run $run_id is a $event run of $head_branch, not a push to $branch" >&2
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
gh run download "$run_id" -R "$repo" --name dinput8 --dir "$tmp"
if [ ! -f "$tmp/dinput8.dll" ]; then
    echo "error: run $run_id has no dinput8 artifact" >&2
    exit 1
fi
if [ "$(head -c 2 "$tmp/dinput8.dll")" != "MZ" ]; then
    echo "error: the dinput8 artifact of run $run_id is not a DLL" >&2
    exit 1
fi
mkdir -p "$(dirname "$dest")"
cp "$tmp/dinput8.dll" "$dest"
echo "Fetched dinput8.dll from run $run_id ($repo $head_branch ${head_sha:0:7}) to src/BioRand.RE0/data/dinput8.dll"
