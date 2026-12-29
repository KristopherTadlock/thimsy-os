// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The built-in panel through KMS with one dumb buffer: no GPU, no compositor. Nano is not running, so this program is
//! the DRM master. The panel is the first connected connector of an internal kind (DSI, eDP, LVDS, DPI), else the first
//! connected one, at its preferred mode; `on` sets the CRTC to the buffer, `off` disables the CRTC (the panel driver
//! takes its backlight with it; screen.rs also sets bl_power, power.rs). A buffer drawn while the CRTC is off shows at
//! the next `on`.

use std::fs::OpenOptions;
use std::os::fd::{AsRawFd, OwnedFd};
use std::time::Duration;

use thimsy_base::kms::{self, Device, Kernel, ModeInfo};
use thimsy_base::{path as as_path, show, sys};

use super::sys::DumbBuffer;
use crate::core::picture::Canvas;

// DRM_MODE_CONNECTOR_*
const LVDS: u32 = 7;
const EDP: u32 = 14;
const DSI: u32 = 16;
const DPI: u32 = 17;
/// DRM_MODE_CONNECTED
const CONNECTED: u32 = 1;

pub struct Display {
    name: String,
    buffer: DumbBuffer,
    connector: u32,
    crtc: u32,
    mode: ModeInfo,
}

struct Connector {
    id: u32,
    kind: u32,
    connected: bool,
    /// The one that drives it now; 0: none
    encoder: u32,
    encoders: Vec<u32>,
    modes: Vec<ModeInfo>,
}

/// The connector as it is now: the first call, with no room for modes, has the kernel probe it.
fn probe(card: Device, id: u32) -> Option<Connector> {
    let mut room = card.connector(id, &mut [], &mut []).ok()?;
    loop {
        // Room for one mode at least, or the kernel would probe again.
        let mut modes = vec![ModeInfo::default(); room.count_modes.max(1) as usize];
        let mut encoders = vec![0; room.count_encoders as usize];
        let got = card.connector(id, &mut modes, &mut encoders).ok()?;
        if got.count_modes as usize <= modes.len() && got.count_encoders as usize <= encoders.len()
        {
            modes.truncate(got.count_modes as usize);
            encoders.truncate(got.count_encoders as usize);
            return Some(Connector {
                id,
                kind: got.connector_type,
                connected: got.connection == CONNECTED,
                encoder: got.encoder_id,
                encoders,
                modes,
            });
        }
        room = got;
    }
}

/// The CRTC that drives the connector now, else the first one that its encoders allow.
fn crtc_for(card: Device, crtcs: &[u32], connector: &Connector) -> Option<u32> {
    if connector.encoder != 0
        && let Ok(encoder) = card.encoder(connector.encoder)
        && encoder.crtc_id != 0
    {
        return Some(encoder.crtc_id);
    }
    let encoders = connector.encoders.iter();
    encoders
        .filter_map(|encoder| card.encoder(*encoder).ok())
        .find_map(|encoder| {
            let mut indexed = crtcs.iter().take(32).enumerate();
            let allowed = indexed.find(|(n, _)| encoder.possible_crtcs & 1 << n != 0);
            allowed.map(|(_, crtc)| *crtc)
        })
}

fn device(card: &impl AsRawFd) -> Device<'static> {
    Device {
        fd: card.as_raw_fd(),
        io: &Kernel,
    }
}

impl Display {
    /// `card`: a /dev/dri/cardN path, or empty for the first card with a connected connector. Paths are under root.
    pub fn open(root: &[u8], card: &[u8]) -> Result<Self, String> {
        let cards = if card.is_empty() {
            (0..8)
                .map(|n| format!("/dev/dri/card{n}").into_bytes())
                .collect()
        } else {
            vec![card.to_vec()]
        };
        let mut why = "no DRM card".into();
        for card in cards {
            let path = [root, &card].concat();
            let file = OpenOptions::new()
                .read(true)
                .write(true)
                .open(as_path(&path));
            let Ok(file) = file else { continue };
            match Self::on_card(file.into(), show(&path).into_owned()) {
                Ok(display) => return Ok(display),
                Err(e) => why = e,
            }
        }
        Err(why)
    }

    fn on_card(card: OwnedFd, name: String) -> Result<Self, String> {
        let about = device(&card);
        let (crtcs, connectors) =
            kms::read_resources(about).map_err(|_| format!("{name} has no KMS resources"))?;
        let find = |internal_alone: bool| {
            let mut probed = connectors.iter().filter_map(|id| probe(about, *id));
            probed.find(|c| {
                let internal = matches!(c.kind, DSI | EDP | LVDS | DPI);
                c.connected && !c.modes.is_empty() && (internal || !internal_alone)
            })
        };
        let connector = find(true)
            .or_else(|| find(false))
            .ok_or_else(|| format!("{name} has no connected screen"))?;
        let preferred = |mode: &&ModeInfo| mode.kind & kms::drm::MODE_TYPE_PREFERRED != 0;
        let mode = connector.modes.iter().find(preferred);
        let mode = *mode.unwrap_or(&connector.modes[0]);
        let crtc = crtc_for(about, &crtcs, &connector)
            .filter(|crtc| *crtc != 0)
            .ok_or_else(|| format!("{name}: no CRTC for the screen"))?;
        let buffer = DumbBuffer::new(card, mode.hdisplay.into(), mode.vdisplay.into())
            .map_err(|e| format!("{name}: {e}"))?;
        Ok(Self {
            name,
            buffer,
            connector: connector.id,
            crtc,
            mode,
        })
    }

    pub fn name(&self) -> &str {
        &self.name
    }

    pub fn width(&self) -> i32 {
        self.mode.hdisplay.into()
    }

    pub fn height(&self) -> i32 {
        self.mode.vdisplay.into()
    }

    pub fn canvas(&mut self, rotation: i32) -> Canvas<'_> {
        let (width, height) = (self.width(), self.height());
        let stride = self.buffer.stride() as i32;
        Canvas::new(self.buffer.pixels(), width, height, stride, rotation)
    }

    /// Shows the buffer. Retries for up to 2 s while another process still holds the display (a charge screen of an
    /// earlier session being killed).
    pub fn on(&self) -> Result<(), String> {
        let card = device(&self.buffer);
        for attempt in 0.. {
            let shown = card.set_crtc(self.crtc, self.connector, self.buffer.fb(), &self.mode);
            match shown {
                Ok(()) => break,
                // Not the master yet: an earlier charge screen (or anything else) still has the display.
                Err(sys::EACCES | sys::EPERM) if attempt < 20 => {
                    if attempt == 0 {
                        let _ = card.set_master();
                    }
                    std::thread::sleep(Duration::from_millis(100));
                    let _ = card.set_master();
                }
                Err(e) => return Err(format!("drmModeSetCrtc: {}", sys::strerror(e))),
            }
        }
        Ok(())
    }

    pub fn off(&self) -> Result<(), String> {
        device(&self.buffer)
            .crtc_off(self.crtc)
            .map_err(|e| format!("drmModeSetCrtc (off): {}", sys::strerror(e)))
    }
}
