// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A WebDAV server on 127.0.0.1 that knows the requests a case gave it, each with its answer, and says 404 to every
//! other. A request is its method and path, and a PROPFIND's depth: "PROPFIND /dav/roms/ 1".

use std::collections::BTreeMap;
use std::io::{Read, Write};
use std::net::{Shutdown, TcpListener, TcpStream};
use std::os::fd::AsRawFd;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use thimsy_base::sys::{PollFd, poll_fds};

use crate::core::options::Options;

const MULTI: &str = "207 Multi-Status";

/// Nothing is said for this long, or until the client goes.
#[derive(Clone, Copy)]
struct Silence {
    time: Duration,
    /// the request's body is taken first
    reads: bool,
}

#[derive(Default)]
struct Said {
    answers: BTreeMap<String, String>,
    silences: BTreeMap<String, Silence>,
    /// the connection each request last came over
    came_over: BTreeMap<String, usize>,
    asked: Vec<String>,
    sign_ins: usize,
    /// every connection that was made, to end them by
    connections: Vec<TcpStream>,
}

struct Shared {
    /// it wants a Digest sign-in (any will do) and keeps its connections open
    digest: bool,
    stop: AtomicBool,
    said: Mutex<Said>,
}

pub struct ScriptedDav {
    port: u16,
    shared: Arc<Shared>,
    thread: Option<JoinHandle<()>>,
}

fn whole(head: &str, body: &str, digest: bool) -> String {
    let close = if digest { "" } else { "\r\nConnection: close" };
    let length = body.len();
    format!("HTTP/1.1 {head}\r\nContent-Length: {length}{close}\r\n\r\n{body}")
}

fn header<'a>(request: &'a str, name: &str) -> Option<&'a str> {
    request
        .split("\r\n")
        .find_map(|line| line.strip_prefix(name)?.strip_prefix(": "))
}

/// The request's name, from its head.
fn name_of(head: &str) -> String {
    let mut words = head.split(' ');
    let method = words.next().unwrap_or_default();
    let path = words.next().unwrap_or_default();
    let depth = header(head, "Depth").map(|d| format!(" {d}"));
    format!("{method} {path}{}", depth.unwrap_or_default())
}

impl Shared {
    fn said(&self) -> MutexGuard<'_, Said> {
        self.said.lock().unwrap()
    }

    fn keep_silent(&self, client: &TcpStream, time: Duration) {
        const POLLRDHUP: i16 = 0x2000;
        let start = Instant::now();
        while !self.stop.load(Ordering::Relaxed) && start.elapsed() < time {
            let mut gone = [PollFd {
                fd: client.as_raw_fd(),
                events: POLLRDHUP,
                revents: 0,
            }];
            if poll_fds(&mut gone, 50).unwrap() > 0 {
                return;
            }
        }
    }

    /// One request and its answer; whether the connection stays open.
    fn serve_one(&self, client: &mut TcpStream, connection: usize) -> Option<()> {
        // The whole request, body and all: a connection closed on unread bytes is reset.
        let mut request = vec![];
        let mut part = [0; 4096];
        let head = loop {
            let n = client.read(&mut part).ok().filter(|n| *n > 0)?;
            request.extend_from_slice(&part[..n]);
            if let Some(end) = request.windows(4).position(|w| w == b"\r\n\r\n") {
                break end;
            }
        };
        let body = request.len() - head - 4;
        let head = String::from_utf8(request[..head].to_vec()).unwrap();
        let name = name_of(&head);
        let signed_in = header(&head, "Authorization").is_some();
        let silence = {
            let mut said = self.said();
            said.sign_ins += usize::from(signed_in);
            said.silences.get(&name).copied()
        };
        if silence.is_none_or(|s| s.reads) {
            let length = header(&head, "Content-Length").map_or(0, |l| l.parse().unwrap());
            let mut left = length - body;
            while left > 0 {
                left -= client.read(&mut part).ok().filter(|n| *n > 0)?;
            }
        }
        if let Some(silence) = silence {
            self.keep_silent(client, silence.time);
        }
        let answer = {
            let mut said = self.said();
            said.asked.push(name.clone());
            said.came_over.insert(name.clone(), connection);
            if self.digest && !signed_in {
                let head = "401 Unauthorized\r\n\
                            WWW-Authenticate: Digest realm=\"test\", nonce=\"6f1c\", qop=\"auth\"";
                whole(head, "", true)
            } else {
                let known = said.answers.get(&name).cloned();
                known.unwrap_or_else(|| whole("404 Not Found", "", self.digest))
            }
        };
        client.write_all(answer.as_bytes()).ok()?;
        self.digest.then_some(())
    }
}

