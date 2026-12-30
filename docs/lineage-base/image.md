# The image: build, first start, programs, our mods

Part of [From GammaOS's tree to LineageOS](../lineage-base.md), section 2. Read from the sources on 2026-12-29 (this
repository, GammaOS's tree at `0bc531e2d`, LineageOS 21); nothing was built or run for it.

Short forms: `phh/` = `device/phh/treble/`, `T/` = the system partition, "patch" = `patches/thimsy/`, "base commit" = `0bc531e2d`. e2e/unit = `tests/e2e/`, `tests/unit/`. Build in question: `lineage_arm64_bgN` only.

## 1. Fetching, compiling, signing

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| The Android source at one pinned commit | `scripts/aosp/system.sh` (REPO GammaOSNextDistribution-14, BASE), one 120 GB monorepo; `scripts/aosp/sync_patch.py` makes the tree exactly base + patch | reworked: ours, but it takes one git repository. LineageOS is about a thousand projects: pinned `repo` manifest (LineageOS + TrebleDroid), patch applied per project. No topic | unit `test_sync_patch.py` | the manifest names a commit for every project; the patch applies to all |
| TrebleDroid's and Andy Yan's patches (about 300) | already applied in GammaOS's tree; files kept in `lineage_patches_unified/` (`patches_treble_td` 186, `_platform` 53, `_platform_personal` 41, `_treble` 13, `_treble_prerequisite` 7, `_treble_personal` 3) | maker: take the groups from their projects and apply them ourselves. Which GammaOS really applied, or changed later, is only partly known | none | every patch of the chosen list applies on the pinned manifest |
| The compile itself | GammaOS's copy of Andy Yan's `lineage_build_unified/buildbot_unified.sh treble 64GN nosync` | ours: call `lunch lineage_arm64_bgN-ap2a-userdebug` and `make systemimage` in `system.sh`; keep `WITH_ADB_INSECURE=true`, short `BUILD_NUMBER`, `OVERRIDE_PRODUCT_COMPRESSED_APEX=false` | none | `system.sh` names no GammaOS file |
| Exported with the image: `nano-bootlogo`, `nano-fontpack`, their libraries, logo, Roboto, `manifest.txt` with checksums | `scripts/aosp/system.sh` | ours, unchanged | unit `test_build_sh.py` (SystemImage) | - |
| Four builds in one command, resume, WSL | `scripts/build_144.sh`, `scripts/build_both.sh`, `scripts/aosp/setup_host.sh`; "1.4.4" is in names and texts | ours, renamed | unit `test_small_scripts.py` (partly) | - |
| APKs may be copied into `T/etc` by the product; ELF files in copy rules allowed | GammaOS's `build/make/core/Makefile` (the check looks for a nonsense ending, `check_elf_prebuilt_product_copy_files := false`) | drop, if the APKs come in by `mods/` only (they are not in the compile then). Otherwise as is, one line. GammaOS only | none | - |
| VNDK 28 policy support; `ro.build.display.id` in product's `build.prop`; no `init.vndk-nodef.rc`; no `llkd` | `build/make/core/config.mk`, `core/sysprop.mk`, `target/product/gsi/` (TrebleDroid's and Andy Yan's patches, listed in `lineage_patches_unified/`) | maker | none | - |
| Go memory limits passed through to Soong | GammaOS's `build/soong` (19 lines) | as is, optional: only helps a 16 GB build host. GammaOS only | none | - |
| No generated kernel headers (there is no kernel in the build) | `vendor/lineage/build/soong/Android.bp` + `TARGET_NO_KERNEL_OVERRIDE` in `phh/board-base.mk` (Andy Yan's) | maker | none | - |
| Platform signing | AOSP test keys: `SIGNABLE=false` in `buildbot_unified.sh`; `sign_target_files.sh` unused | as is for now: the same public test keys give the same signature on the new base (see Traps) | none | the certificate of `framework-res.apk` is the same as in the last build |
| Our own keys | PanVK and Android Games keystores in `work/cache/`; Dolphin, hakuX, YabaSanshiro forks have theirs | ours, unchanged | unit `test_small_scripts.py`, `test_hakux.py` | - |
| AVB and boot image tools | `AVB_KEY` (AOSP test key), `MKBOOTIMG`, `secilc` (`scripts/build.sh`) | ours, unchanged | unit `test_vendor_patches.py` | - |

## 2. Firmware package, partitions, updates

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| Everything below Android: bootloader, kernel, `vendor`, `vendor_dlkm`, `odm`, `vendor_boot`, `dtbo`, logo | `scripts/fetch.sh`: GammaOS Next 1.2 for the RG Cube, 5 archive parts with pinned sha256; also used by a 1.4.4 build | as is (owner to confirm, see Open questions): this is the largest dependency that stays when only the Android side moves. The owner's rule in `mods/bundled-roms.txt` (2026-12-29) is "only firmware comes from GammaOS", so this may stay. Our patches are pinned to these exact bytes | unit `test_pactool.py`, `test_sprd_*`, `test_dtbo.py`, `test_vendor_patches.py` | if Anbernic's own firmware is wanted: compare its partitions with these |
| Magisk's half in the boot image (30.6) | in GammaOS's 1.2 package, not made by us (`mods/15-update-apps.sh`, header) | as is, or maker: patch the boot image ourselves with Magisk's own tool | none | Magisk's version in boot = the app's version |
| System partition: ext4, shared blocks undone, grown to the free room of `super`, product and system_ext inside it | `scripts/build.sh` (`lptool`, `resize2fs`, `unshare_blocks`), `BOARD_EXT4_SHARE_DUP_BLOCKS` (Andy Yan's) | ours, unchanged. A LineageOS image has no GammaOS payloads, so it is smaller before the mods | unit `test_lptool.py`, `test_ext4_tools.py`; e2e `test_packing.py` | free room left after all mods, with a limit |
| Fixes in vendor parts: DisplayPort driver, charger, composer, dock tables, boot order, odm policy | `scripts/patch_vendor_dlkm.py`, `patch_vendor.py`, `patch_dtbo.py`, `patch_vendor_boot.py`, `odm_sepolicy.py` | ours. `odm_sepolicy.py` compiles the policy again from the new system: check first | unit `test_sprd_*`, `test_dtbo.py`, `test_patch_vendor.py`, `test_vendor_patches.py` | the policy compiles against the new system's policy |
| Boot picture and fastboot picture | `scripts/bootlogo.py` + `nano-bootlogo` | ours, unchanged | unit `test_bootlogo.py`, `test_logo_assets.py` | - |
| The finished image is checked: file list, labels, button map tables, charger | `scripts/check_image_files.py`, `check_buttonmap_assets.py`, `check_charger_rc.py`, `check_charger_binary.py` | ours; the charger checks read files GammaOS changed (`phh/charger.rc`) | unit `test_check_charger_rc.py`, `test_check_charger_binary.py`, `test_check_buttonmap_assets.py`; e2e `test_packing.py` | - |
| A console gets a new version by flashing the `.pac` | README "Flashing"; `installer/` (rebuilds the package from GammaOS's public download + our parts, byte for byte) | ours; the installer's catalog and texts name GammaOS as the source of the firmware | `installer/tests/e2e.sh`; unit `test_branding.py` | - |
| Update kept in place ("Update install"): `/data` stays | flashing without erasing; `setup.sh` does not run then (TODO.md 1549) | ours, not solved: the first image on the new base should erase, see Traps | none | - |
| Update from a `.zip` on the card, drawn by Nano | GammaOS's `frameworks/base/cmds/gammaos-ota` + `nano/platform/firmware/Updater.cpp`, `nano/NanoOtaRules.h`, rule in `nano/gammaos-nano.rc`; packages come from GammaOS's `gen_ota_package.sh`, which our build does not run | as is while Nano's page exists; nobody makes such a zip for Android today. Topic names (texts); the program itself is another area's | unit `test_ota_notices.py` | - |
| Online update check | `nano/NanoOtaCheck.cpp` still has GammaOS's address; off by `kOnlineOtaEnabled = false` (`NanoOtaCheck.h`) | ours: keep it off, take the address out | none found | no GammaOS server address in the image |
| LineageOS's Updater with GammaOS's changes (own server, installs packages unsigned, version by "not older") | `packages/apps/Updater` (353 lines), `init.lineage-updater.rc` (`/data/gammaos_ota`) | drop: left out of our image by `thimsy-removed-apps`. Topic names (58 text files): drop too | none | `Updater` is not in the image |

## 3. Product definition

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| The product: TrebleDroid base + LineageOS tablet, Wi-Fi only | `phh/lineage_arm64_bgN.mk`, `phh/lineage.mk`, `phh/base.mk` | ours: one product file of our own that takes TrebleDroid's `base.mk` and `common_full_tablet_wifionly.mk`. Topic product | unit `test_branding.py` (model), `test_no_drastic.py` | the product's package list compared with a kept list |
| Nano, network shares, Syncthing, GammaShares in the system | GammaOS's lines in `build/make/target/product/base_system.mk` | ours: move the lines to our product file, leave `build/make` alone | none | the four are in the package list |
| Our helpers: gammapad, gammaos-net, gammaos-ota, resolv.conf | GammaOS's block in `phh/base.mk` | ours: same product file | none | same |
| No phone parts: apps left out of the build | GammaOS comments them out in `build/make/target/product/{handheld,telephony,media,aosp,generic}_*.mk`: Dialer, messaging, Telecom, TeleService, TelephonyProvider, CalendarProvider, Camera2, DeskClock, PrintSpooler, PrintRecommendationService, ManagedProvisioning, StatementService, DeviceAsWebcam, SimAppDialog, MmsService, CarrierConfig, cell broadcast, ONS, Stk, EmergencyInfo, DynamicSystemInstallationService, BackupRestoreConfirmation | reworked: add every name to `phh/overrides/Android.mk` (next row). Risk: TeleService and TelephonyProvider are expected by the framework; LineageOS's own Wi-Fi-only tablets keep them. Topic product | none | each name is absent from the image; the image starts without them |
| Our way to leave apps out: a module that overrides them | `phh/overrides/Android.mk` `thimsy-removed-apps`: Updater, Aperture, ApertureLensLauncher, CameraExtensionsProxy, Stk, messaging, EmergencyInfo, NfcNci, Tag, SecureElement, QuickAccessWallet, Gallery2, BasicDreams, PhotoTable, EasterEgg, BuiltInPrintService, Jelly | ours, unchanged | none | as above |
| LineageOS apps that stay: Trebuchet, ExactCalculator, Glimpse, Eleven, Etar, Recorder, Seedvault, ThemePicker, LatinIME, DocumentsUI, Backgrounds | `vendor/lineage/config/common*.mk` | upstream | `scripts/check_player_provisioning.py` lists them | - |
| "No telephony" told to apps | `phh/sysconfig/no_telephony.xml` (copied to system, product, system_ext), `phh/overlay-wifionly/` (voice, SMS, operator name, mobile icon off) (GammaOS) | as is, small. TrebleDroid's `base.mk` copies the telephony feature files: take those lines out again | none | `pm list features` has no telephony; product file test |
| Lineage's hardware key and light settings (all keys, all lights) | `phh/overlay-lineage/lineage-sdk/.../config.xml` (`config_deviceHardwareKeys` 127 and wake keys, `config_deviceLightCapabilities` 255) (Andy Yan's "Lineage-ify") | maker; without it the button pages in Settings are empty | none | - |
| First values of settings: Bluetooth off, no touch sounds, no wake on lift, not awake on a charger, no mobile data kept on | GammaOS's `device/gammaos/overlay-common/` (5 values) | as is: move to an overlay of ours | none | the values are in the built SettingsProvider |
| No lock screen at first start | GammaOS's `def_lockscreen_disabled` in `vendor/lineage/overlay/common/.../defaults.xml` | as is, same overlay of ours | none | same |
| Night mode not forced by the build (`setup.sh` then sets it on) | `vendor/lineage` (Andy Yan's revert) | drop: LineageOS's default is night mode, which is what setup sets | none | - |
| Cutout: "Hide" choice for the camera hole | `phh/overlay/packages/apps/overlays/NoCutoutOverlay`, `AvoidAppsInCutoutOverlay`, one property | maker (Andy Yan's patch 0008) | none | - |
| Garbage collector the kernel supports: 23 s less black screen at the first start | `PRODUCT_ENABLE_UFFD_GC := true` in `phh/lineage_arm64_bgN.mk` (ours); GammaOS's `base.mk` says false | ours: one line in the product file. AOSP's own guess with no kernel is also "on". Wrong for kernels below 5.7. Topic product | none | the flag in the finished product |
| No AudioFX | `TARGET_EXCLUDES_AUDIOFX := true` in `phh/base.mk` (GammaOS) | as is: GammaEQ is the equalizer | none | `AudioFX` absent |
| No Google apps | commented out of `phh/lineage_arm64_bgN.mk` (ours) | ours: do not include `vendor/gapps`; GammaOS's changes there: drop | none | no `com.google.android.gms` in the image |
| Missing permission entries only logged, not a boot loop | `ro.control_privapp_permissions=log`, `vendor/lineage/config/common.mk` (Andy Yan's) | maker. GammaEQ, GammaScreenMapper and GammaShares are privileged apps; no permission list for them was found in their folders | none | build with `enforce` once and list what is missing |
| Syncthing 2.1.5, its service and access to cards | `external/gammaos-syncthing/` (prebuilt, unmodified, MPL-2.0); our group change in `syncthing.rc` | as is, but take the binary from its maker's release with the README's sha256. Topic product | its own `tests/` (not run by us) | the sha256 of the binary |
| `zstd`, `xz`, `dtc`, `inotifywait`, `tinymix`, `tinyplay` | `gammaos/utils/`, `phh/base.mk` | `zstd`: upstream module, needed by `setup.sh`. The others: drop, nothing in `nano/`, `mods/`, `gammaos/*.sh` calls them (vendor's scripts not verified) | none | - |

### Property defaults (`phh/base.mk`, `system.prop`, the product file, `vendor/lineage`)

| Property | Whose | Needed |
|---|---|---|
| `ro.build.version.*` copies, `ro.cust.cdrom`, `debug.fdsan=warn_once`, `persist.sys.fflag.override.settings_provider_model=false` | TrebleDroid | comes with it |
| `ro.adb.secure=0`, `persist.sys.usb.config=adb` | TrebleDroid (+ `WITH_ADB_INSECURE`) | yes for our tests; an open door for users: owner's choice |
| `ro.setupwizard.mode=OPTIONAL` | TrebleDroid | yes |
| `ro.surface_flinger.supports_background_blur=1` (system and vendor) | GammaOS / Andy Yan | only for Android's own screens; cheap |
| `dalvik.vm.madvise.vdexfile.size=0`, `...odexfile.size=0` | GammaOS | **yes**: black screen at each start of a large app on 1 GB |
| `ro.radio.noril`, `ro.telephony.default_network=0`, `ro.carrier`, `persist.radio.noril`, `persist.vendor.radio.noril`, `persist.vendor.sys.modem.disable`, `persist.dbg.*` (3) | GammaOS | yes: keeps vendor's modem programs quiet |
| `ro.support_hide_display_cutout=true` | Andy Yan | harmless |
| `ro.charger.enable_suspend=true` (`phh/system.prop`) | GammaOS | yes: the charging screen sleeps |
| `ro.control_privapp_permissions=log` | Andy Yan | yes, see above |
| `persist.gammaos.gamepad.enable=1` (**product** property) | ours | yes, and it must stay in product: it replaces vendor's value |
| `persist.gammaos.secondary_home=com.gammaos.secondaryhome/...` | GammaOS | yes: the home on a second screen |
| `ro.logd.size=4M` | ours | yes |
| `ro.gammaos.variant`, `ro.gammaos.build.version`, `GAMMAOS_VERSION` (`vendor/lineage/build/core/main_version.mk`) | GammaOS | no: only its updater reads them (Nano's check, off) |
| `persist.gammaos.nano.drastic_nano`, `drastic_nano.*` | GammaOS | no, already out |
| Set by `mods/50-nano.sh`: `persist.bootanim.skip_nano`, `ro.gammaos.nano.no_slide`, `persist.gammargb.control`, `persist.gammaos.performance_mode`, `persist.gammaos.shader.enable`, theme values, `persist.gammaos.qs.override_default_tiles*` (product) | ours | yes |
| `ro.gammaos.display.uhd`, `.y420` (`mods/52`), `ro.gfx.driver.0` (`mods/48`), `ro.thimsy.*` (`mods/05`) | ours | yes |

## 4. Start-up scripts of the device tree

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| Mounts `/system` for changes and does TrebleDroid's fixes without holding up the start: early part in the background, `--late` part once the animation runs | GammaOS's `phh/vndk.rc`, `phh/rw-system.sh` | reworked: put GammaOS's split on TrebleDroid's current `rw-system.sh`, or measure if it is still worth it. Topic product (only our lines in `vndk.rc`) | none | - |
| adb as root | `rw-system.sh`: `resetprop_phh service.adb.root 1` (GammaOS) | as is only if the owner wants it: our device tests rely on `adb root`, a user does not. GammaOS only | none | - |
| Unused system apps switched off once per wipe (rkpdapp, device lock, messaging, calendar store, phone); memory pressed together after start | GammaOS's `phh/phh-on-boot.sh` | reworked: keep for the ones still in the image | none | - |
| Audio restarted for the Bluetooth setting only when it changed (2 s) | ours in `phh/phh-prop-handler.sh` | ours, on TrebleDroid's file. Topic product | none | the saved value again does not restart audio |
| Charging screen: more rights, sleep | GammaOS's `phh/charger.rc` | as is. The rest of the charging screen is topic power-boot | `scripts/check_charger_rc.py` | - |
| MTK and Oppo workarounds, `ota.sh` | GammaOS in `rw-system.sh`, `vndk.rc` | as is if other handhelds are planned, else drop: the RG Cube is Unisoc | none | - |
| ext4/sepolicy build flags: `SELINUX_IGNORE_NEVERALLOWS`, `BUILD_BROKEN_DUP_SYSPROP`, VNDK 28/29 | `phh/base.mk`, `board-base.mk` | maker | none | - |

## 5. The first start

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| Nano's setup starts the install, shows its log and result | `nano/platform/firmware/SetupInstall.cpp` → `persist.gammaos.setupwizard_run` → service `gammaossetupwizard` in GammaOS's `system/core/rootdir/init.rc` | ours: the service and its three resets at post-fs-data go to an rc file of ours; keep the property names. GammaOS only (init.rc) | Nano's unit programs (Linux half); Android's trigger: none | 0→1 starts it once; `done` and `exit_code` are read |
| The installer script (apps, settings, games, swap) | GammaOS's `gammaos/setup.sh`, changed by topic product | ours or as is with credit (Apache-2.0). Our mods add most of it at build time already; `tests/fixtures/setup_nano.sh` is our stand-in for its app part | e2e `test_setup_sandbox.py`, `test_offline_mods.py` | run the real script, not the stand-in, in every run |
| App list with memory limits and a hook per app | GammaOS's `gammaos/apps.list`; `scripts/apps_list.py`, `scripts/modlib.sh` | ours: write the list ourselves; keep the path `T/etc/gammaos/apps.list` or change `is_nano_base` too | e2e `MemoryConditions`, `InstallFailures`; unit `test_small_scripts.py` | - |
| Installing safely: second try, readable error for a damaged system image, split APKs, compile left for later, memory flushed between apps | `setup.sh` `install_apps`, `extract_archive`, `flush_caches` | as is with credit | e2e `InstallFailures` (stand-in) | damaged archive: error shown, setup goes on |
| 512 MB temporary swap, 1 GB lasting swap on 1.3 GB or less, none with a swap partition | `setup.sh` part 3; GammaOS's `gammaos/gammaos-swap.sh`, service `gammaos_swap` in init.rc (`persist.gammaos.swap.size_mb`) | as is | none | size change, removal, swap partition present |
| Settings at first start: 3 buttons, app checks off, dark, Lineage's wake keys off, long press on back, battery percent, power menu entries, developer options | `setup.sh` part 2 (about 35 lines) | as is: moves to our script; some fit better in the overlay of section 3 | none | a list of the settings, compared after a run in the sandbox |
| RetroArch: files, grants, 120 Hz frame pacing, icons for Nano's menu | `setup.sh` `post_retroarch` | as is | e2e `test_offline_mods.py` (hook present) | the icons land in `/data/system/nano_icons` |
| M64Plus FZ 3.0.335 with ready settings | `mupen64plusae_3.0.335.apk`, `mupen64plusae.tar.zst` (5.6 MB, GammaOS's, not opened here), `post_mupen` | maker for the APK (Google Play only: keep a mirrored copy); ours for the settings, as done for Flycast. GammaOS only | none | - |
| Games copied only at a fresh setup; user data never replaced at a second run | `setup.sh` `FRESH_SETUP`, `/data/setupcompleted` | as is | e2e `ReRun` | - |
| A maker's own step after setup | `setup.sh` runs `/vendor/bin/setup.sh` when present (the RG Cube's vendor: not verified) | as is until checked | none | - |
| Apps compiled a minute after the first start | `nano/thimsy-dexopt.sh`, service in `nano/gammaos-nano.rc` | ours, unchanged | none | the list names every installed emulator |
| At **every** start: SELinux permissive (`setenforce 0`) | GammaOS's `gammaos/customization.sh`, service `gammaoscustomization` in init.rc | reworked: we depend on it (see Traps). First image: keep; then one line in our rc file, or an enforcing system as a project of its own. GammaOS only | none | `getenforce` on the console is what we expect |
| Magisk installed at the first start (app + `/data/adb`) | `customization.sh`, `gammaos/magisk/` (`magisk.apk`, two archives) | maker for the app; the `/data/adb` files are made from the same version. GammaOS only | none | app version = boot image's version |
| More first settings: 30 minute screen time, Bluetooth off, taskbar on, black theme, no gesture hint, animation speeds; vendor's `customization*.sh` hooks | `customization.sh` | reworked: into the one setup script; two scripts write the same settings today (screen time 1800000, then setup's 240000) | unit `test_screen_timeout.py` (the menu only) | one place sets each setting |
| Quick Resume's fast copies of games | GammaOS's `gammaos/nano_cache.sh`, services `nano_cache_*` in init.rc, called by Nano (`sys.gammaos.nano.cache_op`) | as is with credit; services to our rc file. Topic product (DraStic part out) | none | populate, mount, sync back, clear, full disk: in a sandbox |
| Dimming without flicker (Nano's "DC Dimming Emulation") | services `gammaosdcdimming_enable/_disable` in GammaOS's `init.rc` on `persist.gammaos.dcdimmingemulation`: they switch Android's extra dim | as is: to our rc file. GammaOS only | none | the property switches the setting |
| Memory report script | `gammaos/meminfo.sh` | drop: no copy rule, not in the image | - | - |
| LineageOS's setup wizard as rewritten by GammaOS: runs the script and shows the log, controller page, stick test, A/B keys, short page list, reboot at the end | `packages/apps/SetupWizard` (1272 lines: `LineageSettingsActivity`, `StickTestView`, `SetupWizardExitActivity`) | upstream app + drop the pages: Nano's wizard is what people see. But full Android's first start (without Nano) then has no install step: decide. Topic names (2 files) | none | the app is installed (its folder holds the log) |

## 6. Our `mods/*.sh`: one row each

All: `mods/` and `scripts/modlib.sh`, ours, carried over as **ours**. The third column says only what must change.

| Mod | What it does | GammaOS files or strings it needs; change | Test today | Test to add |
|---|---|---|---|---|
| (all) `scripts/modlib.sh` | `is_nano_base`, setup steps, payloads | `T/etc/gammaos/apps.list`; exact lines in `setup.sh` ("Starting configuration of the Thimsy system...", `mkdir -p /data/setupcompleted`); its functions `step`, `run`, `own_app_data`, `extract_archive` | `test_small_scripts.py` | missing base files stop the build, never skip |
| `05-version` | Thimsy's name and version | **stops** unless `ro.lineage.version` is `GammaOS_Next_...v1.4.4`; also `ro.build.user/host`, model names. Must accept LineageOS's string | e2e `test_05_*`, `test_branding.py` | LineageOS's string |
| `10-update-emulators` | RetroArch, Flycast, PPSSPP; cores, controller profiles, menu combo, cropped shaders | the three old APKs (exactly one each) and **`retroarch.tar.zst`** (about 1.1 GB unpacked): `retroarch.cfg`, assets, overlays, shaders, profiles are GammaOS's. Build the archive from libretro's own releases, as `linux/package/` does. Large | `test_cache_mods.py`, `test_shipped_cores.py`, `test_ra_*`, `test_mame_opt.py`, `test_trigger_pins.py` | our archive against a kept list of files and `retroarch.cfg` values |
| `12-trim-overlays` | 42 unused icon, font, cutout overlays out | none (LineageOS has them too) | e2e `test_12_overlays` | - |
| `15-update-apps` | Aurora, Brave, Fulguris; removes MiXplorer, Daijisho, DraStic; default browser | needs the old Aurora and Firefox APKs and their `apps.list` lines to replace; removals fall away. Becomes "add" | e2e `test_15_update_apps`, `DefaultBrowser`; `test_no_drastic.py` | works on an image without them |
| `16-brave-first-run` | Brave without questions | `apps.list` hook | `test_brave_first_run.py` | - |
| `25-usb-mtp` | file transfer on by default | setup step | e2e `test_25_usb_mtp` | - |
| `26-emulator-settings` | our Flycast and PPSSPP settings | archive names, calls `post_flycast`, `post_ppsspp` | e2e `test_26_*`, `test_emulator_settings.py` | - |
| `27-controller-layout` | layout of the Cube's pad (484b:1101) | our PPSSPP archive | e2e `test_27_*` | - |
| `30-bundled-roms` | one free game per system, box art | takes folders and `systeminfo.txt` files from `roms.tar.zst`; no game any more. Use the "no pack" way Linux uses (`bundled_roms.py` with `-`) and `mods/nano-systems.txt` for the folders | `test_bundled_roms.py`, e2e `test_30_*` | the folder list is the same as today |
| `37-esde` | ES-DE's app on the 1.2 base | GammaOS's `MAGISK_ES-DE_fix.zip`; **drop** with the 1.2 base | e2e `test_37_*` | - |
| `40-added-apps` | Dolphin, ARMSX2, Azahar, Joey64, WatermelonDS, SeedlessDS, hakuX, Vita3K, YabaSanshiro 2, ScummVM, a game, two GPU drivers | `apps.list` | e2e `test_40_45_46_added_apps`, `test_data_lint.py` | - |
| `45-armsx2-malisx2`, `45-azahar-malisx2`, `45-dolphin-malisx2` | GPU driver choice at first start | `apps.list` hooks, `own_app_data` | e2e `test_45_*` | - |
| `45-replace-dolphin` | Dolphin with another key replaced, saves kept | `apps.list` hook | `test_dolphin_replace.py` | - |
| `46-scummvm-game` | Beneath a Steel Sky in ScummVM's list | hook, the game pack | e2e `test_46_*` | - |
| `47-hakux-folder` | hakuX: folder grant, driver | hook; Nano's `uri_grant` command (topic network/files) | e2e `test_47_*`, `test_hakux.py` | - |
| `48-panvk` | PanVK driver app | `ro.gfx.driver.0` not set by the base | e2e `test_48_panvk` | - |
| `49-joey64-first-run` | Joey64 ready to play | hook | `test_joey64.py` | - |
| `50-nano` | themes, fonts, tiles, Android Games, defaults | folders `T/etc/nano_xmb/{daijishou,icons_retroarch,fonts}` from Nano's Android.bp; stops if the base already sets the properties | e2e `test_50_nano`, `test_fontpack.py` | - |
| `51-buttonmap-arcade`, `54-shaders`, `55-hotkeys`, `56-dolphin-wii`, `57-boot-sound`, `59-ds-layouts` | data files for Nano | **skip silently** without `apps.list` | e2e/unit of the same names (`test_55_hotkeys`, `test_54_shaders`, ...) | each file present in the finished image |
| `52-monitor-4k` | 4K60 output | our SurfaceFlinger (looks for the property's name in the binary) | e2e `test_52_monitor_4k` | - |
| `58-bootanimation` | our start animation | an existing `bootanimation.zip` (LineageOS has one) | e2e `test_58_bootanimation` | - |
| `60-player-slots` | which player each emulator gives a pad | `T/etc/gammapad/` | `test_padmerge56.py` | - |

## 7. Apps

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| ShaderControl: screen shaders, Nano's pause screen in apps | `packages/apps/ShaderControl` (GammaOS) | as is; the most used by Nano. Topics shaders, keyboard, names | unit `test_border_shader.py` (shader only) | - |
| GammaEQ: equalizer | `packages/apps/GammaEQ` (privileged) | as is. GammaOS only | none | starts with its permissions |
| GammaScreenMapper: buttons as touches | `packages/apps/GammaScreenMapper` (privileged) | as is. GammaOS only | none | - |
| JoystickLedPicker: stick lights | `packages/apps/JoystickLedPicker` | as is. GammaOS only | none | - |
| SecondaryDisplayControl, DualStackControl, SecondaryHome: two screens | `packages/apps/...` | as is. Topic names (texts); GammaOS only for the code | none | - |
| LaunchGuardControl: memory guard per app | `packages/apps/LaunchGuardControl` | as is. Topic names (texts) | none | - |
| GammaShares: network shares in Files | `packages/apps/GammaShares` (one provider, privileged) | as is. GammaOS only | none | - |
| Trebuchet: taskbar on small screens with 3 buttons, All Apps in it, a second bar on a second screen, "clear all" beside screenshot, wallpaper on the second screen, no blur with black frame insertion | `packages/apps/Trebuchet` (43 files, 1643 lines; mostly `quickstep/.../taskbar/`; `persist.gammaos.taskbar.phone`, setting `gamma_phone_taskbar_toggle`) | as is, else reworked later. The property and the setting are also in GammaOS's `frameworks/base`: move both sides together. "Clear all" and the look changes are also LineageOS picks and Andy Yan's patches. GammaOS only | none | the bar appears on a small 4:3 and a square screen |
| Our app for native games | `mods/50-nano.sh` (Android Games) | ours | e2e `test_50_nano` | - |
| In GammaOS, not in our image: DrasticSf, drastic-nano, GammaBrowser, GammaToast, GammaDisplayLoading, Daijisho, MiXplorer, Firefox, DraStic, `com.gamma.analogcalibrator.apk`, PHH Superuser | `packages/apps/`, `gammaos/` | drop: topics no-drastic and product took them out; the last two have no copy rule. The no-drastic topic then has nothing to remove and ends | unit `test_no_drastic.py` | keep the test: no DraStic name in the image |
| LineageOS's own: SimpleDeviceConfig, SimpleSettingsConfig (empty lists), LineageCustomizer (TV only) | `packages/apps/` | upstream: LineageOS projects, not GammaOS's | - | - |
| TrebleDroid's settings app | `treble_app/`; not in the image: `vendor/hardware_overlay` is commented out in `phh/base.mk`, its permission file is still copied | drop | - | the permission file goes too |
| Android TV version | `device/lineage/atv`, `device/google/atv`, `packages/apps/TvSystemUI` (GammaShade), `device/gammaos/` (all but `overlay-common`, `sysconfig`, `default-permissions`), `phh/lineage_tv_*`, `buildtv*.sh` | drop: only `lineage_tv_arm64_bvN.mk` uses them, which we never build. Copy kept in GammaOS's repository if a TV build is ever wanted | none | - |

## 8. Names (topic names, 258 files)

| Feature | Where it lives today | How it is carried over | How it is tested today | Test to add |
|---|---|---|---|---|
| "Thimsy" instead of "GammaOS" in added apps, all languages | DualStackControl, LaunchGuardControl, SecondaryDisplayControl, ShaderControl, gammaos-ota | ours: write into the apps once they are our copies, then no patch | unit `test_branding.py` | - |
| "Handheld settings" page and icon | `packages/apps/Settings/res/values*/gammaos_toolbox_strings.xml`, `ic_gammaos_toolbox.xml` | ours: new files on LineageOS's Settings | unit `test_branding.py` | - |
| Controller page texts | `packages/apps/LineageParts` (65 files) | ours, with topic pad-pages | same | - |
| SetupWizard, Updater, TvSettings texts | 61 files | drop with those changes (SetupWizard: LineageOS's own name shows in full Android's setup; check) | same | no "GammaOS" in any text of the image |
| Device and MTP names, model | `mods/05-version.sh`, `phh/lineage_arm64_bgN.mk` | ours | `test_branding.py` | - |

## Not features

- **Seedvault** (270 files, 11620 lines): GammaOS has another, older state of the app than its upstream branch (old plugin classes back, no GammaOS name in the file list). Take LineageOS's. Not compared line by line.
- **Messaging**: two of Andy Yan's patches (mark as read); the app is not in our image. **Etar**: five `.gitignore`. **ExactCalculator**: unchanged. **vendor/gapps**: Google's files, not included.
- **vendor/lineage**: GammaOS's logo in `bootanimation/` (111353 of 111414 lines), one APN entry, version strings, target release name.
- **SetupWizard**: logo, licence headers, layout of the welcome page, texts. **device/phh/treble**: about 100 generated `lineage_*.mk`, `AndroidProducts.mk`, call recording overlay, `NoKeyguardFrameworkOverlay` (no product installs it), phone key layouts, `phh-securize`, `phh-ota` and vendor helpers GammaOS took out (Samsung, Xiaomi, Oppo, Huawei): they come back with TrebleDroid's `base.mk` and do nothing on a Cube, but cost room.
- **GammaOS's root scripts**: `build.sh`, `buildtv*.sh`, `gen_ota_package.sh`, `update-gapps.sh`, `upload*.sh`, `vendor/magisk` (old, Android 10; not our Magisk).
- `PRODUCT_REMOVE_PACKAGES` lists in `phh/base.mk`: this build system does not read the variable (our note in the file).

## Traps

1. **A mod that skips looks like a mod that worked.** `is_nano_base` only tests for `T/etc/gammaos/apps.list`. Without that file six mods print one line and leave (hotkeys, shaders, DS layouts, boot sound, arcade tables, Dolphin Wii), others take the 1.2 branch, which expects the 1.2 release's files. Make "base not known" an error before anything else, and take the 1.2 branch out.
2. **SELinux is off at run time, and we lean on it.** `customization.sh` runs `setenforce 0` at every start. `nano/NanoEmuSync.h`, `nano/platform/firmware/Volumes.cpp` and others say so for the emulators' card folders. On LineageOS without that script the system enforces: Nano, gammapad, Syncthing, setup and the card paths can fail with no message but a log line. Topic access holds rules only for what was noticed.
3. **`setup.sh` is an interface.** Mods insert at two exact lines and call its functions; 12 hooks run inside it. New wording means "step not found" at build time at best. Keep names and anchors.
4. **The install log lies in LineageOS's setup wizard's own folder** (`/data/data/org.lineageos.setupwizard/files/gammaos_setup.log`). Nano reads it there. Without that app the folder is missing and Nano has no log to show (not tried). Move the log to a folder of ours, in both places at once.
5. **The three `persist.gammaos.setupwizard_*` values are set back at each start** (post-fs-data in `init.rc`), otherwise an interrupted setup never starts again or starts by itself. This, the services for setup, swap, cache and customization, and the storage folders' modes are in GammaOS's `init.rc`, a file the LineageOS base replaces.
6. **`/data/setupcompleted` has several readers**: `setup.sh` (games, no overwriting), `customization.sh` (first run or not), `thimsy-dexopt.sh`. It must be made last.
7. **Order of the two first-start scripts.** `customization.sh` and `setup.sh` both start after boot completed and both set screen time and night mode, side by side. Magisk is installed by the first, not the second. Dropping `customization.sh` as "only settings" loses Magisk, permissive mode and vendor's hooks.
8. **Properties: product wins over vendor.** The Cube's vendor `build.prop` (GammaOS 1.2) sets the Quick Settings tiles (`mods/50-nano.sh`), and a vendor may set the controller switch (`phh/base.mk`). Ours win only because they are in product. Moved to system properties, the build looks the same and vendor's values win.
9. **vendor's policy and the system's policy are a pair.** `odm_sepolicy.py` compiles the pair. New types on one side only, or rules left out with GammaOS's sepolicy, stop the build or, worse, make init compile the policy at start.
10. **Taking phone apps out is not a list, it is code.** GammaOS's framework has changes to start without some services (`sys.gammaos.minimal_boot`); LineageOS's has none. Which change belongs to which package was not worked out here. Remove them in groups, with a start on the console after each.
11. **Missing privileged permission entries.** With LineageOS's own `enforce` the system does not start when one entry is missing. Keep `log`, or write the lists first.
12. **Signature of system apps and kept `/data`.** Same test keys on both sides, so an update in place could start; settings databases, app ids of removed system apps and GammaOS's own keys in the settings may still not fit. Not tried. Safest: the first image on the new base erases, and says so.
13. **Room.** LineageOS + TrebleDroid's full `base.mk` bring back what GammaOS cut. The image must fit `system_a` after about 20 APKs and the archives; `build.sh` stops when it does not.
14. **`PRODUCT_ENABLE_UFFD_GC` must be read last.** Set false by GammaOS in `base.mk`, true in the product file. Wrong value: nothing breaks, the first start is 23 s longer.
15. **M64Plus FZ, Magisk and `retroarch.tar.zst` exist only in GammaOS's tree today** (large file storage). Copy them with checksums before the old tree is given up.
16. **GammaOS's `base.mk` takes out much of TrebleDroid's** (hardware overlays, key layouts, telephony, `ro.logd.*`). With the maker's file, `vendor/hardware_overlay` is active again: its overlays for other devices then apply wherever their conditions match (not checked for the Cube).
17. **`T/etc/fenix-*.apk` and the old Aurora must exist for mod 15 today.** On a clean image the mod stops the build; that is the good case, the "exactly one file" checks in mod 10 as well.
18. **The version string is read in other places**: Nano's System Information, `mods/05`, `ro.lineage.releasetype`. The name `bgN` is in script file searches (`lineage-21.0-*-UNOFFICIAL-arm64_bgN.img`).

## Open questions

- Does the firmware (vendor, kernel, boot image with Magisk) stay GammaOS's 1.2 package? `mods/bundled-roms.txt` (2026-12-29) says "only firmware comes from GammaOS", which reads as yes; no plan for another source was found.
- Does the RG Cube's vendor hold `/vendor/bin/setup.sh` or `customization*.sh`, or scripts that call `xz`, `dtc`, `inotifywait`, `tinymix`? The vendor image was not opened.
- What of `retroarch.tar.zst` is GammaOS's own work (`retroarch.cfg`, overlays) and what is libretro's? The archive is not among the unpacked ones; a list of its files is needed before a replacement is written. The same for `mupen64plusae.tar.zst`.
- Must full Android (without Nano) still have an install step in its setup? Today GammaOS's changed wizard gives it.
- Should adb stay open and root in builds for users? Today `ro.adb.secure=0` and root adb come from TrebleDroid and GammaOS.
- Which of the 300 maker patches are really in GammaOS's tree unchanged? Seen: the patch files and some of their results, no full comparison.
