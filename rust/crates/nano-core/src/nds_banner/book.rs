// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What is known of the games' banners, and which are to be looked at (NdsBannerBook).

use std::collections::{HashMap, VecDeque};

use super::{From, Job, Loaded, hash};

/// How many icons wait here for their first draw. Any other is read again from its record when it is drawn.
const ICONS_HELD: usize = 512;

#[derive(Default)]
struct Game {
    title: Vec<u8>,
    /// Waiting for the upload; empty: not.
    pixels: Vec<u8>,
    ident: u64,
    /// 0: no icon.
    icon_hash: u64,
    retry_at: i64,
    known: bool,
    /// Queued, or with the worker.
    waiting: bool,
    /// Drawn, and its icon is not here.
    wanted: bool,
}

/// What a drawn game's icon is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Icon {
    Pixels,
    None,
    Later,
}
crate::wire_enum!(Icon { Pixels = 0, None = 1, Later = 2 });

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct News {
    pub names: bool,
    pub stale: bool,
    pub repaint: bool,
}
crate::wire_struct!(News {
    names,
    stale,
    repaint
});

#[derive(Default)]
pub struct Book {
    games: HashMap<Vec<u8>, Game>,
    queue: VecDeque<Vec<u8>>,
    stale: Vec<Vec<u8>>,
    held: usize,
}

impl Book {
    fn game(&mut self, rom: &[u8]) -> &mut Game {
        if !self.games.contains_key(rom) {
            self.games.insert(rom.to_vec(), Game::default());
        }
        self.games.get_mut(rom).expect("it was put there")
    }

    pub fn look(&mut self, rom: &[u8], now_ms: i64) -> bool {
        let game = self.game(rom);
        if game.waiting || now_ms < game.retry_at {
            return false;
        }
        game.waiting = true;
        if game.wanted {
            // It was drawn while it was too early to try again.
            self.queue.push_front(rom.to_vec());
        } else {
            self.queue.push_back(rom.to_vec());
        }
        true
    }

    /// The icon of a game that is drawn, its pixels, and whether this call queued it.
    pub fn icon(&mut self, rom: &[u8], now_ms: i64) -> (Icon, Vec<u8>, bool) {
        let game = self.game(rom);
        if !game.pixels.is_empty() {
            let pixels = std::mem::take(&mut game.pixels);
            self.held -= 1;
            return (Icon::Pixels, pixels, false);
        }
        if game.known && game.icon_hash == 0 {
            return (Icon::None, Vec::new(), false);
        }
        let first = !std::mem::replace(&mut game.wanted, true);
        // It is on the screen: before the games that are only looked at for their titles.
        let queued = !game.waiting && now_ms >= game.retry_at;
        if queued {
            game.waiting = true;
            self.queue.push_front(rom.to_vec());
        } else if game.waiting && first {
            // Searched for once, not at every frame. Not there: the worker has it, see land().
            if let Some(at) = self.queue.iter().position(|queued| queued == rom)
                && let Some(rom) = self.queue.remove(at)
            {
                self.queue.push_front(rom);
            }
        }
        (Icon::Later, Vec::new(), queued)
    }

    pub fn next_job(&mut self) -> Option<Job> {
        let rom = self.queue.pop_front()?;
        let game = self.game(&rom);
        Some(Job {
            known: game.known,
            ident: game.ident,
            want_icon: game.wanted && game.pixels.is_empty(),
            rom,
        })
    }

    pub fn land(&mut self, rom: &[u8], got: Loaded, now_ms: i64) -> News {
        let held = self.held;
        let game = self.game(rom);
        let wanted = std::mem::take(&mut game.wanted);
        game.waiting = false;
        match got.from {
            From::Same => {
                if wanted {
                    // Drawn while the worker only looked whether the file is the same.
                    (game.wanted, game.waiting) = (true, true);
                    self.queue.push_front(rom.to_vec());
                }
                return News::default();
            }
            From::Unread => {
                game.retry_at = now_ms.saturating_add(got.retry_ms);
                return News::default();
            }
            From::File => game.ident = got.ident,
            From::Copy => {}
        }
        let rgba = got.banner.rgba;
        let icon_hash = if rgba.is_empty() { 0 } else { hash(&rgba) | 1 };
        let another = !game.known || icon_hash != game.icon_hash;
        let mut news = News {
            names: got.banner.title != game.title,
            stale: game.known && another,
            repaint: false,
        };
        let had = !game.pixels.is_empty();
        if another {
            game.pixels.clear();
        }
        let empty = game.pixels.is_empty();
        let held = held - usize::from(had && empty);
        let keep = icon_hash != 0 && empty && (wanted || (another && held < ICONS_HELD));
        if keep {
            game.pixels = rgba;
            news.repaint = wanted;
        }
        game.known = true;
        game.title = got.banner.title;
        game.icon_hash = icon_hash;
        game.retry_at = 0;
        self.held = held + usize::from(keep);
        if news.stale {
            self.stale.push(rom.to_vec());
        }
        news
    }

    pub fn queued(&self) -> bool {
        !self.queue.is_empty()
    }

    /// Empty: not known, or none.
    pub fn title(&self, rom: &[u8]) -> &[u8] {
        self.games.get(rom).map_or(b"", |game| &game.title)
    }

    pub fn take_stale(&mut self) -> Vec<Vec<u8>> {
        std::mem::take(&mut self.stale)
    }

    pub fn icons_held(&self) -> usize {
        self.held
    }
}
