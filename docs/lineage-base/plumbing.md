# Running on many devices: TrebleDroid and others

Part of [From GammaOS's tree to LineageOS](../lineage-base.md), section 2. Read from the sources on 2026-12-29 (this
repository, GammaOS's tree at `0bc531e2d`, LineageOS 21); nothing was built or run for it.

Scope: every project where GammaOS's tree differs, outside the other areas' projects, plus a summary for frameworks/base, frameworks/native, frameworks/av, system/core.
"Public set" = Andy Yan's `lineage_patches_unified`, branch `lineage-21-td` (it contains TrebleDroid's Android 14 patches). "GammaOS only" = in GammaOS's tree, not in that set.

## Result
- **LineageOS 21 + the public set gives the (a) changes in GammaOS's tree.** Method: the patches were applied (git index, no build) to LineageOS 21 as of August 2025, GammaOS's own snapshot date, and compared with GammaOS's files.
  259 of 260 patches were compared (the 260th is for `treble_app`, see Traps). In 254 every added line is still in GammaOS's files. The other 5: three are one line GammaOS reworked or reformatted, two are lines GammaOS lacks (last table).
- The same 259 patches **also apply to today's lineage-21.0 branches** (fetched 2026-12-29) with no fuzz and no failure. Applying is checked; compiling and booting are **not verified**.
- In 18 projects the public set explains GammaOS's whole difference (file contents equal, line ends ignored). What is left over elsewhere is GammaOS's own work or a newer upstream, listed below.
- Limits: the comparison run was stopped before system/vold, system/sepolicy and vendor/lineage got a leftover diff. Vold was sorted by reading its diff; for all three the check that every public line is present did finish. The leftovers of frameworks/base were not computed.

## The public set: count, how applied, how pinned
| Group (in this order) | Patches | What |
|---|---|---|
| `patches_treble_prerequisite` | 7 | takes out LineageOS code that clashes (under-display fingerprint, a Bluetooth command filter, two protobuf libraries) |
| `patches_treble_td` | 186 | TrebleDroid's own patches |
| `patches_platform` | 53 | Andy Yan's look and behaviour changes (45 in frameworks/base) |
| `patches_treble` | 14 | Andy Yan's device tree, SELinux, su, camera |
| total by default | **260** | in 36 projects |
| `patches_platform_personal`, `patches_treble_personal` | 40 + 3 | only with the `personal` switch; whether GammaOS took any is not verified |

- Applied by `lineage_build_unified/apply_patches.sh`: per project `git clean`, `git reset --hard`, then `git am`, with `patch` as fallback. Any uncommitted change in a project is wiped.
- Pins: `lineage_patches_unified` `b0d95291662e6707af8bcc24458d98f6a6aa33da` (2025-09-14); `lineage_build_unified` `216ca0f7fe56f00bb59df4b01efa0f786bfcf68c` (2025-01-19); `device_phh_treble` android-14.0 `94a405915c38e8c09fc01505a56c76c927fb45bf` (2025-07-14);
  `vendor_interfaces` android-14.0 `78a30ea783c5baa88491d006f166eb60e294c5d0`; `vendor_lptools` `c8be7de57b80eab61a6f94ec86464a01fb9056f2`; `vendor_magisk` android-10.0 `d8056f8032a0f60f365ddfe5e9fccd7eaf3a655d`; `vendor_vndk-tests` `533390a1d6bc98d86de6b9aab56825c1f03fddcb`; `QcRilAm` `dc599b67cc1e7e9a62ca15eef605e3b2546d0d42`; `prebuilts/vndk/v28` `204f1bad00aaf480ba33233f7b8c2ddaa03155dd`.
