// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The kernel's DRM requests that [`super`] uses (<drm/drm.h>, <drm/drm_mode.h>), each behind a function that
//! gives the kernel only memory it may use. A failed one gives its errno.

use std::ffi::{c_int, c_ulong, c_void};
use std::os::fd::{FromRawFd, OwnedFd, RawFd};

use crate::sys;

/// What makes the calls: the kernel, or a test's card.
pub trait Ioctl {
    /// ioctl(2)'s shape. Returns 0, or something else with errno set, as ioctl does.
    ///
    /// # Safety
    ///
    /// `arg` is null or points to the struct of the DRM request `request`, whose own pointers and counts name
    /// memory that may be read and written.
    unsafe fn ioctl(&self, fd: RawFd, request: c_ulong, arg: *mut c_void) -> c_int;
}

/// The real one: ioctl, retried on EINTR and EAGAIN as libdrm's drmIoctl does.
pub struct Kernel;

impl Ioctl for Kernel {
    unsafe fn ioctl(&self, fd: RawFd, request: c_ulong, arg: *mut c_void) -> c_int {
        // SAFETY: the caller's.
        unsafe { sys::ioctl_retry(fd, request, arg) }
    }
}

/// An open card and what makes its calls.
#[derive(Clone, Copy)]
pub struct Device<'a> {
    pub fd: RawFd,
    pub io: &'a dyn Ioctl,
}

pub type Result<T> = std::result::Result<T, i32>;

const READ_WRITE: c_ulong = 3;
const WRITE: c_ulong = 1;

/// _IOC for DRM's type, 'd'. The size of the struct is part of the number.
const fn request(direction: c_ulong, number: c_ulong, size: usize) -> c_ulong {
    direction << 30 | (size as c_ulong) << 16 | (b'd' as c_ulong) << 8 | number
}

/// A request's struct.
///
/// # Safety
///
/// The type is the kernel's struct for NUMBER, with only integers in it and no padding that is not a field.
unsafe trait Request: Default {
    const DIRECTION: c_ulong = READ_WRITE;
    const NUMBER: c_ulong;
    const REQUEST: c_ulong = request(Self::DIRECTION, Self::NUMBER, size_of::<Self>());
}

