// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A fake DRM card for thimsy_base::kms, as libthimsy/testing/fake_kms.h: the listing ioctls (with the kernel's
//! two-call counts), the planes' properties, master, leases and atomic commits. It follows the kernel's documented
//! behaviour (drm_mode_config.c, drm_connector.c, drm_plane.c, drm_lease.c) as far as the session uses it:
//!   - without DRM_CLIENT_CAP_UNIVERSAL_PLANES only overlay planes are listed;
//!   - SET_MASTER is refused while another holder has it, the ioctls that need master are refused without it;
//!   - a lease needs a connector, a CRTC and, with universal planes, a plane, takes no object another lease holds, and
//!     gives a real descriptor (a pipe's end here) that the caller closes;
//!   - a plane listed in `rotation` has that property. An atomic commit needs the client cap and master;
//!     `keeps_primary` is a driver that refuses to take a lit CRTC's primary off.

use std::cell::RefCell;
use std::collections::BTreeMap;
use std::ffi::{c_int, c_ulong, c_void};
use std::io::PipeReader;
use std::os::fd::{AsRawFd, IntoRawFd, OwnedFd, RawFd};

use thimsy_base::kms::Ioctl;
use thimsy_base::kms::drm::*;
use thimsy_base::sys::{EACCES, EBUSY, EINVAL, ENOENT, POLLHUP, PollFd, poll_fds};

use crate::io::sys::{ENOTTY, EOPNOTSUPP};

/// DRM_MODE_CONNECTOR_*
pub const HDMI_A: u32 = 11;
pub const DSI: u32 = 16;

/// The properties' ids
const TYPE: u32 = 900;
const DUMMY: u32 = 901;
const FB: u32 = 902;
const CRTC: u32 = 903;
const ROTATION: u32 = 904;

pub struct Connector {
    pub id: u32,
    pub kind: u32,
    pub number: u32,
    pub connected: bool,
    pub encoders: Vec<u32>,
}

#[derive(Clone, Copy)]
struct Plane {
    id: u32,
    /// 0 overlay, 1 primary, 2 cursor
    kind: u64,
    possible_crtcs: u32,
}

pub struct State {
    pub crtcs: Vec<u32>,
    pub connectors: Vec<Connector>,
    /// An id, and the CRTCs it can drive: bit i for the i-th
    pub encoders: Vec<(u32, u32)>,
    planes: Vec<Plane>,
    /// Another file (Nano) is master: SET_MASTER fails with EBUSY.
    pub held_elsewhere: bool,
    /// A kernel without leases: CREATE_LEASE fails with EINVAL.
    pub refuse_leases: bool,
    /// A driver without atomic calls: the client cap is refused.
    pub refuse_atomic: bool,
    pub keeps_primary: bool,
    pub master: bool,
    universal: bool,
    atomic: bool,
    /// A lessee's objects
    pub leases: BTreeMap<u32, Vec<u32>>,
    next_lessee: u32,
    /// The other ends of the leases' descriptors
    ends: Vec<PipeReader>,
    /// "set_master", "lease 31,41,51", "revoke 1" ...
    pub calls: Vec<String>,
    /// "atomic 57 fb 0 crtc 0 rotation 1", "off 85" ...
    pub kms_calls: Vec<String>,
    /// A plane's `rotation` property
    pub rotation: BTreeMap<u32, u64>,
    /// The CRTC a plane is on
    pub plane_crtc: BTreeMap<u32, u32>,
    /// The framebuffer a CRTC shows; none for one that is off
    pub crtc_fb: BTreeMap<u32, u32>,
}

pub struct FakeKms(pub RefCell<State>);

impl Default for FakeKms {
    /// An RK3566 handheld's card, as the VOP2 driver lists it on these boards: a DSI panel on video port 1 and HDMI on
    /// port 0, each port a CRTC, a primary ("Esmart") and an overlay ("Cluster") plane that can go on either port, and
    /// a cursor plane on port 0.
    fn default() -> Self {
        let connector = |id, kind, encoder| Connector {
            id,
            kind,
            number: 1,
            connected: true,
            encoders: vec![encoder],
        };
        let plane = |id, kind, possible_crtcs| Plane {
            id,
            kind,
            possible_crtcs,
        };
        Self(RefCell::new(State {
            crtcs: vec![68, 85],
            connectors: vec![connector(170, DSI, 169), connector(172, HDMI_A, 171)],
            encoders: vec![(169, 3), (171, 3)],
            planes: vec![
                plane(50, 1, 1),
                plane(57, 1, 2),
                plane(64, 0, 3),
                plane(80, 2, 1),
            ],
            held_elsewhere: false,
            refuse_leases: false,
            refuse_atomic: false,
            keeps_primary: false,
            master: false,
            universal: false,
            atomic: false,
            leases: BTreeMap::new(),
            next_lessee: 1,
            ends: Vec::new(),
            calls: Vec::new(),
            kms_calls: Vec::new(),
            rotation: BTreeMap::new(),
            plane_crtc: BTreeMap::new(),
            crtc_fb: BTreeMap::new(),
        }))
    }
}

