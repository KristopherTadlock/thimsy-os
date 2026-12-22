set -euo pipefail
export THIMSY_WORK=/home/runner/work-thimsy THIMSY_GUARD_LOAD_MAX=100
export THIMSY_BUILD_DIR=$THIMSY_WORK/build
export REPORT=/home/runner/report T=thimsy_v8_0_release
export O="$THIMSY_BUILD_DIR/output-$T"
mkdir -p "$THIMSY_WORK/dl" "$THIMSY_BUILD_DIR/ccache" "$REPORT"
