# Published releases

One file per handheld, `<device id>.json`: the versions that were published, oldest first, each with
its whole update file's name, size and SHA-256. `linux/tools/release_update.py record` adds one when
a release is published, and `make` takes the last one as the version the next step file starts from
(`linux/docs/update.md`, "Files of a release"). No Linux release has been published yet.
