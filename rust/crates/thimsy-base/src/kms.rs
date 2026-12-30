// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A DRM card's display objects and DRM leases (DUAL-1; DECISIONS.md CU-DUAL), on the kernel's own ioctls: no
//! libdrm. libthimsy/include/thimsy/kms.h, the same for the programs in C++, says what each function is for.
//!
//! Every call goes through an [`Ioctl`], so the tests drive them with a fake card.

#[allow(unsafe_code)]
pub mod drm;

use std::ffi::CStr;
use std::os::fd::OwnedFd;

pub use drm::{Device, Ioctl, Kernel, ModeInfo};

use crate::sys;

/// What failed: "GETPLANE 33: Invalid argument".
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error {
    pub text: String,
    pub errno: i32,
}

pub type Result<T> = std::result::Result<T, Error>;

fn failed(what: impl std::fmt::Display) -> impl FnOnce(i32) -> Error {
    move |errno| Error {
        text: format!("{what}: {}", sys::strerror(errno)),
        errno,
    }
}

/// How often a list is asked for again that grew between asking for its length and reading it (a connector
/// hot-added).
const TRIES: usize = 4;

/// How a lease reaches the program that draws on it: inherited as this descriptor, with [`LEASE_FD_ENV`] set to its
/// number (libthimsy/include/thimsy/kms.h).
pub const LEASE_FD: i32 = 9;
pub const LEASE_FD_ENV: &str = "THIMSY_DRM_LEASE_FD";

/// The kernel's name of a connector type (drm_connector.c's drm_connector_enum_list): "HDMI-A", "DSI", "DP"
/// ...; "Unknown" for a type it does not list.
pub fn connector_type_name(kind: u32) -> &'static CStr {
    // By DRM_MODE_CONNECTOR_* value.
    const NAMES: [&CStr; 21] = [
        c"Unknown",
        c"VGA",
        c"DVI-I",
        c"DVI-D",
        c"DVI-A",
        c"Composite",
        c"SVIDEO",
        c"LVDS",
        c"Component",
        c"DIN",
        c"DP",
        c"HDMI-A",
        c"HDMI-B",
        c"TV",
        c"eDP",
        c"Virtual",
        c"DSI",
        c"DPI",
        c"Writeback",
        c"SPI",
        c"USB",
    ];
    NAMES.get(kind as usize).unwrap_or(&NAMES[0])
}