- Andy Yan's manifest names **branches, not commits** (except vndk/v28), and his script also fetches four LineageOS review changes by number (321337, 321338, 321339, 368923) without a patch-set number. Whether GammaOS holds those four is not verified.
- TrebleDroid also has ready branches per project (`android-14.0.0_r50-td`, manifest `4937e1e1`, 2024-06-16). They sit on plain AOSP r50, so the patch files are the better source.
- ponces' android-14.0 list (`78db1525`, 2024-09-22) has 199 TrebleDroid patches, 13 names more than Andy Yan's td group: 3 are elsewhere in his list (llkd, init.vndk-nodef, vendor mismatch); the other 10 are under Open questions.

## (a) Already public
Tests today: none looked for beyond a name search in `tests/`; read "not verified" in that column. Test to add for the whole table: a build step that fails if a patch of the pinned list does not apply, then a start on each supported device.

| Feature | Where it lives today | How it is carried over | Tested today | Test to add |
|---|---|---|---|---|
| Starts without working BPF in the kernel | TrebleDroid: `system/bpf/bpfloader/BpfLoader.cpp`, `system/netd/server/{Controllers,TetherController,main}.cpp`, `packages/modules/DnsResolver/DnsProxyListener.cpp`, `packages/modules/Connectivity/{framework/src/android/net/BpfNetMapsReader.java,netbpfload/NetBpfLoad.cpp,...}` | **upstream** public set; GammaOS only | not verified | network up on the oldest kernel |
| Old makers' SELinux rules are accepted | TrebleDroid + 1 of Andy Yan's: `external/selinux` (6 files: rcs, genfscon, exfat, iso9660, Moto classes, unknown permissions) | **upstream** public set | not verified | combine each vendor's policy with ours on the PC |
| Vendor images from Android 9 (VNDK 28) | TrebleDroid: `packages/modules/vndk/apex/Android.bp`, `build/make/core/config.mk`, system/sepolicy 28.0 | **upstream** public set | not verified | apex v28 is in the image |
| VNDK-lite special case off | TrebleDroid: `bionic/linker/linker.cpp`, `system/linkerconfig/modules/environment.cc` | **upstream** public set | not verified | none |
| One program can be told it runs on the maker's model (`debug.phh.props.NAME`, `ro.keymaster.*`) | TrebleDroid: `bionic/libc/system_properties/system_properties.cpp`; set by `rw-system.sh` | **upstream** public set | not verified | read a property as a named process |
| APEX files mount on kernels up to 4.19 (no O_DIRECT) | TrebleDroid: `system/apex/apexd/apexd_loop.cpp` | **upstream** public set | not verified | start on 4.x |
| Missing boot control or encryption folder is no failure | TrebleDroid: `bootable/recovery/update_verifier/update_verifier.cpp`, `system/extras/libfscrypt/fscrypt.cpp` | **upstream** public set | not verified | none |
| Old modems (IRadio 1.4 and below), Samsung radio, Huawei, MTK calls | TrebleDroid: `frameworks/opt/telephony` (40 files, 7166 lines), `frameworks/opt/net/ims/.../ImsManager.java`, `packages/services/Telephony/.../PhoneInterfaceManager.java` | **upstream** public set (our image has no telephone apps, but framework patches refer to these APIs: keep) | not verified | builds |
| Bluetooth sound through the system's own HAL; props to hide broken chip commands and features; eSCO size | TrebleDroid: `packages/modules/Bluetooth/system/{audio_hal_interface,btif/src,device/src/esco_parameters.cc,gd/hci/controller.cc}`, `HeadsetStateMachine.java` | **upstream** public set | not verified | sound on a BT headset |
| Vendor NFC file wins; no crash without DeviceLock; `persist.sys.phh.wifi_disable_sae`; sensors; vendor800 composer command | TrebleDroid: `system/nfc/.../nfc_config.cc`, `packages/modules/DeviceLock/.../SystemDeviceLockManagerImpl.java`, `packages/modules/Wifi/.../WifiGlobals.java`, `hardware/interfaces/{sensors/aidl/convert/convert.cpp,graphics/composer/2.1/...}` | **upstream** public set | not verified | none |
| exFAT by the sdfat/texfat driver; every card may become internal storage; `/mnt/phh` kept; facedata errors ignored | TrebleDroid: `system/vold/{fs/Exfat.cpp,Utils.cpp,main.cpp,VolumeManager.cpp,FsCrypt.cpp,vold_prepare_subdirs.cpp}` | **upstream** public set | not verified | exFAT card mounts |
| system/core: dm-verity and AVB errors ignored, old fstab encryption flags, quotas off on old devices, no cgroup v2 needed, two watchdogs, `/sbin`, charger screen off (Kirin) | TrebleDroid 26 patches, Andy Yan 1 | **upstream** public set; topics power-boot, no-drastic touch the same files | not verified | start, charge while off |
| frameworks/base: overlay property patterns, brightness curves, fingerprint under the display, Samsung/MTK/Moto hooks, IR/NaN sensors, cgroup errors | TrebleDroid 51 patches, Andy Yan 45 + 2 | **upstream** public set | not verified | start, brightness |
| frameworks/native: input matched to display, vibrator, Samsung power and sensors, `persist.sys.phh.mtk_ged_kpi`, no composer backpressure, GLES loading | TrebleDroid 14 patches, Andy Yan 3 | **upstream** public set | not verified | start, picture |
| frameworks/av: audio policy fallbacks, fake volume policy, HAL v2, camera ids, call props | TrebleDroid 24 patches | **upstream** public set | not verified | speaker, headphones |
| build: display id property, llkd and vndk-nodef out | `build/make/{core/sysprop.mk,target/product/gsi/*,target/product/gsi_release.mk,target/product/base_system.mk}` | **upstream** public set; topic product | not verified | none |
| Messages: "Mark as read"; per-app full screen inverted | Andy Yan: `packages/apps/Messaging` (7 files), `lineage-sdk/.../LongScreen.java` | **upstream** public set | not verified | none |

