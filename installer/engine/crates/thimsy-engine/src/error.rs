use std::fmt;

/// Stable error codes the app maps to messages (see docs/engine-protocol.md).
#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Code {
    DeviceNotFound,
    WrongDevice,
    /// Two or more devices are in download mode, and the flashing tool
    /// can't be told which one to use.
    MoreThanOneDevice,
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
    /// The server has a newer Thimsy package than the one an earlier build
    /// downloaded. Nothing is wrong: the user says which one to use.
    NewerPackage,
    /// Another engine run holds the workspace lock.
    Busy,
    /// Everything was written, but a boot partition doesn't read back as
    /// written, even after writing it again.
    InstallNotVerified,
    /// Windows: another maker's driver has the device in download mode. It
    /// is replaced only when the user says so.
    OtherDriver,
    /// Update mode refused: the device doesn't run the base the update
    /// relies on.
    FullInstallNeeded,
    /// The chosen drive is protected: a system disk, a partition, a fixed
    /// internal disk, or a file (universal_installer.md 7.3).
    DriveProtected,
    /// The card is too small for the image and its games drive.
    DriveTooSmall,
    /// The drive's size is not the size the user confirmed.
    DriveChanged,
    /// Writing the card failed.
    WriteFailed,
    /// The card did not read back as written.
    VerifyFailed,
    /// The card already holds another first-start choice: the one refusal
    /// `preseed --force` overrides.
    PreseedExists,
    Internal,
}

impl Code {
    pub fn as_str(self) -> &'static str {
        match self {
            Code::DeviceNotFound => "device_not_found",
            Code::WrongDevice => "wrong_device",
            Code::MoreThanOneDevice => "more_than_one_device",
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
            Code::NewerPackage => "newer_package",
            Code::Busy => "busy",
            Code::InstallNotVerified => "install_not_verified",
            Code::OtherDriver => "other_driver",
            Code::FullInstallNeeded => "full_install_needed",
            Code::DriveProtected => "drive_protected",
            Code::DriveTooSmall => "drive_too_small",
            Code::DriveChanged => "drive_changed",
            Code::WriteFailed => "write_failed",
            Code::VerifyFailed => "verify_failed",
            Code::PreseedExists => "preseed_exists",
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
    /// A second hint, shown on a line of its own under the first.
    pub more: Option<String>,
    /// A placeholder in the hint (`{partition}`), and what goes there once
    /// the hint is translated.
    pub fill: Option<(&'static str, String)>,
    /// Nothing is wrong with the package: this installer is too old for it.
    pub newer_installer: bool,
}

impl EngineError {
    pub fn new(code: Code, message: impl Into<String>) -> Self {
        EngineError {
            code,
            message: message.into(),
            hint: None,
            more: None,
            fill: None,
            newer_installer: false,
        }
    }
    pub fn hint(mut self, hint: impl Into<String>) -> Self {
        self.hint = Some(hint.into());
        self
    }
    /// Adds a second hint, translated on its own.
    pub fn and_hint(mut self, hint: impl Into<String>) -> Self {
        self.more = Some(hint.into());
        self
    }
    /// Puts `value` where the hint says `placeholder`.
    pub fn fill(mut self, placeholder: &'static str, value: impl Into<String>) -> Self {
        self.fill = Some((placeholder, value.into()));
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

/// The hint of an `anyhow::Error` as the user reads it: translated, with
/// its placeholder filled in, and the second one, if any, on the next line.
pub fn shown_hint(err: &anyhow::Error) -> Option<String> {
    let e = err.chain().find_map(|c| c.downcast_ref::<EngineError>())?;
    let mut hint = crate::i18n::tr(e.hint.as_deref()?);
    if let Some((placeholder, value)) = &e.fill {
        hint = hint.replace(placeholder, value);
    }
    if let Some(more) = &e.more {
        hint = format!("{hint}\n{}", crate::i18n::tr(more));
    }
    Some(hint)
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