/// A connector's name as sysfs and the session name it, such as "HDMI-A-1".
pub fn connector_name(kind: u32, number: u32) -> String {
    format!("{}-{number}", connector_type_name(kind).to_string_lossy())
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum PlaneType {
    #[default]
    Overlay = 0,
    Primary = 1,
    Cursor = 2,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Connector {
    pub id: u32,
    /// "HDMI-A-1"
    pub name: String,
    /// DRM_MODE_CONNECTED, as the kernel last saw it (no probe)
    pub connected: bool,
    /// The CRTCs its encoders can drive, by id
    pub crtcs: Vec<u32>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Plane {
    pub id: u32,
    pub kind: PlaneType,
    /// The CRTCs it can be on, by id
    pub crtcs: Vec<u32>,
}

/// What a card has, in the kernel's order.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Card {
    pub crtcs: Vec<u32>,
    pub connectors: Vec<Connector>,
    pub planes: Vec<Plane>,
}

impl Card {
    pub fn connector(&self, name: &str) -> Option<&Connector> {
        self.connectors.iter().find(|c| c.name == name)
    }
}

/// A possible_crtcs mask (bit i: the i-th CRTC of the resources) as ids.
fn crtcs_of_mask(mask: u32, crtcs: &[u32]) -> Vec<u32> {
    let there = crtcs.iter().take(32).enumerate();
    there
        .filter(|(i, _)| mask & 1 << i != 0)
        .map(|(_, &id)| id)
        .collect()
}

/// The CRTCs' and the connectors' ids.
pub fn read_resources(card: Device) -> Result<(Vec<u32>, Vec<u32>)> {
    for _ in 0..TRIES {
        let sizes = card
            .resources(&mut [], &mut [], &mut [])
            .map_err(failed("GETRESOURCES"))?;
        let mut crtcs = vec![0; sizes.count_crtcs as usize];
        let mut connectors = vec![0; sizes.count_connectors as usize];
        let mut encoders = vec![0; sizes.count_encoders as usize];
        let got = card
            .resources(&mut crtcs, &mut connectors, &mut encoders)
            .map_err(failed("GETRESOURCES"))?;
        if got.count_crtcs <= sizes.count_crtcs
            && got.count_connectors <= sizes.count_connectors
            && got.count_encoders <= sizes.count_encoders
        {
            crtcs.truncate(got.count_crtcs as usize);
            connectors.truncate(got.count_connectors as usize);
            return Ok((crtcs, connectors));
        }
    }
    Err(failed("GETRESOURCES kept changing")(sys::EAGAIN))
}

fn read_connector(card: Device, id: u32, crtcs: &[u32]) -> Result<Connector> {
    let what = || format!("GETCONNECTOR {id}");
    for _ in 0..TRIES {
        // One mode asked for in both calls: the kernel probes a connector only when none is.
        let mut mode = [ModeInfo::default()];
        let asked = card
            .connector(id, &mut mode, &mut [])
            .map_err(failed(what()))?
            .count_encoders;
        let mut encoders = vec![0; asked as usize];
        let got = card
            .connector(id, &mut mode, &mut encoders)
            .map_err(failed(what()))?;
        if got.count_encoders > asked {
            continue;
        }
        let mut mask = 0;
        for &encoder in &encoders[..got.count_encoders as usize] {
            let about = card.encoder(encoder);
            mask |= about
                .map_err(failed(format!("GETENCODER {encoder}")))?
                .possible_crtcs;
        }
        return Ok(Connector {
            id,
            name: connector_name(got.connector_type, got.connector_type_id),
            connected: got.connection == 1, // DRM_MODE_CONNECTED
            crtcs: crtcs_of_mask(mask, crtcs),
        });
    }
    Err(failed(format!("{} kept changing", what()))(sys::EAGAIN))
}

/// The plane's properties, in the kernel's order, until `see` (name, id, value) returns false.
fn each_plane_property(
    card: Device,
    plane: u32,
    mut see: impl FnMut(&[u8], u32, u64) -> bool,
) -> Result<()> {
    let what = || format!("OBJ_GETPROPERTIES {plane}");
    for _ in 0..TRIES {
        let asked = card
            .plane_properties(plane, &mut [], &mut [])
            .map_err(failed(what()))?;
        let mut ids = vec![0; asked as usize];
        let mut values = vec![0; asked as usize];
        let got = card
            .plane_properties(plane, &mut ids, &mut values)
            .map_err(failed(what()))?;
        if got > asked {
            continue;
        }
        for (&id, &value) in ids.iter().zip(&values).take(got as usize) {
            let name = card.property_name(id);
            if !see(
                &name.map_err(failed(format!("GETPROPERTY {id}")))?,
                id,
                value,
            ) {
                break;
            }
        }
        return Ok(());
    }
    Err(failed(format!("{} kept changing", what()))(sys::EAGAIN))
}

/// The plane's "type" property, by name. A driver without it: an overlay, as the kernel's default.
fn read_plane_type(card: Device, plane: u32) -> Result<PlaneType> {
    let mut kind = PlaneType::Overlay;
    each_plane_property(card, plane, |name, _, value| {
        if name != b"type" {
            return true;
        }
        // The kernel's enum drm_plane_type, which its headers for programs do not name.
        kind = match value {
            1 => PlaneType::Primary,
            2 => PlaneType::Cursor,
            _ => PlaneType::Overlay,
        };
        false
    })?;
    Ok(kind)
}

fn plane_ids(card: Device) -> Result<Vec<u32>> {
    for _ in 0..TRIES {
        let asked = card.planes(&mut []).map_err(failed("GETPLANERESOURCES"))?;
        let mut ids = vec![0; asked as usize];
        let got = card.planes(&mut ids).map_err(failed("GETPLANERESOURCES"))?;
        if got <= asked {
            ids.truncate(got as usize);
            return Ok(ids);
        }
    }
    Err(failed("GETPLANERESOURCES kept changing")(sys::EAGAIN))
}

/// Reads the card: asks for universal planes (so primary and cursor planes are listed), then the resources,
/// each connector without probing it (no EDID read), its encoders' CRTCs, and each plane with its type.
pub fn read_card(card: Device) -> Result<Card> {
    card.set_client_cap(drm::CAP_UNIVERSAL_PLANES)
        .map_err(failed("SET_CLIENT_CAP universal planes"))?;
    let (crtcs, connector_ids) = read_resources(card)?;
    let connectors = connector_ids
        .iter()
        .map(|&id| read_connector(card, id, &crtcs))
        .collect::<Result<_>>()?;
    let planes = plane_ids(card)?
        .iter()
        .map(|&id| {
            let about = card.plane(id).map_err(failed(format!("GETPLANE {id}")))?;
            Ok(Plane {
                id,
                crtcs: crtcs_of_mask(about.possible_crtcs, &crtcs),
                kind: read_plane_type(card, id)?,
            })
        })
        .collect::<Result<_>>()?;
    Ok(Card {
        crtcs,
        connectors,
        planes,
    })
}

/// One lease's objects: an output, the CRTC that drives it and the planes it gets.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct LeaseSet {
    pub connector: String,
    pub connector_id: u32,
    pub crtc_id: u32,
    /// Its primary plane first
    pub planes: Vec<u32>,
}

impl LeaseSet {
    /// Every object id, for [`create_lease`]: the connector, the CRTC, the planes.
    pub fn objects(&self) -> Vec<u32> {
        [&[self.connector_id, self.crtc_id], &self.planes[..]].concat()
    }
}

/// The first primary plane that can be on crtc and is not taken: one that can be on that CRTC alone first, so a
/// primary another CRTC could also use is left for it.
fn primary_for(card: &Card, crtc: u32, taken: &[(u32, u32)]) -> Option<u32> {
    let fits = |p: &&Plane| {
        p.kind == PlaneType::Primary
            && p.crtcs.contains(&crtc)
            && !taken.iter().any(|&(_, id)| id == p.id)
    };
    let mut free = card.planes.iter().filter(fits);
    let any = free.clone().next();
    free.find(|p| p.crtcs.len() == 1).or(any).map(|p| p.id)
}

/// Gives the first connector a CRTC and a primary plane, then the next ones: depth first, in the card's order,
/// so the first connector keeps its first choice when the rest can still be served.
fn assign(card: &Card, connectors: &[&Connector], taken: &mut Vec<(u32, u32)>) -> bool {
    let Some((first, rest)) = connectors.split_first() else {
        return true;
    };
    for &crtc in &first.crtcs {
        if taken.iter().any(|&(id, _)| id == crtc) || !card.crtcs.contains(&crtc) {
            continue;
        }
        let Some(primary) = primary_for(card, crtc, taken) else {
            continue;
        };
        taken.push((crtc, primary));
        if assign(card, rest, taken) {
            return true;
        }
        taken.pop();
    }
    false
}

/// Splits the card between the named connectors, one lease each, in their order: each gets a CRTC of its own that
/// it can drive and that has a primary plane of its own, tried in the card's order (the first connector's choice
/// first, so the first one, the main screen, keeps the CRTC it would get alone where the others allow it). Then
/// every other plane goes to the first lease whose CRTC it can be on: a plane both can use goes to the first. An
/// error says why: a connector is not on the card, or the CRTCs or primary planes do not go round.
pub fn plan_leases<S: AsRef<str>>(
    card: &Card,
    names: &[S],
) -> std::result::Result<Vec<LeaseSet>, String> {
    let mut connectors: Vec<&Connector> = Vec::new();
    for name in names.iter().map(AsRef::as_ref) {
        let connector = card
            .connector(name)
            .ok_or_else(|| format!("{name} is not on the card"))?;
        if connectors.iter().any(|c| std::ptr::eq(*c, connector)) {
            return Err(format!("{name} is named twice"));
        }
        connectors.push(connector);
    }
    if connectors.is_empty() {
        return Err("no connector named".into());
    }
    let mut taken = Vec::new();
    if !assign(card, &connectors, &mut taken) {
        return Err(
            "the card has no CRTC and primary plane of its own for each of the outputs".into(),
        );
    }
    let mut sets: Vec<LeaseSet> = connectors
        .iter()
        .zip(&taken)
        .map(|(connector, &(crtc_id, primary))| LeaseSet {
            connector: connector.name.clone(),
            connector_id: connector.id,
            crtc_id,
            planes: vec![primary],
        })
        .collect();
    for plane in &card.planes {
        if taken.iter().any(|&(_, primary)| primary == plane.id) {
            continue;
        }
        if let Some(set) = sets.iter_mut().find(|s| plane.crtcs.contains(&s.crtc_id)) {
            set.planes.push(plane.id);
        }
    }
    Ok(sets)
}

/// One mode of a connector, as the kernel lists it.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Mode {
    pub width: u32,
    pub height: u32,
    pub refresh_hz: u32,
    pub preferred: bool,
    /// Interlaced or double scan
    pub interlaced: bool,
    /// The kernel's struct, as listed: what [`set_crtc`] sets
    pub info: ModeInfo,
}