## (b) GammaOS only: what we would lose
### Device support (the list that matters)
| Feature | Where it lives today (all GammaOS's) | How it is carried over | Tested today | Test to add |
|---|---|---|---|---|
| Bluetooth LE connects on MediaTek-like chips: extended connect chosen by feature, fallback to the old command, scan paused while connecting | `packages/modules/Bluetooth/system/gd/hci/acl_manager/le_impl.h` (about 200 lines) | **as is**; topic bluetooth edits this file | `tests/unit/test_bt_pads.py` names it; what it covers not verified | LE pad connects while scanning |
| Chip answers "complete" where "status" is due, or answers unasked: no crash | same module: `gd/hci/hci_layer.cc`, `gd/hci/controller.cc`, `stack/btu/btu_hcif.cc` | **as is**; GammaOS only. | not verified | feed such an event in a host test |
| Pairing on the transport the caller asked for (dual-mode Xbox pads) | `system/stack/btm/btm_sec.cc` | **as is**; GammaOS only | not verified | pair an Xbox pad over BR/EDR |
| Backlight really off while charging switched off (MediaTek: light HAL, FBIOBLANK, sysfs), also with no graphics | `system/core/healthd/{Android.bp,healthd_draw.cpp,healthd_draw.h,healthd_mode_charger.cpp,include_charger/...}` | **as is**; topic power-boot edits all of these | ours: `healthd_mode_charger_test.cpp` (content not verified) | screen dark after 10 s on a charger |
| Vendor init scripts may react to any property | `system/core/init/action_parser.cpp` (`ro.gammaos.relax_actionable_property_triggers`, default on) | **as is**; GammaOS only | not verified | vendor rc trigger on `sys.screen.state` fires |
| Failing BoringSSL self test does not reboot the device | `system/core/rootdir/init.rc` (services removed), `external/boringssl/selftest/{boringssl_self_test.cpp,.rc}` | **as is**; GammaOS only | not verified | no such service in the image |
| Screen comes up early: allocator, composer and SurfaceFlinger started in post-fs, MTK device nodes opened up | `system/core/rootdir/init.rc` | **reworked**; topics power-boot, no-drastic edit the file | not verified | time to first picture |
| Start-up does not wait for vdc, derive_sdk, apexd-snapshotde; checkpoint questions without vold's lock (GammaOS's notes: 9 to 12 s on a slow device) | `init.rc`, `system/vold/VoldNativeService.cpp` | **as is**; topic power-boot | not verified | boot time |
| Zygote started by Nano's boot path, 32-bit zygote on demand | `init.rc`, `rootdir/init.zygote64_32.rc` | **reworked**; topics power-boot, nano | not verified | start in both modes; a 32-bit app |
| Quota calls skipped on kernels that crash on them (Allwinner A527) | `system/vold/Utils.cpp`, `persist.gammaos.legacy_external_quota` | **as is**; GammaOS only | not verified | property on: no quota ioctl |
| On-device signing check can be skipped (`ro.odsign.skip_verification`) | `system/security/ondevice-signing/odsign_main.cpp`; set in `device/google/atv/products/atv_lowram_defaults.mk` | **as is** if our phone product sets it, else **drop**; not verified which | not verified | none |
| Role set-up timeout by property | `packages/modules/Permission/service/.../RoleService.java` (`ro.role.grant.timeout_ms`) | **as is**; GammaOS only | not verified | none |

