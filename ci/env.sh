set -euo pipefail
export THIMSY_WORK=/home/runner/work-thimsy THIMSY_GUARD_LOAD_MAX=100
export THIMSY_BUILD_DIR=$THIMSY_WORK/build
export REPORT=/home/runner/report
mkdir -p "$THIMSY_WORK/dl" "$THIMSY_BUILD_DIR" "$REPORT"
# A fresh clone has no base cache, which build.sh's export-assets needs.
[ -d work/nano-base ] || python3 tools/nano-tree/nano_tree.py fetch
