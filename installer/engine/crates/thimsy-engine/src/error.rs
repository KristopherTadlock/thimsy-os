use std::fmt;

/// Stable error codes the app maps to messages (see docs/engine-protocol.md).
#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Code {
    DeviceNotFound,
    WrongDevice,
    DownloadFailed,
    HashMismatch,
    NotEnoughSpace,
    ToolMissing,
    ToolFailed,
    UnsupportedHost,
    ProfileUnavailable,
    UnlockGuided,
    Cancelled,
    BadInput,
    /// A Thimsy package that can't be used: not a package, a malformed
    /// `pack.json`, made for another device, profile or official firmware,
    /// or needing a newer installer.
    BadPackage,
    /// Another engine run holds the workspace lock.
    Busy,
    /// Update mode refused: the device doesn't run the base the update
    /// relies on.
    FullInstallNeeded,
    /// The chosen card is gone or isn't the one the user confirmed (its
    /// fingerprint differs), or its games drive isn't complete.
    DriveChanged,
    /// The card is write-protected.
    DriveProtected,
    /// The card is smaller than the device's card needs.
    DriveTooSmall,
    /// Another program holds the card (a volume won't unmount).
    DriveBusy,
    /// The card holds less than it reports (the capacity probe failed).
    DriveFakeCapacity,
    /// The user declined the permission prompt for writing the card.
    ElevationDeclined,
    /// Writing to the card failed.
    WriteFailed,
    /// The card doesn't read back what was written.
    VerifyFailed,
    Internal,
}

impl Code {
    pub fn as_str(self) -> &'static str {
        match self {
            Code::DeviceNotFound => "device_not_found",
            Code::WrongDevice => "wrong_device",
            Code::DownloadFailed => "download_failed",
            Code::HashMismatch => "hash_mismatch",
            Code::NotEnoughSpace => "not_enough_space",
            Code::ToolMissing => "tool_missing",
            Code::ToolFailed => "tool_failed",
            Code::UnsupportedHost => "unsupported_host",
            Code::ProfileUnavailable => "profile_unavailable",
            Code::UnlockGuided => "unlock_guided",
            Code::Cancelled => "cancelled",
            Code::BadInput => "bad_input",
            Code::BadPackage => "bad_package",
            Code::Busy => "busy",
            Code::FullInstallNeeded => "full_install_needed",
            Code::DriveChanged => "drive_changed",
            Code::DriveProtected => "drive_protected",
            Code::DriveTooSmall => "drive_too_small",
            Code::DriveBusy => "drive_busy",
            Code::DriveFakeCapacity => "drive_fake_capacity",
            Code::ElevationDeclined => "elevation_declined",
            Code::WriteFailed => "write_failed",
            Code::VerifyFailed => "verify_failed",
            Code::Internal => "internal",
        }
    }
}

/// An error with a code and an optional hint for the user.
#[derive(Debug)]
pub struct EngineError {
    pub code: Code,
    pub message: String,
    pub hint: Option<String>,
    /// The card as the engine left it, for errors of a card write after the
    /// card's old partition table was wiped (`drive_after` in the protocol).
    pub drive_after: Option<serde_json::Value>,
}

impl EngineError {
    pub fn new(code: Code, message: impl Into<String>) -> Self {
        EngineError {
            code,
            message: message.into(),
            hint: None,
            drive_after: None,
        }
    }
    pub fn hint(mut self, hint: impl Into<String>) -> Self {
        self.hint = Some(hint.into());
        self
    }
}

impl fmt::Display for EngineError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for EngineError {}

/// Shorthand: `bail_code!(Code::X, "message {}", arg)`.
#[macro_export]
macro_rules! bail_code {
    ($code:expr, $($arg:tt)*) => {
        return Err($crate::error::EngineError::new($code, format!($($arg)*)).into())
    };
}

/// The `drive_after` of the first [`EngineError`] in `err`'s chain that has
/// one.
pub fn drive_after_of(err: &anyhow::Error) -> Option<serde_json::Value> {
    err.chain()
        .filter_map(|c| c.downcast_ref::<EngineError>())
        .find_map(|e| e.drive_after.clone())
}

/// Finds the code of an `anyhow::Error`, or `Internal`.
pub fn code_of(err: &anyhow::Error) -> (Code, Option<String>) {
    for cause in err.chain() {
        if let Some(e) = cause.downcast_ref::<EngineError>() {
            return (e.code, e.hint.clone());
        }
    }
    (Code::Internal, None)
}