### Storage and access
| Feature | Where | How it is carried over | Tested today | Test to add |
|---|---|---|---|---|
| Card keeps one path, `/storage/00000000-0000-0000-0000-00000000000N` | `system/vold/model/{PublicVolume,PrivateVolume,VolumeBase}.{cpp,h}` | **as is**; topic files edits `PublicVolume.cpp` | not verified | path same after eject and remount |
| `/storage` and `/mnt/user` readable for all apps, re-set every 2 s | `system/vold/{VolumeManager,Utils}.cpp`, `model/EmulatedVolume.cpp`, `init.rc` | **as is**; topic files | not verified | an app lists `/storage` |
| Format as ext4, f2fs, ntfs | `system/vold/model/PublicVolume.cpp` | **as is**; topic files | not verified | format each |
| Every app may read and write all files; no hiding of location data | `packages/providers/MediaProvider/.../{MediaProvider,util/PermissionUtils}.java` | **reworked** (upstream moved on since); topic files edits `MediaProvider.java` | ours: `ThimsyStorageDenylistTest` | app writes to a card folder |
| No media scan in Nano; no crash without JobScheduler | `MediaProvider/.../{IdleService,MediaReceiver,MediaService,stableuris/job/StableUriIdleMaintenanceService}.java`, `DownloadProvider/.../DownloadReceiver.java` | **as is**; topic files | not verified | none |
| USB file transfer is not killed on low memory | `packages/services/Mtp/AndroidManifest.xml` | **as is**; topic mtp | not verified | process is persistent |
| adbd always root | `packages/modules/adb/{daemon/main.cpp,root/adbroot_service.cpp}` | **as is** or **drop**: owner's choice (security) | not verified | `adb shell id` |

