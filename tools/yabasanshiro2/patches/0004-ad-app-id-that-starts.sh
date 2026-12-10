#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings, which plain patch files do not survive in git.
# The distribution leaves the AdMob app ID as REPLACE_WITH_YOUR_OWN_VALUE
# (res/values/local_security.xml). The Mobile Ads SDK's content provider checks
# the ID's form when the process starts and throws on that value, so the app
# died before its first screen ("Invalid application ID"). An ID of the right
# form that belongs to no AdMob account lets it start; with no Google Play
# services on Thimsy no ad loads anyway (the banner and interstitial unit IDs
# stay placeholders, and their loads only fail).
set -euo pipefail
f="$1/yabause/src/android/app/src/main/res/values/local_security.xml"
old='<string name="ad_app_id" translatable="false" >REPLACE_WITH_YOUR_OWN_VALUE</string>'
new='<string name="ad_app_id" translatable="false" >ca-app-pub-0000000000000000~0000000000</string>'
[[ "$(grep -cF "$old" "$f")" == 1 ]] || { echo "$f: not the expected ad_app_id line" >&2; exit 1; }
sed -i "s|${old}|${new}|" "$f"
[[ "$(grep -cF "$new" "$f")" == 1 ]] || { echo "$f: ad_app_id not replaced" >&2; exit 1; }