macro_rules! requests {
    ($($(#[$about:meta])* $name:ident = $number:literal { $($field:ident: $type:ty,)* })*) => {$(
        $(#[$about])*
        #[repr(C)]
        #[derive(Clone, Copy, Debug, Default)]
        pub struct $name { $(pub $field: $type,)* }
        // SAFETY: written after drm_mode.h; a test holds the numbers, and so the sizes, to the header's.
        unsafe impl Request for $name {
            const NUMBER: c_ulong = $number;
        }
    )*};
}

/// struct drm_mode_modeinfo
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ModeInfo {
    pub clock: u32,
    pub hdisplay: u16,
    pub hsync_start: u16,
    pub hsync_end: u16,
    pub htotal: u16,
    pub hskew: u16,
    pub vdisplay: u16,
    pub vsync_start: u16,
    pub vsync_end: u16,
    pub vtotal: u16,
    pub vscan: u16,
    pub vrefresh: u32,
    pub flags: u32,
    pub kind: u32,
    pub name: [u8; 32],
}

pub const MODE_INFO_BYTES: usize = size_of::<ModeInfo>();

impl ModeInfo {
    pub fn to_bytes(self) -> [u8; MODE_INFO_BYTES] {
        // SAFETY: integers alone, with no padding between or after them (68 bytes, as the header's struct).
        unsafe { std::mem::transmute(self) }
    }

    pub fn from_bytes(bytes: [u8; MODE_INFO_BYTES]) -> Self {
        // SAFETY: as above, and every value of those bytes is one of the struct's.
        unsafe { std::mem::transmute(bytes) }
    }
}

requests! {
    CardResources = 0xa0 {
        fb_id_ptr: u64, crtc_id_ptr: u64, connector_id_ptr: u64, encoder_id_ptr: u64,
        count_fbs: u32, count_crtcs: u32, count_connectors: u32, count_encoders: u32,
        min_width: u32, max_width: u32, min_height: u32, max_height: u32,
    }
    GetCrtc = 0xa1 { crtc: CrtcState, }
    SetCrtc = 0xa2 { crtc: CrtcState, }
    GetEncoder = 0xa6 {
        encoder_id: u32, encoder_type: u32, crtc_id: u32, possible_crtcs: u32, possible_clones: u32,
    }
    GetConnector = 0xa7 {
        encoders_ptr: u64, modes_ptr: u64, props_ptr: u64, prop_values_ptr: u64,
        count_modes: u32, count_props: u32, count_encoders: u32,
        encoder_id: u32, connector_id: u32, connector_type: u32, connector_type_id: u32,
        connection: u32, mm_width: u32, mm_height: u32, subpixel: u32, pad: u32,
    }
    GetProperty = 0xaa {
        values_ptr: u64, enum_blob_ptr: u64, prop_id: u32, flags: u32, name: [u8; 32],
        count_values: u32, count_enum_blobs: u32,
    }
    RemoveFb = 0xaf { id: u32, }
    PageFlip = 0xb0 { crtc_id: u32, fb_id: u32, flags: u32, reserved: u32, user_data: u64, }
    PlaneResources = 0xb5 { plane_id_ptr: u64, count_planes: u32, pad: u32, }
    GetPlane = 0xb6 {
        plane_id: u32, crtc_id: u32, fb_id: u32, possible_crtcs: u32, gamma_size: u32,
        count_format_types: u32, format_type_ptr: u64,
    }
    SetPlane = 0xb7 {
        plane_id: u32, crtc_id: u32, fb_id: u32, flags: u32,
        crtc_x: i32, crtc_y: i32, crtc_w: u32, crtc_h: u32,
        src_x: u32, src_y: u32, src_h: u32, src_w: u32,
    }
    ObjectProperties = 0xb9 {
        props_ptr: u64, prop_values_ptr: u64, count_props: u32, obj_id: u32, obj_type: u32, pad: u32,
    }
    Atomic = 0xbc {
        flags: u32, count_objs: u32, objs_ptr: u64, count_props_ptr: u64, props_ptr: u64,
        prop_values_ptr: u64, reserved: u64, user_data: u64,
    }
    CreateLease = 0xc6 { object_ids: u64, object_count: u32, flags: u32, lessee_id: u32, fd: u32, }
    RevokeLease = 0xc9 { lessee_id: u32, }
}

/// struct drm_mode_crtc
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct CrtcState {
    pub set_connectors_ptr: u64,
    pub count_connectors: u32,
    pub crtc_id: u32,
    pub fb_id: u32,
    pub x: u32,
    pub y: u32,
    pub gamma_size: u32,
    pub mode_valid: u32,
    pub mode: ModeInfo,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
struct SetClientCap {
    capability: u64,
    value: u64,
}

// SAFETY: as in requests!.
unsafe impl Request for SetClientCap {
    const DIRECTION: c_ulong = WRITE;
    const NUMBER: c_ulong = 0x0d;
}

const SET_MASTER: c_ulong = request(0, 0x1e, 0);
const DROP_MASTER: c_ulong = request(0, 0x1f, 0);

pub const CAP_UNIVERSAL_PLANES: u64 = 2;
pub const CAP_ATOMIC: u64 = 3;
pub const MODE_TYPE_PREFERRED: u32 = 1 << 3;
pub const MODE_FLAG_INTERLACE: u32 = 1 << 4;
pub const MODE_FLAG_DBLSCAN: u32 = 1 << 5;
pub const ROTATE_0: u64 = 1;
const OBJECT_PLANE: u32 = 0xeeee_eeee;

/// A slice for the kernel to fill; 0 for an empty one.
fn fill<T>(slice: &mut [T]) -> u64 {
    if slice.is_empty() {
        0
    } else {
        slice.as_mut_ptr() as u64
    }
}

fn count<T>(slice: &[T]) -> u32 {
    slice.len() as u32
}

impl Device<'_> {
    fn raw(&self, request: c_ulong, arg: *mut c_void) -> Result<()> {
        // SAFETY: private, and each caller in this file passes null or a request's struct whose pointers and
        // counts are those of slices and values that it holds through the call.
        match unsafe { self.io.ioctl(self.fd, request, arg) } {
            0 => Ok(()),
            _ => Err(sys::errno()),
        }
    }

    fn call<T: Request>(&self, arg: &mut T) -> Result<()> {
        self.raw(T::REQUEST, (arg as *mut T).cast())
    }

    pub fn set_client_cap(&self, capability: u64) -> Result<()> {
        self.call(&mut SetClientCap {
            capability,
            value: 1,
        })
    }

    pub fn set_master(&self) -> Result<()> {
        self.raw(SET_MASTER, std::ptr::null_mut())
    }

    pub fn drop_master(&self) -> Result<()> {
        self.raw(DROP_MASTER, std::ptr::null_mut())
    }

    /// The counts of all, and the ids that fit.
    pub fn resources(
        &self,
        crtcs: &mut [u32],
        connectors: &mut [u32],
        encoders: &mut [u32],
    ) -> Result<CardResources> {
        let mut r = CardResources {
            count_crtcs: count(crtcs),
            count_connectors: count(connectors),
            count_encoders: count(encoders),
            crtc_id_ptr: fill(crtcs),
            connector_id_ptr: fill(connectors),
            encoder_id_ptr: fill(encoders),
            ..Default::default()
        };
        self.call(&mut r).map(|()| r)
    }

    /// The connector, its modes and encoders that fit, and the counts of all. The kernel probes the connector
    /// only when no mode is asked for.
    pub fn connector(
        &self,
        id: u32,
        modes: &mut [ModeInfo],
        encoders: &mut [u32],
    ) -> Result<GetConnector> {
        let mut c = GetConnector {
            connector_id: id,
            count_modes: count(modes),
            count_encoders: count(encoders),
            modes_ptr: fill(modes),
            encoders_ptr: fill(encoders),
            ..Default::default()
        };
        self.call(&mut c).map(|()| c)
    }

    pub fn encoder(&self, id: u32) -> Result<GetEncoder> {
        let mut e = GetEncoder {
            encoder_id: id,
            ..Default::default()
        };
        self.call(&mut e).map(|()| e)
    }

    /// The count of all planes, and the ids that fit.
    pub fn planes(&self, ids: &mut [u32]) -> Result<u32> {
        let mut r = PlaneResources {
            count_planes: count(ids),
            plane_id_ptr: fill(ids),
            pad: 0,
        };
        self.call(&mut r).map(|()| r.count_planes)
    }

    /// Without its formats.
    pub fn plane(&self, id: u32) -> Result<GetPlane> {
        let mut p = GetPlane {
            plane_id: id,
            ..Default::default()
        };
        self.call(&mut p).map(|()| p)
    }

    /// The count of all properties of a plane, and those that fit.
    pub fn plane_properties(&self, id: u32, ids: &mut [u32], values: &mut [u64]) -> Result<u32> {
        let room = ids.len().min(values.len());
        let mut p = ObjectProperties {
            obj_id: id,
            obj_type: OBJECT_PLANE,
            count_props: room as u32,
            props_ptr: fill(ids),
            prop_values_ptr: fill(values),
            pad: 0,
        };
        self.call(&mut p).map(|()| p.count_props)
    }

    pub fn property_name(&self, id: u32) -> Result<Vec<u8>> {
        let mut p = GetProperty {
            prop_id: id,
            ..Default::default()
        };
        self.call(&mut p)?;
        Ok(p.name.into_iter().take_while(|&c| c != 0).collect())
    }

    pub fn crtc(&self, id: u32) -> Result<CrtcState> {
        let mut c = GetCrtc::default();
        c.crtc.crtc_id = id;
        self.call(&mut c).map(|()| c.crtc)
    }

    /// Shows the framebuffer on the connector.
    pub fn set_crtc(&self, id: u32, connector: u32, fb: u32, mode: &ModeInfo) -> Result<()> {
        let mut connector = [connector];
        self.call(&mut SetCrtc {
            crtc: CrtcState {
                crtc_id: id,
                fb_id: fb,
                set_connectors_ptr: fill(&mut connector),
                count_connectors: 1,
                mode: *mode,
                mode_valid: 1,
                ..Default::default()
            },
        })
    }

    pub fn crtc_off(&self, id: u32) -> Result<()> {
        let mut c = SetCrtc::default();
        c.crtc.crtc_id = id;
        self.call(&mut c)
    }

    pub fn page_flip(&self, crtc_id: u32, fb_id: u32) -> Result<()> {
        self.call(&mut PageFlip {
            crtc_id,
            fb_id,
            ..Default::default()
        })
    }

    pub fn remove_fb(&self, id: u32) -> Result<()> {
        self.call(&mut RemoveFb { id })
    }

    /// The plane with no framebuffer.
    pub fn plane_off(&self, plane_id: u32) -> Result<()> {
        self.call(&mut SetPlane {
            plane_id,
            ..Default::default()
        })
    }

    /// One commit with one object's properties, each an id and its value.
    pub fn atomic<const N: usize>(
        &self,
        object: u32,
        mut ids: [u32; N],
        mut values: [u64; N],
    ) -> Result<()> {
        let mut object = [object];
        let mut properties = [N as u32];
        self.call(&mut Atomic {
            count_objs: 1,
            objs_ptr: fill(&mut object),
            count_props_ptr: fill(&mut properties),
            props_ptr: fill(&mut ids),
            prop_values_ptr: fill(&mut values),
            ..Default::default()
        })
    }

    /// The lease's descriptor, close-on-exec, and the lessee's id.
    pub fn create_lease(&self, objects: &[u32]) -> Result<(OwnedFd, u32)> {
        let mut objects = objects.to_vec();
        let mut lease = CreateLease {
            object_ids: fill(&mut objects),
            object_count: count(&objects),
            flags: sys::O_CLOEXEC as u32,
            ..Default::default()
        };
        self.call(&mut lease)?;
        // SAFETY: the kernel made it for this call, so nothing else owns it.
        let fd = unsafe { OwnedFd::from_raw_fd(lease.fd as RawFd) };
        Ok((fd, lease.lessee_id))
    }

    pub fn revoke_lease(&self, lessee_id: u32) -> Result<()> {
        self.call(&mut RevokeLease { lessee_id })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The numbers that a C program printed from <drm/drm.h>. Each holds its struct's size.
    #[test]
    fn the_requests_have_the_headers_numbers() {
        assert_eq!(SetClientCap::REQUEST, 0x4010_640d);
        assert_eq!(SET_MASTER, 0x641e);
        assert_eq!(DROP_MASTER, 0x641f);
        assert_eq!(CardResources::REQUEST, 0xc040_64a0);
        assert_eq!(GetCrtc::REQUEST, 0xc068_64a1);
        assert_eq!(SetCrtc::REQUEST, 0xc068_64a2);
        assert_eq!(GetEncoder::REQUEST, 0xc014_64a6);
        assert_eq!(GetConnector::REQUEST, 0xc050_64a7);
        assert_eq!(GetProperty::REQUEST, 0xc040_64aa);
        assert_eq!(RemoveFb::REQUEST, 0xc004_64af);
        assert_eq!(PageFlip::REQUEST, 0xc018_64b0);
        assert_eq!(PlaneResources::REQUEST, 0xc010_64b5);
        assert_eq!(GetPlane::REQUEST, 0xc020_64b6);
        assert_eq!(SetPlane::REQUEST, 0xc030_64b7);
        assert_eq!(ObjectProperties::REQUEST, 0xc020_64b9);
        assert_eq!(Atomic::REQUEST, 0xc038_64bc);
        assert_eq!(CreateLease::REQUEST, 0xc018_64c6);
        assert_eq!(RevokeLease::REQUEST, 0xc004_64c9);
        assert_eq!(MODE_INFO_BYTES, 68);
    }
}
