# The Thimsy patch series, for shell consumers (docs/linux/DECISIONS.md
# CU-SYNC54-18). Source this file, then:
#
#   thimsy_patch_cat ROOT    the logical patch's bytes on stdout: the parts
#                            patches/thimsy/series lists, concatenated in
#                            order, or the old single 0001-thimsy.patch
#                            where that is all there is (nano-144)
#   thimsy_patch_sha ROOT    sha256 of the logical patch (the value the
#                            single file's sha256 used to be)

thimsy_patch_cat() {
  _tp_dir="$1/patches/thimsy"
  if [ -f "$_tp_dir/series" ]; then
    while IFS= read -r _tp_name || [ -n "$_tp_name" ]; do
      _tp_name=$(printf '%s' "$_tp_name" | tr -d '\r')
      case "$_tp_name" in ''|'#'*) continue ;; esac
      cat "$_tp_dir/$_tp_name" || return 1
    done < "$_tp_dir/series"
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