### Nano and features
| Feature | Where | How it is carried over | Tested today | Test to add |
|---|---|---|---|---|
| Pairing without Android's dialogs; root helper accepted; volume fallback | `packages/modules/Bluetooth/android/app/.../{Utils,btservice/BondStateMachine,avrcp/AvrcpVolumeManager}.java` | **as is**; topic bluetooth edits `BondStateMachine.java` | not verified | pair from Nano |
| Null services in minimal boot are no crash | `Connectivity/.../TetheringManager.java`, `Wifi/.../WifiFrameworkInitializer.java` | **as is**; GammaOS only | not verified | open Wi-Fi settings from Nano |
| Permission dialog works with a controller | `packages/modules/Permission/.../GrantPermissionsViewHandlerImpl.kt` | **as is** | not verified | allow with A |
| Only colour services start in Nano; launch-app and go-home key actions | `lineage-sdk` (`LineageSystemServer`, `LineageSettings`, `DeviceKeysConstants`) | **as is**; used by the key pages (other area) | not verified | none |
| PNG masks for shaders; FTP shares; `/system_ext/bin` in PATH | `external/skia` (2 files), `external/curl/lib/curl_config.h`, `external/mksh/mkshrc` | **as is** | not verified | shader with a PNG mask; FTP share |
| Smaller image: telephone, print, clock, web camera apps out | `build/make/target/product/*.mk` (9 files), `core/Makefile` (APK copy check off) | **reworked**; topic product | not verified | app list of the image |
| Build host memory cap | `build/soong/ui/build/soong.go` | **as is** or **drop** | not verified | none |
| TV build: phone Settings, low-memory props, shade, touch on the TV keyboard | `device/google/atv` (9 files), `device/lineage/atv` (2), `packages/apps/TvSystemUI` (18), `packages/inputmethods/LeanbackIME` (2) | **drop** if only `lineage_arm64_bgN` is built (`scripts/aosp/system.sh` builds that); whether any part reaches it is not verified | not verified | none |
| Static speex for a Rockchip sound HAL | `external/speex/Android.bp` | **drop**, user of it in the tree not verified | not verified | none |
| Google apps trimmed, seed tool | `vendor/gapps` (21 files) | **drop**: our product does not inherit it (`lineage_arm64_bgN.mk`) | `tests/unit/test_branding.py` reads that file | none |

### The two public lines GammaOS lacks
| Line | Effect of taking the public set |
|---|---|
| `frameworks/base/core/java/android/os/Environment.java`: empty `ANDROID_STORAGE` counts as unset (TrebleDroid) | comes back; GammaOS rewrote parts of the same file (legacy storage for all), merge by hand |
| `packages/apps/Aperture/.../config.xml`: extra cameras on (Andy Yan) | comes back; harmless |

## Our topics against the public patches
10 of 21 topics share files with public patches (30 topic-and-file pairs). Only **4 hunks** hold a line that a public patch added: 2 in `base.mk` (common makefile lines), 1 in `LocalDisplayAdapter.java`, 1 in `Output.cpp`.

