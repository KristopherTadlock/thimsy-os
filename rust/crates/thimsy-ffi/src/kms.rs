// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy/kms.h. What fails gives its text to an error callback and returns its errno, 0 otherwise; where the header
//! gives no errno, false.

use std::ffi::{c_char, c_int, c_ulong, c_void};
use std::os::fd::{IntoRawFd, RawFd};

use thimsy_base::kms::{
    self, Card, Connector, Device, Ioctl, LeaseSet, ModeInfo, Plane, PlaneType,
};
use thimsy_base::sys;

use crate::{Give, Text, give, slice};

/// The card's descriptor and an IoctlFn: ioctl's shape with a context in front. Null `call`: the kernel.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Calls {
    fd: RawFd,
    call: Option<
        unsafe extern "C" fn(
            context: *mut c_void,
            fd: RawFd,
            request: c_ulong,
            arg: *mut c_void,
        ) -> c_int,
    >,
    context: *mut c_void,
    error: Give,
    error_context: *mut c_void,
}

impl Ioctl for Calls {
    unsafe fn ioctl(&self, fd: RawFd, request: c_ulong, arg: *mut c_void) -> c_int {
        match self.call {
            // SAFETY: the crate's rules, and the caller's for the rest.
            Some(call) => unsafe { call(self.context, fd, request, arg) },
            // SAFETY: the caller's.
            None => unsafe { kms::Kernel.ioctl(fd, request, arg) },
        }
    }
}

impl Calls {
    fn device(&self) -> Device<'_> {
        Device {
            fd: self.fd,
            io: self,
        }
    }

    /// 0 with the value to `then`, or the errno. An error without one is EIO, as 0 would say that it worked.
    fn end<T>(&self, result: kms::Result<T>, then: impl FnOnce(T)) -> i32 {
        match result {
            Ok(value) => {
                then(value);
                0
            }
            Err(e) => {
                // SAFETY: the crate's rules.
                unsafe { give(self.error, self.error_context, e.text.as_bytes()) };
                if e.errno == 0 { sys::EIO } else { e.errno }
            }
        }
    }
}

/// Ids, borrowed.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Ids {
    data: *const u32,
    count: usize,
}

impl Ids {
    fn new(ids: &[u32]) -> Self {
        Self {
            data: ids.as_ptr(),
            count: ids.len(),
        }
    }

    /// # Safety
    ///
    /// As for [`Text::bytes`].
    unsafe fn list<'a>(self) -> &'a [u32] {
        // SAFETY: the caller's.
        unsafe { slice(self.data, self.count) }
    }
}

pub type TakeIds = unsafe extern "C" fn(context: *mut c_void, ids: Ids);

#[repr(C)]
pub struct ConnectorView {
    id: u32,
    connected: bool,
    name: Text,
    crtcs: Ids,
}

#[repr(C)]
pub struct PlaneView {
    id: u32,
    /// kms::PlaneType's values
    kind: u32,
    crtcs: Ids,
}

/// A kms::Card, borrowed.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CardView {
    crtcs: Ids,
    connectors: *const ConnectorView,
    connector_count: usize,
    planes: *const PlaneView,
    plane_count: usize,
}

