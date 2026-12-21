# thimsy-nano deps.d

One make fragment per feature package, `<name>.mk`, read by
`thimsy-nano.mk` in name order (CU-REG-BUILD, docs/linux/DECISIONS.md),
with `$(eval $(file <...))`, not `include`: Buildroot names a package after
the folder of the last makefile read (BUILD-14). A fragment only appends:

```make
# deps.d/media.mk (MEDIA-CORE): Nano's media back end on FFmpeg (OA-24).
THIMSY_NANO_DEPENDENCIES += thimsy-ffmpeg
THIMSY_NANO_CONF_OPTS += -DNANO_WITH_MEDIA=ON
```

- CMake takes the last `-D` of a name, so `-DNANO_WITH_MEDIA=ON` here wins
  over thimsy-nano.mk's `-DNANO_WITH_MEDIA=OFF`.
- Every `-D` names an option nano/CMakeLists.txt or nano/cmake/ declares
  (`linux/tests/test_registries.py` checks it).
- The package a dependency names is selected by the feature's
  `configs/fragments/features/<name>.fragment`, not by thimsy-nano's
  Config.in.
- `external.mk` includes `package/*/*.mk` only, so these files are read by
  thimsy-nano.mk alone.
