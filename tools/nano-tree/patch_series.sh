# The Thimsy patch series, for shell consumers (docs/linux/DECISIONS.md
# CU-SYNC54-18). Source this file, then:
#
#   thimsy_patch_cat ROOT    the logical patch's bytes on stdout: the parts
#                            patches/thimsy/series lists, concatenated in
#                            order, or the old single 0001-thimsy.patch
#                            where that is all there is (nano-144)
#   thimsy_patch_sha ROOT    sha256 of the logical patch (the value the
#                            single file's sha256 used to be)
#   thimsy_rust_sha ROOT     sha256 of what Android's libnano_ffi.a is made
#                            from (rust/), the other half of Thimsy's Nano in
#                            a system image, which the patch does not hold
#
# The series is read exactly as nanotree/series.py's parse_manifest reads
# it: blank lines and #-comments are skipped, surrounding whitespace is
# trimmed, and every other line must be a part name (NNNN-area.patch, area
# [a-z0-9][a-z0-9-]*) listed once. Anything else -- a path, an absolute
# name, a duplicate, an empty series -- is refused before any byte is
# written, as is a part (or the series, or the single file) that is a
# symlink or not a regular file: the name check alone would let a link
# named like a part pull in a file outside patches/thimsy/.

thimsy_patch_cat() {
  _tp_dir="$1/patches/thimsy"
  _tp_tab=$(printf '\t')
  _tp_cr=$(printf '\r')
  if [ -L "$_tp_dir/series" ]; then
    echo "patches/thimsy/series is a symlink, not the series manifest" >&2
    return 1
  fi
  if [ -f "$_tp_dir/series" ]; then
    _tp_names=
    while IFS= read -r _tp_name || [ -n "$_tp_name" ]; do
      # Trim surrounding space, tab and CR, as parse_manifest's strip does.
      while case "$_tp_name" in ' '*|"$_tp_tab"*|"$_tp_cr"*) true ;; *) false ;; esac; do
        _tp_name=${_tp_name#?}
      done
      while case "$_tp_name" in *' '|*"$_tp_tab"|*"$_tp_cr") true ;; *) false ;; esac; do
        _tp_name=${_tp_name%?}
      done
      case "$_tp_name" in ''|'#'*) continue ;; esac
      case "$_tp_name" in
        [0-9][0-9][0-9][0-9]-[a-z0-9]*.patch) ;;
        *)
          echo "patches/thimsy/series: '$_tp_name' is not a part name (NNNN-area.patch)" >&2
          return 1
          ;;
      esac
      _tp_slug=${_tp_name#????-}
      _tp_slug=${_tp_slug%.patch}
      case "$_tp_slug" in
        ''|*[!a-z0-9-]*)
          echo "patches/thimsy/series: '$_tp_name' is not a part name (NNNN-area.patch)" >&2
          return 1
          ;;
      esac
      case " $_tp_names " in
        *" $_tp_name "*)
          echo "patches/thimsy/series: $_tp_name is listed twice" >&2
          return 1
          ;;
      esac
      if [ -L "$_tp_dir/$_tp_name" ] || [ ! -f "$_tp_dir/$_tp_name" ]; then
        echo "patches/thimsy/series lists $_tp_name but it is missing or not a regular file" >&2
        return 1
      fi
      _tp_names="$_tp_names $_tp_name"
    done < "$_tp_dir/series"
    if [ -z "$_tp_names" ]; then
      echo "patches/thimsy/series lists no parts" >&2
      return 1
    fi
    # Names are validated part names (no spaces), so word splitting is the list.
    # shellcheck disable=SC2086
    for _tp_name in $_tp_names; do
      cat "$_tp_dir/$_tp_name" || return 1
    done
  elif [ -L "$_tp_dir/0001-thimsy.patch" ]; then
    echo "patches/thimsy/0001-thimsy.patch is a symlink, not the Thimsy patch" >&2
    return 1
  elif [ -f "$_tp_dir/0001-thimsy.patch" ]; then
    cat "$_tp_dir/0001-thimsy.patch"
  else
    echo "no Thimsy patch in $_tp_dir (neither series nor 0001-thimsy.patch)" >&2
    return 1
  fi
}

thimsy_patch_sha() {
  thimsy_patch_cat "$1" | sha256sum | cut -d' ' -f1
}

# What of rust/ the library is made from. A crate that nano-ffi comes to use
# is added here (tests/unit/test_rust.py), one only the Linux image has is not.
THIMSY_RUST_ANDROID="Cargo.toml Cargo.lock toolchain.sh build.sh nano-ffi.sh crates/nano-ffi/Cargo.toml crates/nano-ffi/src crates/nano-core/Cargo.toml crates/nano-core/src crates/nano-sys/Cargo.toml crates/nano-sys/src"

thimsy_rust_sha() {
  # In a subshell for its cd, and with the paths in the sum: a moved file is another source.
  _tr_sums=$(
    cd "$1/rust" || exit 1
    # shellcheck disable=SC2086 # one path a word
    find $THIMSY_RUST_ANDROID -type f >/dev/null || exit 1
    # shellcheck disable=SC2086
    find $THIMSY_RUST_ANDROID -type f | LC_ALL=C sort | while IFS= read -r _tr_file; do
      sha256sum <"$_tr_file" | sed "s|-\$|$_tr_file|"
    done
  ) || { echo "no complete rust/ in $1" >&2; return 1; }
  printf '%s\n' "$_tr_sums" | sha256sum | cut -d' ' -f1
}
