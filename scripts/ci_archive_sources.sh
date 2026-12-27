#!/usr/bin/env bash
# libziparchive and the LZMA SDK for NanoArchive's tests (nano/test/host/archive), put in the folder given
# as that suite's ARCHIVE_SRC: the sources Android's Nano is built with, from the same commit of the
# GammaOS tree as Nano's base. `nano_tree.py fetch` has that commit's file lists; here come the contents
# of these two folders, which git checks against the commit's own hashes.
#   scripts/ci_archive_sources.sh work/archive-src
# Needs git and python3, and `tools/nano-tree/nano_tree.py fetch` before it.
set -euo pipefail

out=${1:?usage: ci_archive_sources.sh FOLDER}
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cache=$root/work/nano-base
base=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["base"])' "$root/tools/nano-tree/upstream.json")

list=$(git -C "$cache" ls-tree -r "$base" system/libziparchive external/lzma/C | grep -E '\.(cc|cpp|c|h)$')
cut -f1 <<<"$list" | cut -d' ' -f3 | sort -u |
  git -C "$cache" -c remote.origin.promisor=true -c remote.origin.partialclonefilter=blob:none \
    -c fetch.negotiationAlgorithm=noop fetch -q origin --no-tags --no-write-fetch-head \
    --recurse-submodules=no --filter=blob:none --stdin
while IFS=$'\t' read -r meta path; do
  case $path in
    system/libziparchive/*) to=$out/libziparchive/${path#system/libziparchive/} ;;
    external/lzma/*) to=$out/lzma/${path#external/lzma/} ;;
  esac
  mkdir -p "$(dirname "$to")"
  git -C "$cache" cat-file blob "${meta##* }" >"$to"
done <<<"$list"
