#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings, which plain patch files do not survive in git.
# Gradle may fetch only from google() and mavenCentral(): drops jcenter() (closed)
# and the oss.sonatype.org snapshot repository from the app's repositories.
set -euo pipefail
f="$1/yabause/src/android/app/build.gradle"
before="$(wc -l < "$f")"
sed -i -e '/^        jcenter()\r\?$/d' \
       -e '/^        maven { url "https:\/\/oss\.sonatype\.org\/content\/repositories\/snapshots\/" }\r\?$/d' "$f"
[[ "$(( before - $(wc -l < "$f") ))" == 2 ]] || { echo "$f: not the expected two lines" >&2; exit 1; }