impl CardView {
    /// # Safety
    ///
    /// The crate's rules.
    unsafe fn card(&self) -> Card {
        // SAFETY: the caller's, for each of them.
        unsafe {
            Card {
                crtcs: self.crtcs.list().to_vec(),
                connectors: slice(self.connectors, self.connector_count)
                    .iter()
                    .map(|c| Connector {
                        id: c.id,
                        connected: c.connected,
                        name: thimsy_base::show(c.name.bytes()).into_owned(),
                        crtcs: c.crtcs.list().to_vec(),
                    })
                    .collect(),
                planes: slice(self.planes, self.plane_count)
                    .iter()
                    .map(|p| Plane {
                        id: p.id,
                        kind: match p.kind {
                            1 => PlaneType::Primary,
                            2 => PlaneType::Cursor,
                            _ => PlaneType::Overlay,
                        },
                        crtcs: p.crtcs.list().to_vec(),
                    })
                    .collect(),
            }
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_ioctl(fd: RawFd, request: c_ulong, arg: *mut c_void) -> c_int {
    // SAFETY: ioctl's own.
    unsafe { sys::ioctl_retry(fd, request, arg) }
}

/// For good, with its NUL.
#[unsafe(no_mangle)]
pub extern "C" fn thimsy_kms_connector_type_name(kind: u32) -> *const c_char {
    kms::connector_type_name(kind).as_ptr()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_read_card(
    calls: *const Calls,
    take: unsafe extern "C" fn(context: *mut c_void, card: *const CardView),
    context: *mut c_void,
) -> i32 {
    // SAFETY: the crate's rules.
    let calls = unsafe { &*calls };
    calls.end(kms::read_card(calls.device()), |card| {
        let connectors: Vec<_> = card
            .connectors
            .iter()
            .map(|c| ConnectorView {
                id: c.id,
                connected: c.connected,
                name: Text::new(c.name.as_bytes()),
                crtcs: Ids::new(&c.crtcs),
            })
            .collect();
        let planes: Vec<_> = card
            .planes
            .iter()
            .map(|p| PlaneView {
                id: p.id,
                kind: p.kind as u32,
                crtcs: Ids::new(&p.crtcs),
            })
            .collect();
        let view = CardView {
            crtcs: Ids::new(&card.crtcs),
            connectors: connectors.as_ptr(),
            connector_count: connectors.len(),
            planes: planes.as_ptr(),
            plane_count: planes.len(),
        };
        // SAFETY: the crate's rules; the view's memory outlives the call.
        unsafe { take(context, &view) };
    })
}

/// A kms::LeaseSet, borrowed.
#[repr(C)]
pub struct LeaseView {
    connector: Text,
    connector_id: u32,
    crtc_id: u32,
    planes: Ids,
}

/// Gives each lease to `take`, or why there is none to `error`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_plan_leases(
    card: *const CardView,
    names: *const Text,
    name_count: usize,
    take: unsafe extern "C" fn(context: *mut c_void, lease: *const LeaseView),
    context: *mut c_void,
    error: Give,
    error_context: *mut c_void,
) -> bool {
    // SAFETY: the crate's rules.
    let (card, names) = unsafe { ((*card).card(), slice(names, name_count)) };
    let names: Vec<_> = names
        .iter()
        // SAFETY: the crate's rules.
        .map(|name| thimsy_base::show(unsafe { name.bytes() }))
        .collect();
    match kms::plan_leases(&card, &names) {
        Ok(sets) => {
            for set in &sets {
                let LeaseSet {
                    connector,
                    connector_id,
                    crtc_id,
                    planes,
                } = set;
                let view = LeaseView {
                    connector: Text::new(connector.as_bytes()),
                    connector_id: *connector_id,
                    crtc_id: *crtc_id,
                    planes: Ids::new(planes),
                };
                // SAFETY: the crate's rules.
                unsafe { take(context, &view) };
            }
            true
        }
        Err(why) => {
            // SAFETY: the crate's rules.
            unsafe { give(error, error_context, why.as_bytes()) };
            false
        }
    }
}

/// 0 with why in `error` when there is none.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_free_crtc(
    card: *const CardView,
    connector: Text,
    taken: Ids,
    error: Give,
    error_context: *mut c_void,
) -> u32 {
    // SAFETY: the crate's rules.
    let (card, connector, taken) = unsafe { ((*card).card(), connector.bytes(), taken.list()) };
    kms::free_crtc(&card, &thimsy_base::show(connector), taken).unwrap_or_else(|why| {
        // SAFETY: the crate's rules.
        unsafe { give(error, error_context, why.as_bytes()) };
        0
    })
}

/// A kms::Mode, borrowed: `info` is the kernel's struct.
#[repr(C)]
pub struct ModeView {
    width: u32,
    height: u32,
    refresh_hz: u32,
    preferred: bool,
    interlaced: bool,
    info: Text,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_read_modes(
    calls: *const Calls,
    connector: u32,
    probe: bool,
    take: unsafe extern "C" fn(context: *mut c_void, mode: *const ModeView),
    context: *mut c_void,
) -> i32 {
    // SAFETY: the crate's rules.
    let calls = unsafe { &*calls };
    calls.end(kms::read_modes(calls.device(), connector, probe), |modes| {
        for mode in modes {
            let info = mode.info.to_bytes();
            let view = ModeView {
                width: mode.width,
                height: mode.height,
                refresh_hz: mode.refresh_hz,
                preferred: mode.preferred,
                interlaced: mode.interlaced,
                info: Text::new(&info),
            };
            // SAFETY: the crate's rules.
            unsafe { take(context, &view) };
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_crtc_lit(
    calls: *const Calls,
    crtc: u32,
    lit: *mut bool,
) -> i32 {
    // SAFETY: the crate's rules.
    let calls = unsafe { &*calls };
    // SAFETY: the crate's rules.
    calls.end(kms::crtc_lit(calls.device(), crtc), |is| unsafe {
        lit.write(is)
    })
}

/// `mode` is a ModeView's `info`; any other size is no mode.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_set_crtc(
    calls: *const Calls,
    crtc: u32,
    connector: u32,
    fb: u32,
    mode: Text,
) -> i32 {
    // SAFETY: the crate's rules.
    let (calls, mode) = unsafe { (&*calls, mode.bytes()) };
    let set = match mode.try_into() {
        Ok(bytes) => {
            let mode = ModeInfo::from_bytes(bytes);
            kms::set_crtc(calls.device(), crtc, connector, fb, &mode)
        }
        Err(_) => Err(kms::Error {
            text: format!(
                "SETCRTC {crtc} with no mode: {}",
                sys::strerror(sys::EINVAL)
            ),
            errno: sys::EINVAL,
        }),
    };
    calls.end(set, drop)
}

macro_rules! simple {
    ($($name:ident($($arg:ident),*) = $call:path;)*) => {$(
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(calls: *const Calls, $($arg: u32),*) -> i32 {
            // SAFETY: the crate's rules.
            let calls = unsafe { &*calls };
            calls.end($call(calls.device(), $($arg),*), drop)
        }
    )*};
}
simple! {
    thimsy_kms_crtc_off(crtc) = kms::crtc_off;
    thimsy_kms_remove_fb(fb) = kms::remove_fb;
    thimsy_kms_set_master() = kms::set_master;
    thimsy_kms_drop_master() = kms::drop_master;
    thimsy_kms_revoke_lease(lessee) = kms::revoke_lease;
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_page_flip(calls: *const Calls, crtc: u32, fb: u32) -> i32 {
    // SAFETY: the crate's rules.
    let calls = unsafe { &*calls };
    kms::page_flip(calls.device(), crtc, fb).err().unwrap_or(0)
}

/// The planes changed go to `take` also when one failed.
fn changed(calls: &Calls, what: kms::Changed, take: TakeIds, context: *mut c_void) -> i32 {
    // SAFETY: the crate's rules.
    unsafe { take(context, Ids::new(&what.0)) };
    calls.end(what.1, drop)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_upright_planes(
    calls: *const Calls,
    take: TakeIds,
    context: *mut c_void,
) -> i32 {
    // SAFETY: the crate's rules.
    let calls = unsafe { &*calls };
    changed(calls, kms::upright_planes(calls.device()), take, context)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_overlay_planes_off(
    calls: *const Calls,
    take: TakeIds,
    context: *mut c_void,
) -> i32 {
    // SAFETY: the crate's rules.
    let calls = unsafe { &*calls };
    changed(
        calls,
        kms::overlay_planes_off(calls.device()),
        take,
        context,
    )
}

/// The lease's descriptor in `fd`, which is the caller's from then on, and the lessee's id.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_kms_create_lease(
    calls: *const Calls,
    objects: Ids,
    fd: *mut RawFd,
    lessee: *mut u32,
) -> i32 {
    // SAFETY: the crate's rules.
    let (calls, objects) = unsafe { (&*calls, objects.list()) };
    calls.end(kms::create_lease(calls.device(), objects), |(lease, id)| {
        // SAFETY: the crate's rules.
        unsafe {
            fd.write(lease.into_raw_fd());
            lessee.write(id);
        }
    })
}