| Topic | Shared files | Risk |
|---|---|---|
| power-boot | `PowerManagerService.java`, `ShutdownThread.java`, 4 healthd files, `init.rc` | low against public; **high against GammaOS-only code** in healthd and `init.rc` |
| monitor | `LocalDisplayAdapter.java` (hunk 6 next to TrebleDroid's Samsung light code), `ActivityTaskManagerService.java`, SystemUI `config.xml`, CompositionEngine `Android.bp` and `Output.cpp` (hunk 7), `SurfaceFlinger.cpp` | low |
| shaders | `Output.cpp`, `OutputLayer.cpp`, `SurfaceFlinger.cpp` | low |
| apps | `ActivityManagerService.java`, `ProcessList.java`, `ComputerEngine.java`, `ActivityTaskManagerService.java` | low |
| files | `StorageManagerService.java`, `ProcessList.java` | low; high against GammaOS-only `PublicVolume.cpp`, `MediaProvider.java` |
| pad-order | `EventHub.cpp`, `EventHub.h` | low |
| product, no-drastic | `base.mk`, `base_system.mk`, `init.rc` | low |
| two-screens, names | `InputManagerService.java`; Settings `strings.xml` | low |
| bluetooth | none shared | none against public; **high against GammaOS-only** `le_impl.h`, `BondStateMachine.java` |
| mtp, audio, pads, pad-pages, keys, prompts, keyboard, network, access, nano | none | none |

## Not features
- **Older upstream (GammaOS lacks later fixes; today's LineageOS has them):** bionic `malloc_limit.cpp` and its test, development `PduParser.java`, external/avb, external/exfatprogs, external/wpa_supplicant_8, hardware/interfaces `DescramblerImpl.cpp`, hardware/st/nfc, packages/apps/Nfc, `packages/modules/adb/daemon/auth.cpp`, ContactsProvider, TelephonyProvider, services/Car, system/media, tools/extract-utils, lineage/charter, lineage/contributors-cloud-generator, and in MediaProvider `AccessChecker`, `PickerDbFacade`, their tests and the "included default directories" part.
- **Only `.gitignore` files (43 projects):** cts, frameworks/ex, frameworks/opt/net/ethernet, hardware/google/trusty, kernel/prebuilts virtual-device 4.19 (2), packages/apps/Etar, packages/modules/{Cronet,NetworkPermissionConfig,TestModule}, packages/services/Iwlan, packages/wallpapers/ImageWallpaper, system/iorap, tools/{asuite,lint_checks}, trusty/interfaces, and external/{bcc,capstone,deqp,deqp-deps/amber,f2fs-tools,grpc-grpc,horologist,iptables,kmod,libnl,linux-kselftest,mtpd,perfetto,ppp,python/*,rust/*,sandboxed-api,tensorflow}.
- **Binary files that differ, reason not verified:** external/kotlinc, external/ktfmt, packages/modules/GeoTZ `input-data.zip`, tools/tradefederation/prebuilts.
- **Comment and layout edits** in `system/vold/model/PublicVolume.cpp`. hardware/lineage/compat (two libraries out) is the public set's own revert.

## Traps
1. `le_impl.h`, `hci_layer.cc`, healthd and `init.rc` look like public plumbing but are not. Without them nothing fails at build time; by GammaOS's comments, LE pads and the charging screen then fail on some chips only (MediaTek named).
2. GammaOS's changes in the Bluetooth module, `Wifi`, `Connectivity`, vold and healthd were made **on top of** the public patches. Apply the public set first.
3. `apply_patches.sh` runs `git clean -fdx; git reset --hard` per project: run it before our own patch, never after.
4. The manifest asks for branch `master` of `treble_app`; that branch no longer exists (now `main`), so a sync fails. GammaOS's copy equals commit `68f948b7` (2025-07-20) in all but one unimportant file, without Andy Yan's patch.
5. `pie` of `vendor_hardware_overlay` is gone too (`main`, `bb0bbb9e`, 2026-05-14). GammaOS has **no** `vendor/hardware_overlay` and comments its include out in `base.mk`. The public device tree brings the overlays and TrebleApp back unless we keep that line out.
6. Card paths depend on GammaOS's fixed numbers. With upstream vold a card is `/storage/XXXX-XXXX` and saved paths into it break.
7. `init.rc` no longer triggers `zygote-start` in late-init: Nano's property triggers do. Upstream's file would start zygote by itself, next to Nano.
8. `lineage-sdk` `LongScreen` is inverted by a public patch; with its LineageParts half missing the setting would do the opposite.
9. `build/make/core/Makefile` turns off the check against APKs in `PRODUCT_COPY_FILES`; `base.mk` copies APKs that way, so upstream's Makefile stops the build.
10. Files GammaOS **removed** are not listed in these parts: 35 in device/phh/treble, 8 in frameworks/base, 2 in frameworks/native, 2 in LineageParts.

## Open questions
- Do ponces' ten extra TrebleDroid patches help? Five are for 4.9 to 4.14 kernels (Connectivity 3, system/bpf 2), one ignores odd Bluetooth status events (LineageOS 21's `hci_layer.cc` already has that code); the rest are telephony 2, screen recorder, microG. GammaOS does not have the Connectivity and bpf ones. Compared by name and by leftover diff, not tested on a device.
- Which devices need each GammaOS-only Bluetooth fix: only the code comments were read.
- Who wrote the GammaOS-only changes: judged by absence from the public set and by comments, not by commit history. Andy Yan's `light` branch and TrebleDroid's per-project branches were not compared line by line.