type Answer = Result<()>;

/// The list where the caller has room for it, and its length.
unsafe fn copy_out<T: Copy>(to: u64, count: &mut u32, from: &[T]) {
    if *count as usize >= from.len() && to != 0 {
        // SAFETY: the caller named room for `count` of them there.
        unsafe { std::ptr::copy_nonoverlapping(from.as_ptr(), to as *mut T, from.len()) };
    }
    *count = from.len() as u32;
}

/// `count` of a request's own list.
unsafe fn read_in<T: Copy>(from: u64, count: u32) -> Vec<T> {
    let from = from as *const T;
    // SAFETY: the caller named so many there.
    (0..count as usize)
        .map(|i| unsafe { from.add(i).read() })
        .collect()
}

impl State {
    /// Whether every lease's descriptor given so far has been closed. (A child that another test starts may hold a copy
    /// until its exec, so this waits a moment.)
    pub fn descriptors_closed(&self) -> bool {
        self.ends.iter().all(|end| {
            let mut fds = [PollFd {
                fd: end.as_raw_fd(),
                events: 0,
                revents: 0,
            }];
            poll_fds(&mut fds, 1000).is_ok() && fds[0].revents & POLLHUP != 0
        })
    }

    fn plane(&self, id: u32) -> Result<Plane> {
        let plane = self.planes.iter().find(|plane| plane.id == id);
        plane.copied().ok_or(ENOENT)
    }

    fn connector(&self, id: u32) -> Option<&Connector> {
        self.connectors.iter().find(|connector| connector.id == id)
    }

    fn set_client_cap(&mut self, [capability, value]: [u64; 2]) -> Answer {
        match capability {
            CAP_UNIVERSAL_PLANES => self.universal = value != 0,
            CAP_ATOMIC if self.refuse_atomic => return Err(EOPNOTSUPP),
            CAP_ATOMIC => self.atomic = value != 0,
            _ => {}
        }
        Ok(())
    }

    fn set_master(&mut self) -> Answer {
        self.calls.push("set_master".into());
        if self.held_elsewhere {
            return Err(EBUSY);
        }
        self.master = true;
        Ok(())
    }

    fn drop_master(&mut self) -> Answer {
        self.calls.push("drop_master".into());
        if std::mem::take(&mut self.master) {
            Ok(())
        } else {
            Err(EINVAL)
        }
    }

    unsafe fn resources(&self, r: &mut CardResources) -> Answer {
        let connectors: Vec<u32> = self.connectors.iter().map(|c| c.id).collect();
        let encoders: Vec<u32> = self.encoders.iter().map(|e| e.0).collect();
        // SAFETY: the request's own lists and counts.
        unsafe {
            copy_out(r.crtc_id_ptr, &mut r.count_crtcs, &self.crtcs);
            copy_out(r.connector_id_ptr, &mut r.count_connectors, &connectors);
            copy_out(r.encoder_id_ptr, &mut r.count_encoders, &encoders);
        }
        r.count_fbs = 0;
        Ok(())
    }

    unsafe fn get_connector(&self, c: &mut GetConnector) -> Answer {
        let connector = self.connector(c.connector_id).ok_or(ENOENT)?;
        c.connector_type = connector.kind;
        c.connector_type_id = connector.number;
        c.connection = if connector.connected { 1 } else { 2 };
        // SAFETY: the request's own list and count.
        unsafe { copy_out(c.encoders_ptr, &mut c.count_encoders, &connector.encoders) };
        c.count_modes = 0;
        c.count_props = 0;
        Ok(())
    }