impl ScriptedDav {
    pub fn new() -> Self {
        Self::with(false)
    }

    /// One that wants a Digest sign-in.
    pub fn digest() -> Self {
        Self::with(true)
    }

    fn with(digest: bool) -> Self {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let shared = Arc::new(Shared {
            digest,
            stop: AtomicBool::new(false),
            said: Mutex::default(),
        });
        let server = Arc::clone(&shared);
        let serve = move || {
            thread::scope(|all| {
                for client in listener.incoming() {
                    let mut client = client.unwrap();
                    if server.stop.load(Ordering::Relaxed) {
                        break;
                    }
                    let connection = {
                        let mut said = server.said();
                        said.connections.push(client.try_clone().unwrap());
                        said.connections.len()
                    };
                    let server = &server;
                    all.spawn(move || {
                        while server.serve_one(&mut client, connection).is_some() {}
                        let _ = client.shutdown(Shutdown::Both);
                    });
                }
                for client in &server.said().connections {
                    let _ = client.shutdown(Shutdown::Both);
                }
            });
        };
        Self {
            port,
            shared,
            thread: Some(thread::spawn(serve)),
        }
    }

    pub fn options(&self) -> Options {
        Options {
            host: b"127.0.0.1".to_vec(),
            port: self.port.into(),
            path: b"dav".to_vec(),
            ..Options::default()
        }
    }

    fn set(&self, request: &str, head: &str, body: &str) {
        let answer = whole(head, body, self.shared.digest);
        self.shared
            .said()
            .answers
            .insert(request.to_owned(), answer);
    }

    /// An answer to a request; the last one given counts.
    pub fn say(&self, request: &str, status: &str) {
        self.set(request, status, "");
    }

    /// The same with a multistatus of these responses.
    pub fn say_all(&self, request: &str, responses: &[String]) {
        let head = format!("{MULTI}\r\nContent-Type: application/xml");
        let inner = responses.concat();
        let body = format!("<multistatus xmlns=\"DAV:\">{inner}</multistatus>");
        self.set(request, &head, &body);
    }

    pub fn redirect_to(&self, request: &str, url: &str) {
        let head = format!("301 Moved Permanently\r\nLocation: {url}");
        self.set(request, &head, "");
    }

    pub fn redirect(&self, request: &str, path: &str) {
        self.redirect_to(request, &format!("http://127.0.0.1:{}{path}", self.port));
    }

    /// Nothing is said to a request for this long, or until the client goes. `reads`: its body is taken first.
    pub fn silent(&self, request: &str, seconds: u64, reads: bool) {
        let time = Duration::from_secs(seconds);
        let mut said = self.shared.said();
        said.silences
            .insert(request.to_owned(), Silence { time, reads });
    }

    pub fn asked(&self, request: &str) -> usize {
        let said = self.shared.said();
        said.asked.iter().filter(|r| *r == request).count()
    }

    /// How many requests brought a user name and password.
    pub fn sign_ins(&self) -> usize {
        self.shared.said().sign_ins
    }

    /// The connection a request last came over: 1 is the first that was made; None: it never came.
    pub fn came_over(&self, request: &str) -> Option<usize> {
        self.shared.said().came_over.get(request).copied()
    }
}

impl Drop for ScriptedDav {
    fn drop(&mut self) {
        self.shared.stop.store(true, Ordering::Relaxed);
        let _ = TcpStream::connect(("127.0.0.1", self.port)); // it is waiting for one
        let ended = self.thread.take().unwrap().join();
        if !thread::panicking() {
            ended.unwrap();
        }
    }
}
