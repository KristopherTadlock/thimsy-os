/*
 * Copyright (C) 2026 GammaOS
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

// Network Shares (Settings > Network Shares): add and edit SMB, NFS, WebDAV and FTP shares.
//
// This screen only edits configuration. The share is mounted by whatever watches
// persist.gammaos.share.<n>.enabled: on Android the gammaos-sharefs FUSE daemon, which init starts
// and stops off that key; on Linux thimsy-session's Shares module, which mounts SMB and NFS with the
// kernel's clients (linux/docs/session.md, "Network shares"). Nothing here controls a service.
// Storage and the credential encoding come from NanoShareConfig.cpp (moved from the daemon's
// share_config.cpp, whose encoding the firmware still calls, and which Settings and TvSettings
// mirror in Java), so a share added anywhere is the same share.
//
// Which protocols the type chooser offers is the platform's: SMB and NFS need
// Cap::NetworkShares, WebDAV and FTP Cap::NetworkSharesFuse (Android has both; Linux has the second
// once thimsy-sharefs ships, WEBDAV). The Syncthing row needs Cap::Syncthing.
//
// Once a share is mounted it appears at /mnt/shares/<name>, which is an ordinary path: the folder
// picker behind "Media Folders" lists it (see NanoMenuPS3Folder.cpp), the File Explorer
// copies to and from it, and the media players stream off it with no protocol knowledge at all.

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoAppFiles.h"  // sdLexical, sdUnder: whether a path is on a share
#include "NanoI18n.h"      // trDyn() runtime translation of hardcoded UI strings
#include "NanoPlatform.h"  // nanoplat::get().has(): which protocols this platform mounts
#include "NanoShareConfig.h"

#include <cutils/properties.h>
#include <stdio.h>
#include <string.h>
#include <utils/Log.h>

#include <string>
#include <vector>

namespace android {

using nanoshare::ShareConfig;
using nanoshare::ShareType;
using nanoshare::ShareError;
using nanoshare::kMaxShares;

// Dialog theme keys owned by this screen (see applyThemeSetting).
static const int kNsTypeDlg   = 35;   // share-type chooser
static const int kNsRemoveDlg = 36;   // remove-share confirm

// The share-type chooser's option order. The chooser lists the types this platform offers
// (nsOfferedTypes), in this order; its index is what applyThemeSetting hands back.
static const ShareType kNsTypeOrder[] = {
    ShareType::kSmb, ShareType::kNfs, ShareType::kWebdav, ShareType::kFtp,
};

// Whether this platform mounts shares of type t: SMB and NFS with Cap::NetworkShares, WebDAV and
// FTP with Cap::NetworkSharesFuse (a user-space file system). Android: all four. Linux: SMB and NFS
// with the kernel's clients (SHARES), WebDAV and FTP once thimsy-sharefs ships (WEBDAV).
static bool nsTypeOffered(ShareType t) {
    const nanoplat::Platform& platform = nanoplat::get();
    switch (t) {
        case ShareType::kSmb:
        case ShareType::kNfs:    return platform.has(nanoplat::Cap::NetworkShares);
        case ShareType::kWebdav:
        case ShareType::kFtp:    return platform.has(nanoplat::Cap::NetworkSharesFuse);
        default:                 return false;
    }
}

// The chooser's options: kNsTypeOrder less what this platform does not mount.
static std::vector<ShareType> nsOfferedTypes() {
    std::vector<ShareType> out;
    for (ShareType t : kNsTypeOrder)
        if (nsTypeOffered(t)) out.push_back(t);
    return out;
}

// The type a new share starts with: the first one offered. That is SMB wherever any is, by far the most
// common on a home network.
static ShareType nsFirstType() {
    const std::vector<ShareType> offered = nsOfferedTypes();
    return offered.empty() ? ShareType::kSmb : offered.front();
}

// What the list's Add Share row says it connects to, naming only the offered protocols.
static std::string nsOfferedTypesText() {
    const std::vector<ShareType> types = nsOfferedTypes();
    std::string out;
    for (size_t i = 0; i < types.size(); i++) {
        if (i > 0) out += (i + 1 == types.size()) ? " or " : ", ";
        out += nanoshare::shareTypeName(types[i]);
    }
    return out;
}

// Why a share of a type this platform does not mount cannot be switched on ("" when it can). A
// stored share keeps its type; only switching it on is refused.
static std::string nsTypeProblem(const ShareConfig& c) {
    if (c.type == ShareType::kUnknown || nsTypeOffered(c.type)) return std::string();
    return std::string("This system cannot connect to ") + nanoshare::shareTypeName(c.type) +
           " shares yet. Choose another share type.";
}

// Why share c cannot be switched on, as a short sentence, or "" when it can: it is incomplete, of a
// type this platform does not mount (never on Android, which mounts all four), or another share that
// is on has its name, and so its folder. A share that is on already is not asked about the last.
static std::string nsProblem(const ShareConfig& c) {
    std::string problem = nanoshare::shareProblem(c);
    if (problem.empty()) problem = nsTypeProblem(c);
    if (problem.empty() && !c.enabled && nanoshare::otherShareNamed(c.name, c.slot, true) != 0)
        problem = trDyn("Another share with this name is switched on. Rename one of them first.");
    return problem;
}

// What each protocol calls the thing that goes in the "path" field, and what a blank port means.
// Getting this wrong is the most common reason a share does not mount, so the row says the right
// word for the protocol the user picked rather than a generic "Path".
static const char* nsPathLabel(ShareType t) {
    switch (t) {
        case ShareType::kSmb:    return "Share Name";
        case ShareType::kNfs:    return "Export Path";
        case ShareType::kWebdav: return "Remote Folder";
        case ShareType::kFtp:    return "Remote Folder";
        default:                 return "Path";
    }
}

// What a blank port means. WebDAV moves to 443 once HTTPS is on, so the hint the row shows tracks
// the encryption toggle rather than being fixed per protocol.
static int nsDefaultPort(const ShareConfig& c) {
    switch (c.type) {
        case ShareType::kSmb:    return 445;
        case ShareType::kNfs:    return 2049;
        case ShareType::kWebdav: return c.useTls ? 443 : 80;
        case ShareType::kFtp:    return 21;
        default:                 return 0;
    }
}

// NFS authorises by client address, not by account, so a username/password would be a field that
// silently does nothing. Hide them rather than collect input we would throw away.
static bool nsUsesCredentials(ShareType t) { return t != ShareType::kNfs; }

// ---- list screen ----------------------------------------------------------

void NanoMenu::buildSharesList(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = NS_LIST;
    out.title = "Network Shares";
    GLuint nmap = nmapForIcon(6);   // network glyph
    GLuint nicon = iconTexForIcon(6);   // colour tex so the DSi/Minima flat card is never blank / glass-leaked

    std::vector<ShareConfig> shares = nanoshare::loadShares();
    for (const ShareConfig& c : shares) {
        Ps3Item it; it.kind = PS3_NS_SHARE; it.a = c.slot;
        it.label = c.name;
        // The subtitle is what the user needs to tell two shares apart at a glance.
        it.desc = std::string(nanoshare::shareTypeName(c.type)) + "  " + c.host +
                  (c.path.empty() ? std::string() : "/" + c.path);
        // Distinguish "the user turned this off" from "it is on but not connected": the second is
        // a problem to look at, the first is not.
        // A failed attempt is reported by its label ("Sign-in refused"); the editor explains it. Asked
        // before the mount: an error is cleared once a share mounts, so a mount beside one is the dead
        // one of the connection before an edit.
        const ShareError err = nanoshare::shareError(c.slot);
        if (!c.enabled)                                       it.value = "Off";
        else if (err != ShareError::kNone)                    it.value = nanoshare::shareErrorLabel(err);
        else if (nanoshare::isShareMounted(c.name))    it.value = "Connected";
        else                                                  it.value = "Connecting...";
        it.iconTex = nicon; it.nmapTex = nmap;
        it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    }

    if ((int)shares.size() < kMaxShares) {
        Ps3Item it; it.kind = PS3_NS_ADD; it.label = "Add Share";
        // Names the protocols this platform mounts. With all four (Android) it is the text as it was,
        // "Connect to an SMB, NFS, WebDAV or FTP server on your network."
        it.desc = "Connect to an " + nsOfferedTypesText() + " server on your network.";
        it.iconTex = iconTexForIcon(22); it.nmapTex = nmapForIcon(22);
        it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    } else {
        Ps3Item it; it.kind = PS3_DATA_LEAF;
        char b[160]; snprintf(b, sizeof(b), trDyn("All %d shares are in use"), kMaxShares);
        it.label = b;
        it.desc = "Remove a share before adding another.";
        it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 0.55f;
        out.items.push_back(it);
    }

    // Syncthing lives here with the other ways of reaching files over the network. A plain
    // leaf: the PS3_DATA_LEAF dispatch opens the client by its English label
    // (NanoMenuPS3Menu.cpp), so the label stays untranslated like the top-level leaves. Shown only
    // where the platform runs Syncthing (Cap::Syncthing: Android; Linux where the image carries the
    // marker syncthing, which the syncthing package installs with the pack; CU-SYNCTHING-1).
    if (nanoplat::get().has(nanoplat::Cap::Syncthing)) {
        Ps3Item it; it.kind = PS3_DATA_LEAF; it.label = "Syncthing";
        it.desc = trDyn("Keep folders on this device in sync with your other devices and computers. Runs in the background.");
        it.iconTex = nicon; it.nmapTex = nmap;
        it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    }
}

void NanoMenu::nsOpenList() {
    std::vector<Ps3Item> ps = ps3CurItems(); int pSel = ps3CurSel();
    Ps3Level lvl; buildSharesList(lvl); mPs3Stack.push_back(lvl);
    mPs3SubParentItems = ps; mPs3SubParentIdx = pSel; mPs3SubChildItems = mPs3Stack.back().items;
    mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
    mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f;
}

// ---- editor screen --------------------------------------------------------

void NanoMenu::buildShareEditor(Ps3Level& out) {
    out.items.clear(); out.sel = 0; out.screenKind = NS_EDITOR;
    ShareConfig c;
    if (!nanoshare::loadShare(mNsEditSlot, &c)) {
        // A brand-new share has no name yet, so loadShare finds nothing. Show the blank form.
        c.slot = mNsEditSlot;
    }
    out.title = c.name.empty() ? "New Share" : c.name;

    auto add = [&](const char* label, int field, const std::string& value) {
        Ps3Item it; it.label = label; it.kind = PS3_NS_FIELD; it.a = field;
        it.value = value; it.iconTex = 0; it.nmapTex = 0;   // clean icon-free form rows
        it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
    };

    // Enabled sits at the top but is only meaningful once the share is complete; say why when it
    // is not, instead of letting the user turn on a mount that cannot succeed. The value is the switch
    // itself also then: a press on a share that is on (Android's own Settings edits the same keys)
    // switches it off.
    const std::string problem = nsProblem(c);
    { Ps3Item it; it.label = "Enabled"; it.kind = PS3_NS_FIELD; it.a = NSF_ENABLED;
      it.value = c.enabled ? "On" : "Off";
      it.desc = problem;
      it.iconTex = 0; it.nmapTex = 0;
      // Grey the row while the share cannot be switched on so it reads as unavailable, not broken.
      float g = (problem.empty() || c.enabled) ? 1.0f : 0.55f;
      it.iconR = it.iconG = it.iconB = g;
      out.items.push_back(it); }

    add("Name", NSF_NAME, c.name.empty() ? "(required)" : c.name);
    add("Type", NSF_TYPE, c.type == ShareType::kUnknown
                              ? "(required)" : nanoshare::shareTypeName(c.type));
    add("Server", NSF_HOST, c.host.empty() ? "(required)" : c.host);
    // No port row for NFS: the client asks the server's portmapper where nfsd and mountd are
    // listening, so a port typed here would be ignored.
    if (c.type != ShareType::kNfs) {
        char b[64];
        if (c.port > 0) snprintf(b, sizeof(b), "%d", c.port);
        else            snprintf(b, sizeof(b), trDyn("Default (%d)"), nsDefaultPort(c));
        add("Port", NSF_PORT, b);
    }
    add(nsPathLabel(c.type), NSF_PATH, c.path.empty() ? "(none)" : c.path);

    if (nsUsesCredentials(c.type)) {
        add("Username", NSF_USER, c.user.empty() ? "Guest" : c.user);
        // Never show the stored password back, not even decrypted: a fixed-width mask also hides
        // its length. An empty one still has to read as empty so "no password set" is obvious.
        add("Password", NSF_PASS, c.password.empty() ? "(none)" : "********");
        if (c.type == ShareType::kSmb)
            add("Workgroup", NSF_DOMAIN, c.domain.empty() ? "(none)" : c.domain);
    } else {
        Ps3Item it; it.kind = PS3_DATA_LEAF; it.label = "Access";
        it.value = "By address";
        it.desc = "NFS servers grant access by device address rather than by account, so the "
                  "export on the server must allow this device.";
        it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 0.55f;
        out.items.push_back(it);
    }

    // Encryption is its own row rather than being inferred from the port, because a NAS commonly
    // serves WebDAV over TLS on a port of its own. SMB negotiates its own; NFS has none.
    if (c.type == ShareType::kWebdav || c.type == ShareType::kFtp) {
        Ps3Item it; it.label = (c.type == ShareType::kWebdav) ? "Use HTTPS" : "Use FTPS";
        it.kind = PS3_NS_FIELD; it.a = NSF_TLS;
        it.value = c.useTls ? "On" : "Off";
        it.desc = (c.type == ShareType::kWebdav)
                      ? "Connect with https instead of http."
                      : "Connect with FTP over TLS.";
        it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 1.0f;
        out.items.push_back(it);
        if (c.useTls) {
            Ps3Item ss; ss.label = "Allow Self-Signed Certificate";
            ss.kind = PS3_NS_FIELD; ss.a = NSF_SELFSIGNED;
            ss.value = c.allowSelfSigned ? "On" : "Off";
            ss.desc = "Accept a server certificate that is self-signed or made for another "
                      "name, as most home NAS boxes use. The connection stays encrypted.";
            ss.iconTex = 0; ss.nmapTex = 0; ss.iconR = ss.iconG = ss.iconB = 1.0f;
            out.items.push_back(ss);
        }
    }

    add("Read Only", NSF_READONLY, c.readOnly ? "On" : "Off");

    // Live state, so a share that is on but not connecting is visible here rather than only by
    // noticing an empty folder later.
    { Ps3Item it; it.kind = PS3_NS_FIELD; it.a = NSF_STATUS; it.label = "Status";
      if (!c.enabled) it.value = "Not connected";
      else if (const ShareError e = nanoshare::shareError(c.slot);
               e != ShareError::kNone) {
          // The daemon's last attempt failed and init will try again; say why it failed. Before the
          // mount, as in the list.
          it.value = nanoshare::shareErrorLabel(e);
          it.desc = nanoshare::shareErrorHint(e, c.type);
      } else if (nanoshare::isShareMounted(c.name)) {
          it.value = "Connected";
          char b[320];
          snprintf(b, sizeof(b), trDyn("Available at %s"), nanoshare::shareMountPoint(c.name).c_str());
          it.desc = b;
      } else {
          it.value = "Connecting...";
          it.desc = "If this does not change, check the server address and sign-in details.";
      }
      it.iconTex = 0; it.nmapTex = 0; it.iconR = it.iconG = it.iconB = 0.55f;
      out.items.push_back(it); }

    add("Remove Share", NSF_DELETE, "");
}

void NanoMenu::nsOpenEditor(int slot, bool isNew) {
    if (slot < 1 || slot > kMaxShares) return;
    mNsEditSlot = slot;
    mNsEditIsNew = isNew;
    std::vector<Ps3Item> ps = ps3CurItems(); int pSel = ps3CurSel();
    Ps3Level lvl; buildShareEditor(lvl); mPs3Stack.push_back(lvl);
    mPs3SubParentItems = ps; mPs3SubParentIdx = pSel; mPs3SubChildItems = mPs3Stack.back().items;
    mPs3SubDir = 1; mPs3SubAnimStart = mEffectTime; mPs3SubAnim = 0.0f;
    mPs3AnimItem = 0.0f; mPs3ItemAnimStart = -1.0f;
}

void NanoMenu::nsAddShare() {
    int slot = nanoshare::firstFreeSlot();
    if (slot == 0) return;   // the list screen already says why; nothing to do
    // Seed the slot with a sensible default so the editor has something to show and the share has
    // an identity from the moment it exists. Not stored, every row of the editor would do nothing.
    if (!nanoshare::saveShare(nanoshare::newShare(slot, nsFirstType()))) {
        nanoshare::deleteShare(slot);
        feInfoDialog(trDyn("Cannot Save"), trDyn("The share settings could not be saved."));
        return;
    }
    ALOGI("shares: created slot %d", slot);
    nsOpenEditor(slot, true);
}

void NanoMenu::nsDiscardIfUnconfigured() {
    if (!mNsEditIsNew || mNsEditSlot < 1) return;
    ShareConfig c;
    if (nanoshare::loadShare(mNsEditSlot, &c)) {
        // Untouched: still what Add Share made. Anything the user did type is worth keeping, even if
        // incomplete.
        if (nanoshare::sameSettings(c, nanoshare::newShare(mNsEditSlot, nsFirstType()))) {
            ALOGI("shares: discarding unconfigured slot %d", mNsEditSlot);
            nanoshare::deleteShare(mNsEditSlot);
        }
    }
    mNsEditIsNew = false;
    // The list underneath is rebuilt by the pop that follows this call.
}

// Follow the mount state while a shares screen is open.
//
// Enabling a share only sets a property; init then starts the daemon, which connects to the server,
// which can take seconds. Rebuilding on a timer alone would fight the user (it resets nothing, but
// it would rebuild 60 times a second), so the rebuild is gated on the set of mounted shares
// or their reported errors actually changing. Reading /proc/self/mountinfo and four properties
// once a second is cheap and never blocks.
void NanoMenu::nsTick() {
    if (mPs3Stack.empty()) return;
    const int kind = mPs3Stack.back().screenKind;
    if (kind != NS_LIST && kind != NS_EDITOR) return;
    if (mEffectTime < mNsNextPoll) return;
    mNsNextPoll = mEffectTime + 1.0f;

    // The error each slot's daemon last reported is part of it, so a failure to connect shows up
    // while the screen is open instead of after leaving and coming back.
    std::string sig;
    for (const std::string& n : mountedShareNames()) { sig += n; sig += '\n'; }
    for (int slot = 1; slot <= nanoshare::kMaxShares; slot++) {
        sig += nanoshare::shareErrorKey(nanoshare::shareError(slot));
        sig += '\n';
    }
    if (sig == mNsMountSig) return;
    mNsMountSig = std::move(sig);
    nsRefreshStackLevels();
    mDisplayDirty = true;
}

void NanoMenu::nsRefreshStackLevels() {
    for (auto& lvl : mPs3Stack) {
        int keep = lvl.sel;
        if (lvl.screenKind == NS_LIST) {
            buildSharesList(lvl);
        } else if (lvl.screenKind == NS_EDITOR && mNsEditSlot > 0) {
            buildShareEditor(lvl);
        } else {
            continue;
        }
        int n = (int)lvl.items.size();
        if (keep >= n) keep = n - 1;
        lvl.sel = keep < 0 ? 0 : keep;
    }
}

// ---- field editing --------------------------------------------------------

void NanoMenu::nsToggleEnabled() {
    ShareConfig c;
    if (!nanoshare::loadShare(mNsEditSlot, &c)) return;
    if (!c.enabled) {
        // Refuse to enable something that cannot mount, and say what is missing. Otherwise the
        // daemon fails in the log and the UI just sits on "Connecting..." forever.
        const std::string problem = nsProblem(c);
        if (!problem.empty()) {
            feInfoDialog("Cannot Connect Yet", problem);
            return;
        }
    }
    if (nanoshare::setShareEnabled(mNsEditSlot, !c.enabled))
        ALOGI("shares: slot %d %s", mNsEditSlot, c.enabled ? "disabled" : "enabled");
    else
        feInfoDialog(trDyn("Cannot Save"), trDyn("The share settings could not be saved."));
    nsRefreshStackLevels();
}

void NanoMenu::nsSetType(int typeIdx) {
    // The chooser listed nsOfferedTypes(), so its index is into that list.
    const std::vector<ShareType> offered = nsOfferedTypes();
    if (typeIdx < 0 || typeIdx >= (int)offered.size()) return;
    ShareConfig c;
    if (!nanoshare::loadShare(mNsEditSlot, &c)) return;
    ShareType want = offered[typeIdx];
    if (want == c.type) return;
    const ShareConfig before = c;
    c.type = want;
    // A port that was the old protocol's default is meaningless under the new one, and the fields
    // themselves change shape (NFS drops the credentials), so reset the port to "default" rather
    // than leaving 445 on an FTP share.
    c.port = 0;
    // The other fields were typed for the old protocol, so it does not reconnect by itself as other
    // edits do: it is switched off, and the user turns it back on when the details are right. What the
    // new type does not use (NFS a password) stays stored, so a wrong pick can be taken back.
    if (!nanoshare::saveShareSwitchedOff(before, c)) {
        feInfoDialog(trDyn("Cannot Save"), trDyn("The share settings could not be saved."));
        mPs3DlgKeepOpen = true;   // the chooser that called this is closing: the message stays up
    }
    nsRefreshStackLevels();
}

void NanoMenu::nsOpenRemoveConfirm() {
    ShareConfig c;
    if (!nanoshare::loadShare(mNsEditSlot, &c)) return;
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 1; mPs3DlgThemeKey = kNsRemoveDlg;
    { char b[256]; snprintf(b, sizeof(b), trDyn("Remove %s"), c.name.c_str()); mPs3DlgTitle = b; }
    mPs3DlgBody = "This disconnects the share and forgets its sign-in details. Nothing on the "
                  "server is deleted.";
    mPs3DlgOptions.push_back("Cancel");  mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Remove");  mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 0; mPs3DlgOrigSel = 0;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(22);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgBlurValid = false;
}

void NanoMenu::nsRemoveShare() {
    if (mNsEditSlot < 1) return;
    ALOGI("shares: removing slot %d", mNsEditSlot);
    if (!nanoshare::deleteShare(mNsEditSlot)) {
        // Still there, so the editor stays, with what is left of it (it may be switched off by now).
        feInfoDialog(trDyn("Cannot Save"), trDyn("The share settings could not be saved."));
        mPs3DlgKeepOpen = true;   // the confirm dialog that called this is closing: the message stays up
        nsRefreshStackLevels();
        return;
    }
    mNsEditSlot = 0; mNsEditIsNew = false;
    // Leave the editor, then refresh the list underneath it.
    if (!mPs3Stack.empty() && mPs3Stack.back().screenKind == NS_EDITOR) mPs3Stack.pop_back();
    nsRefreshStackLevels();
}

// An edit of a connected share reconnects it, which ends what is being read and written there: a copy
// would go on on another server or fail half way, and a game would lose its files (Android) or find
// another server's (Linux). A rename or another type takes the share down for good: the save a game
// writes beside its file would have nowhere to go. So while one of them uses the share the edit is
// refused, with the reason. Nano's own copies and the game it started are what it knows of. True when it
// was refused.
bool NanoMenu::nsRefusedInUse(const std::string& name) {
    if (!nanoshare::isShareMounted(name)) return false;
    const std::string root = nanoshare::shareMountPoint(name);
    const std::vector<std::string> names{name};
    auto onIt = [&](const std::string& p) { return !p.empty() && sdUnder(sdLexical(p, names), root); };
    if (mFeOp && !mFeOp->done.load(std::memory_order_acquire) && (onIt(mFeOp->src) || onIt(mFeOp->dst))) {
        feInfoDialog("Network Shares", trDyn("Files on this share are still being copied or moved. Try again when that is done."));
        return true;
    }
    if (feRemoteDeletes(onIt)) {   // they would go on on the other server
        feInfoDialog("Network Shares", trDyn("A file operation is running. Try again when it finishes."));
        return true;
    }
    // A game over which this menu is up, or one kept running behind the home.
    char left[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.left_pkg", left, "");
    if ((left[0] != '\0' || property_get_bool("sys.gammaos.nano.app_launched", false)) &&
        onIt(overlayLaunchedRomPath())) {
        feInfoDialog("Network Shares", trDyn("Close the game first."));
        return true;
    }
    return false;
}

void NanoMenu::nsEditField(int field) {
    ShareConfig cur;
    if (!nanoshare::loadShare(mNsEditSlot, &cur)) return;
    // Asked before the keyboard opens, so nothing is typed for nothing, and again when it is saved.
    const bool takesDown = field == NSF_NAME || field == NSF_TYPE ||
                           field == NSF_HOST || field == NSF_PORT || field == NSF_PATH ||
                           field == NSF_USER || field == NSF_PASS || field == NSF_DOMAIN ||
                           field == NSF_TLS || field == NSF_SELFSIGNED || field == NSF_READONLY;
    if (takesDown && cur.enabled && nsRefusedInUse(cur.name)) return;

    switch (field) {
        case NSF_ENABLED:  nsToggleEnabled(); return;
        case NSF_STATUS:   return;   // inert
        case NSF_DELETE:   nsOpenRemoveConfirm(); return;
        case NSF_TLS:
        case NSF_SELFSIGNED:
        case NSF_READONLY: {
            ShareConfig c = cur;
            if (field == NSF_TLS)             c.useTls = !c.useTls;
            else if (field == NSF_SELFSIGNED) c.allowSelfSigned = !c.allowSelfSigned;
            else                              c.readOnly = !c.readOnly;
            if (!nanoshare::saveShareEdit(cur, c))
                feInfoDialog(trDyn("Cannot Save"), trDyn("The share settings could not be saved."));
            nsRefreshStackLevels();
            return;
        }
        case NSF_TYPE: {
            mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
            mPs3DlgSlider = false; mPs3DlgKind = 1; mPs3DlgThemeKey = kNsTypeDlg;
            mPs3DlgTitle = "Share Type"; mPs3DlgBody.clear();
            mPs3DlgSel = 0;
            // Only the types this platform mounts (all four on Android).
            const std::vector<ShareType> offered = nsOfferedTypes();
            for (int i = 0; i < (int)offered.size(); i++) {
                mPs3DlgOptions.push_back(nanoshare::shareTypeName(offered[i]));
                mPs3DlgSwatch.push_back(-1);
                if (offered[i] == cur.type) mPs3DlgSel = i;
            }
            mPs3DlgOrigSel = mPs3DlgSel;
            mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(22);
            mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
            mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgBlurValid = false;
            return;
        }
        default: break;
    }

    // Text fields, via the OSK prefilled with what is there now.
    std::string prefill, prompt;
    bool masked = false;
    switch (field) {
        case NSF_NAME:
            prefill = cur.name;
            prompt = "Name (also the folder name under Shares)";
            break;
        case NSF_HOST:
            prefill = cur.host;
            prompt = "Server address (name or IP, e.g. 192.168.1.10)";
            break;
        case NSF_PORT: {
            char b[24]; if (cur.port > 0) snprintf(b, sizeof(b), "%d", cur.port); else b[0] = '\0';
            prefill = b;
            char p[192];
            snprintf(p, sizeof(p), trDyn("Port (blank = default, %d)"), nsDefaultPort(cur));
            prompt = p;
            break;
        }
        case NSF_PATH:
            prefill = cur.path;
            prompt = (cur.type == ShareType::kSmb)
                         ? "Share name on the server (e.g. media)"
                         : (cur.type == ShareType::kNfs
                                ? "Exported path on the server (e.g. /volume1/media)"
                                : "Remote folder (blank = the server's root)");
            break;
        case NSF_USER:
            prefill = cur.user;
            prompt = "Username (blank = connect as guest)";
            break;
        case NSF_PASS:
            // Deliberately not prefilled: showing the stored password back, even masked, means one
            // stray keypress can commit a truncated version of it. Blank clears it.
            prompt = "Password (blank = no password)";
            masked = true;
            break;
        case NSF_DOMAIN:
            prefill = cur.domain;
            prompt = "Workgroup or domain (usually blank)";
            break;
        default:
            return;
    }

    const int slot = mNsEditSlot;
    openOskForPassword(prompt, [this, slot, field](const std::string& val) {
        auto cannotSave = [this](const char* why) { feInfoDialog(trDyn("Cannot Save"), trDyn(why)); };
        ShareConfig c;
        if (!nanoshare::loadShare(slot, &c)) return;   // removed meanwhile (Android's own Settings)
        const ShareConfig before = c;
        switch (field) {
            case NSF_NAME: {
                std::string v = nanoshare::trimmed(val);
                // The name is a directory under /mnt/shares, so it cannot contain a separator.
                // Fix it quietly rather than rejecting the whole edit.
                for (char& ch : v) if (ch == '/') ch = '_';
                if (v.empty() || v == "." || v == "..") return;   // keep the old name
                if (v == c.name) return;
                if (v.size() > nanoshare::kMaxPropValue) { cannotSave("The name is too long."); return; }
                if (nanoshare::otherShareNamed(v, slot, false) != 0) {
                    cannotSave("Another share already has this name.");
                    return;
                }
                c.name = v;
                break;
            }
            case NSF_HOST:   c.host = nanoshare::trimmed(val); break;
            case NSF_PATH:   c.path = nanoshare::trimmed(val); break;
            case NSF_USER:   c.user = nanoshare::trimmed(val); break;
            case NSF_PASS:   c.password = val; break;
            case NSF_DOMAIN: c.domain = nanoshare::trimmed(val); break;
            case NSF_PORT:
                if (!nanoshare::parsePort(val, &c.port)) { cannotSave("Port must be 1-65535"); return; }
                break;
            default: return;
        }
        // A property silently drops a value over 91 bytes, so say so instead of losing the edit.
        const std::string tooLong = nanoshare::shareTooLong(c);
        if (!tooLong.empty()) { cannotSave(tooLong.c_str()); return; }
        if (before.enabled && !nanoshare::sameSettings(before, c) && nsRefusedInUse(before.name)) return;
        // A switched-on share reconnects with the new settings at once. Its folder is its name, so a rename
        // takes it down instead; the user turns it back on and it comes up under the new folder.
        if (!(field == NSF_NAME ? nanoshare::saveShareSwitchedOff(before, c) : nanoshare::saveShareEdit(before, c)))
            cannotSave("The share settings could not be saved.");
        nsRefreshStackLevels();
    });
    mOskPasswordMode = masked; mOskPlaintext = !masked;
    mOskQuery = prefill; mOsk.caret = (int)mOskQuery.size();
}

} // namespace android