/// The connector's modes, in the kernel's order. Without `probe`: as it last listed them (no EDID read), as
/// [`read_card`]. With it the kernel asks the connector first, as for a monitor about to be lit: at a hotplug it
/// notes only that one is there while a program is the card's master, so the list is still empty, or the last
/// monitor's. The caller is the card's master then, or holds a lease of the connector.
pub fn read_modes(card: Device, connector: u32, probe: bool) -> Result<Vec<Mode>> {
    let what = || format!("GETCONNECTOR {connector}");
    // One mode asked for in the first call, so the kernel does not probe, then the list at its count; asked again
    // if it grew between the calls.
    let mut count = 1;
    if probe {
        let about = card.connector(connector, &mut [], &mut []);
        count = about.map_err(failed(what()))?.count_modes.max(1);
    }
    for _ in 0..TRIES {
        let mut modes = vec![ModeInfo::default(); count as usize];
        let got = card
            .connector(connector, &mut modes, &mut [])
            .map_err(failed(what()))?
            .count_modes;
        if got <= count {
            modes.truncate(got as usize);
            return Ok(modes.into_iter().map(Mode::from).collect());
        }
        count = got;
    }
    Err(failed(format!("{} kept changing", what()))(sys::EAGAIN))
}

impl From<ModeInfo> for Mode {
    fn from(info: ModeInfo) -> Self {
        Mode {
            width: info.hdisplay.into(),
            height: info.vdisplay.into(),
            refresh_hz: info.vrefresh,
            preferred: info.kind & drm::MODE_TYPE_PREFERRED != 0,
            interlaced: info.flags & (drm::MODE_FLAG_INTERLACE | drm::MODE_FLAG_DBLSCAN) != 0,
            info,
        }
    }
}