    fn get_encoder(&self, e: &mut GetEncoder) -> Answer {
        let mut encoders = self.encoders.iter();
        let encoder = encoders.find(|(id, _)| *id == e.encoder_id);
        e.possible_crtcs = encoder.ok_or(ENOENT)?.1;
        Ok(())
    }

    unsafe fn plane_resources(&self, r: &mut PlaneResources) -> Answer {
        let planes = self.planes.iter();
        let listed = planes.filter(|plane| self.universal || plane.kind == 0);
        let ids: Vec<u32> = listed.map(|plane| plane.id).collect();
        // SAFETY: the request's own list and count.
        unsafe { copy_out(r.plane_id_ptr, &mut r.count_planes, &ids) };
        Ok(())
    }

    fn get_plane(&self, p: &mut GetPlane) -> Answer {
        p.possible_crtcs = self.plane(p.plane_id)?.possible_crtcs;
        p.count_format_types = 0;
        let on = self.plane_crtc.get(&p.plane_id);
        p.crtc_id = on.copied().unwrap_or(0);
        p.fb_id = on.map_or(0, |_| 1);
        Ok(())
    }

    unsafe fn plane_properties(&self, p: &mut ObjectProperties) -> Answer {
        let plane = self.plane(p.obj_id)?;
        // Not "type" alone, so the lookup has to find it by name: a dummy, then "type".
        let mut properties = vec![(DUMMY, 7), (TYPE, plane.kind)];
        if self.atomic {
            // Atomic clients alone are shown these two.
            let on = self.plane_crtc.get(&plane.id).copied();
            properties.push((FB, on.map_or(0, |_| 1)));
            properties.push((CRTC, on.unwrap_or(0).into()));
        }
        if let Some(rotation) = self.rotation.get(&plane.id) {
            properties.push((ROTATION, *rotation));
        }
        let (ids, values): (Vec<u32>, Vec<u64>) = properties.into_iter().unzip();
        let mut count = p.count_props;
        // SAFETY: the request's own lists, both with this count.
        unsafe {
            copy_out(p.props_ptr, &mut count, &ids);
            copy_out(p.prop_values_ptr, &mut p.count_props, &values);
        }
        Ok(())
    }

    fn get_property(p: &mut GetProperty) -> Answer {
        let name: &[u8] = match p.prop_id {
            TYPE => b"type",
            DUMMY => b"zpos",
            FB => b"FB_ID",
            CRTC => b"CRTC_ID",
            ROTATION => b"rotation",
            _ => return Err(ENOENT),
        };
        p.name = [0; 32];
        p.name[..name.len()].copy_from_slice(name);
        Ok(())
    }

    unsafe fn commit(&mut self, a: &Atomic) -> Answer {
        if !self.atomic {
            return Err(EINVAL);
        }
        if !self.master {
            return Err(EACCES);
        }
        // One plane at a time is all that is sent.
        assert_eq!(a.count_objs, 1);
        // SAFETY: one object, its properties' count, and so many ids and values.
        let (id, ids, values) = unsafe {
            let id = read_in::<u32>(a.objs_ptr, 1)[0];
            let count = read_in::<u32>(a.count_props_ptr, 1)[0];
            let ids = read_in::<u32>(a.props_ptr, count);
            (id, ids, read_in::<u64>(a.prop_values_ptr, count))
        };
        let plane = self.plane(id)?;
        let mut text = format!("atomic {id}");
        let mut off = false;
        let mut turn = None;
        for (property, value) in ids.into_iter().zip(values) {
            match property {
                FB => {
                    off = value == 0;
                    text += &format!(" fb {value}");
                }
                CRTC => text += &format!(" crtc {value}"),
                ROTATION if self.rotation.contains_key(&id) => {
                    turn = Some(value);
                    text += &format!(" rotation {value}");
                }
                _ => return Err(ENOENT),
            }
        }
        let on = self.plane_crtc.contains_key(&id);
        if off && self.keeps_primary && plane.kind == 1 && on {
            self.kms_calls.push(format!("refused {text}"));
            return Err(EINVAL);
        }
        if off {
            self.plane_crtc.remove(&id);
        }
        if let Some(turn) = turn {
            self.rotation.insert(id, turn);
        }
        self.kms_calls.push(text);
        Ok(())
    }

    fn get_crtc(&self, c: &mut GetCrtc) -> Answer {
        if !self.crtcs.contains(&c.crtc.crtc_id) {
            return Err(ENOENT);
        }
        let fb = self.crtc_fb.get(&c.crtc.crtc_id).copied();
        c.crtc.fb_id = fb.unwrap_or(0);
        c.crtc.mode_valid = fb.is_some().into();
        Ok(())
    }