/// Whether the CRTC shows anything now (a valid mode).
pub fn crtc_lit(card: Device, crtc: u32) -> Result<bool> {
    let state = card.crtc(crtc).map_err(failed(format!("GETCRTC {crtc}")))?;
    Ok(state.mode_valid != 0)
}

/// The first CRTC that the connector can be driven by and that `taken` does not hold, in its order.
pub fn free_crtc(card: &Card, name: &str, taken: &[u32]) -> std::result::Result<u32, String> {
    let connector = card
        .connector(name)
        .ok_or_else(|| format!("{name} is not on the card"))?;
    let free = |crtc: &&u32| !taken.contains(crtc) && card.crtcs.contains(crtc);
    match connector.crtcs.iter().find(free) {
        Some(&crtc) => Ok(crtc),
        None => Err(format!("every CRTC {name} can use is lit")),
    }
}

/// The CRTC shows framebuffer `fb` on the connector, synchronously.
pub fn set_crtc(card: Device, crtc: u32, connector: u32, fb: u32, mode: &ModeInfo) -> Result<()> {
    card.set_crtc(crtc, connector, fb, mode)
        .map_err(failed(format!("SETCRTC {crtc}")))
}

/// The CRTC turned off (no framebuffer, no connector and no mode).
pub fn crtc_off(card: Device, crtc: u32) -> Result<()> {
    card.crtc_off(crtc)
        .map_err(failed(format!("SETCRTC {crtc} off")))
}

/// A flip of the CRTC to `fb` at the next vertical blank, without an event: the caller reads none, so it never
/// takes a reader's events from the descriptor. The errno when it is not queued: EBUSY while the last flip has not
/// landed, so a queued flip also says the one before it is on the screen.
pub fn page_flip(card: Device, crtc: u32, fb: u32) -> std::result::Result<(), i32> {
    card.page_flip(crtc, fb)
        .map_err(|errno| if errno == 0 { sys::EIO } else { errno })
}

pub fn remove_fb(card: Device, fb: u32) -> Result<()> {
    card.remove_fb(fb).map_err(failed(format!("RMFB {fb}")))
}

/// Refused when another file is master, or when the caller may not be.
pub fn set_master(card: Device) -> Result<()> {
    card.set_master().map_err(failed("SET_MASTER"))
}

pub fn drop_master(card: Device) -> Result<()> {
    card.drop_master().map_err(failed("DROP_MASTER"))
}

/// The planes that were changed, and the last failure: one plane's does not hold the others back.
pub type Changed = (Vec<u32>, Result<()>);

fn each_plane(card: Device, mut change: impl FnMut(u32) -> Result<bool>) -> Changed {
    let mut changed = Vec::new();
    let mut result = Ok(());
    match plane_ids(card) {
        Err(e) => result = Err(e),
        Ok(ids) => {
            for id in ids {
                match change(id) {
                    Ok(true) => changed.push(id),
                    Ok(false) => {}
                    Err(e) => result = Err(e),
                }
            }
        }
    }
    (changed, result)
}

/// Every plane whose `rotation` a program left at anything but upright is taken off its CRTC and put upright, one
/// commit each. The kernel keeps a plane's rotation when its program closes the card, is killed or loses its lease,
/// and a plain mode set by whoever comes next (Nano, another game) names no rotation: its picture would be shown
/// turned, or refused where the turned size does not fit (docs/linux/DECISIONS.md CU-TURN-11). Where the driver
/// keeps a lit CRTC's primary plane, that CRTC is turned off first; the next program's mode set lights it. The
/// caller is the card's master and nothing of the program's draws any more. A card whose driver has no atomic calls
/// has no rotation to set: none. An error when a plane stays turned.
pub fn upright_planes(card: Device) -> Changed {
    for capability in [drm::CAP_UNIVERSAL_PLANES, drm::CAP_ATOMIC] {
        if card.set_client_cap(capability).is_err() {
            return (Vec::new(), Ok(()));
        }
    }
    each_plane(card, |id| {
        let (mut fb, mut crtc, mut rotation) = ((0, 0), (0, 0), (0, drm::ROTATE_0));
        each_plane_property(card, id, |name, property, value| {
            match name {
                b"FB_ID" => fb = (property, value),
                b"CRTC_ID" => crtc = (property, value),
                b"rotation" => rotation = (property, value),
                _ => {}
            }
            true
        })?;
        if rotation.0 == 0 || rotation.1 == drm::ROTATE_0 {
            return Ok(false);
        }
        let upright = || card.atomic(id, [fb.0, crtc.0, rotation.0], [0, 0, drm::ROTATE_0]);
        upright()
            .or_else(|errno| {
                if errno != sys::EINVAL || crtc.1 == 0 {
                    return Err(errno);
                }
                card.crtc_off(crtc.1 as u32)?;
                upright()
            })
            .map_err(failed(format!("ATOMIC: plane {id} stays turned")))?;
        Ok(true)
    })
}

/// Every overlay plane that still shows something is turned off. A framebuffer that was given up
/// (DRM_IOCTL_MODE_CLOSEFB) stays on its plane when its program ends, and would lie over the next one's picture
/// (CU-ARCD-19); a primary's goes at the next mode set. The caller is the card's master and nothing draws. An error
/// when one stays on.
pub fn overlay_planes_off(card: Device) -> Changed {
    each_plane(card, |id| {
        let plane = card.plane(id).map_err(failed(format!("GETPLANE {id}")))?;
        if plane.crtc_id == 0
            || plane.fb_id == 0
            || read_plane_type(card, id)? != PlaneType::Overlay
        {
            return Ok(false);
        }
        card.plane_off(id)
            .map_err(failed(format!("SETPLANE {id} off")))?;
        Ok(true)
    })
}

/// A new descriptor (close-on-exec, read-write) holding the objects, and the lessee's id. Refused when the caller is
/// not master, an object is already leased, or the kernel will not take the set.
pub fn create_lease(card: Device, objects: &[u32]) -> Result<(OwnedFd, u32)> {
    card.create_lease(objects).map_err(failed("CREATE_LEASE"))
}

pub fn revoke_lease(card: Device, lessee: u32) -> Result<()> {
    card.revoke_lease(lessee)
        .map_err(failed(format!("REVOKE_LEASE {lessee}")))
}