    /// Off is all that the session sends.
    fn set_plane(&mut self, p: &SetPlane) -> Answer {
        if !self.master {
            return Err(EACCES);
        }
        self.plane(p.plane_id)?;
        if p.fb_id != 0 {
            return Err(EINVAL);
        }
        self.plane_crtc.remove(&p.plane_id);
        self.kms_calls.push(format!("plane {} off", p.plane_id));
        Ok(())
    }

    /// The same here.
    fn set_crtc(&mut self, c: &SetCrtc) -> Answer {
        let id = c.crtc.crtc_id;
        if !self.crtcs.contains(&id) {
            return Err(ENOENT);
        }
        assert_eq!(c.crtc.fb_id, 0);
        self.plane_crtc.retain(|_, crtc| *crtc != id);
        self.crtc_fb.remove(&id);
        self.kms_calls.push(format!("off {id}"));
        Ok(())
    }

    unsafe fn create_lease(&mut self, lease: &mut CreateLease) -> Answer {
        if self.refuse_leases {
            return Err(EINVAL);
        }
        if !self.master {
            return Err(EACCES);
        }
        // SAFETY: the request's own list and count.
        let objects = unsafe { read_in::<u32>(lease.object_ids, lease.object_count) };
        let (mut connector, mut crtc, mut plane) = (false, false, false);
        for id in &objects {
            if self.leases.values().any(|leased| leased.contains(id)) {
                return Err(EBUSY);
            }
            if self.connector(*id).is_some() {
                connector = true;
            } else if self.crtcs.contains(id) {
                crtc = true;
            } else {
                self.plane(*id)?;
                plane = true;
            }
        }
        if !(connector && crtc && (plane || !self.universal)) {
            return Err(EINVAL);
        }
        let (end, given) = std::io::pipe().expect("a pipe");
        self.ends.push(end);
        lease.fd = OwnedFd::from(given).into_raw_fd() as u32;
        lease.lessee_id = self.next_lessee;
        self.next_lessee += 1;
        let ids: Vec<String> = objects.iter().map(u32::to_string).collect();
        self.calls.push(format!("lease {}", ids.join(",")));
        self.leases.insert(lease.lessee_id, objects);
        Ok(())
    }

    fn revoke_lease(&mut self, lessee: u32) -> Answer {
        if !self.master {
            return Err(EACCES);
        }
        self.leases.remove(&lessee).ok_or(ENOENT)?;
        self.calls.push(format!("revoke {lessee}"));
        Ok(())
    }
}

unsafe extern "C" {
    fn __errno_location() -> *mut c_int;
}

impl Ioctl for FakeKms {
    unsafe fn ioctl(&self, _fd: RawFd, request: c_ulong, arg: *mut c_void) -> c_int {
        let state = &mut *self.0.borrow_mut();
        // SAFETY: `arg` is the struct of the request whose number (its low byte) this is; the trait says so.
        let answer = unsafe {
            match request as u8 {
                0x0d => state.set_client_cap(arg.cast::<[u64; 2]>().read()),
                0x1e => state.set_master(),
                0x1f => state.drop_master(),
                0xa0 => state.resources(&mut *arg.cast()),
                0xa1 => state.get_crtc(&mut *arg.cast()),
                0xa2 => state.set_crtc(&*arg.cast()),
                0xa6 => state.get_encoder(&mut *arg.cast()),
                0xa7 => state.get_connector(&mut *arg.cast()),
                0xaa => State::get_property(&mut *arg.cast()),
                0xb5 => state.plane_resources(&mut *arg.cast()),
                0xb6 => state.get_plane(&mut *arg.cast()),
                0xb7 => state.set_plane(&*arg.cast()),
                0xb9 => state.plane_properties(&mut *arg.cast()),
                0xbc => state.commit(&*arg.cast()),
                0xc6 => state.create_lease(&mut *arg.cast()),
                0xc9 => state.revoke_lease(arg.cast::<u32>().read()),
                _ => Err(ENOTTY),
            }
        };
        match answer {
            Ok(()) => 0,
            Err(errno) => {
                // SAFETY: this thread's own errno.
                unsafe { *__errno_location() = errno };
                -1
            }
        }
    }
}
