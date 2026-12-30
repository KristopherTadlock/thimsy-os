// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Fan on a fake hwmon and thermal zone, with the fake clock: device.json's fan block (by hwmon name or path, the
//! thermal zone by type, the importer's sensor, curves, a bad curve left out), the curve arithmetic and its hysteresis,
//! each Fan Speed mode (auto to the kernel, off, max, cool's 2 s loop, auto's loop on a device without kernel control),
//! an unreadable temperature, the re-write after a wake, and a device without a fan.

use crate::core::NEVER;
use crate::core::module::{Services, SleepPhase};
use crate::modules::fan::*;
use crate::testing::{FakeServices, Rig};

const PWM: &str = "/sys/class/hwmon/hwmon1/pwm1";
const ENABLE: &str = "/sys/class/hwmon/hwmon1/pwm1_enable";
const TEMP: &str = "/sys/class/thermal/thermal_zone2/temp";

const DEVICE: &str = r#"{
  "id": "test-fan",
  "fan": {
    "hwmon": "pwmfan",
    "pwm": "pwm1",
    "auto_enable": 2,
    "min": 60,
    "max": 255,
    "thermal_zone": "soc-thermal",
    "curves": {"cool": [[40, 20], [60, 60], [80, 100]]}
  }
}"#;

/// A device with a fan, whose device.json is this.
fn device(json: &str) -> FakeServices {
    let s = FakeServices::new(json, "");
    s.write("/sys/class/hwmon/hwmon0/name", "cpu_thermal\n");
    s.write("/sys/class/hwmon/hwmon1/name", "pwmfan\n");
    s.write(PWM, "0\n");
    s.write(ENABLE, "2\n");
    s.write("/sys/class/thermal/thermal_zone0/type", "gpu-thermal\n");
    s.write("/sys/class/thermal/thermal_zone0/temp", "99000\n");
    s.write("/sys/class/thermal/thermal_zone2/type", "soc-thermal\n");
    s.write(TEMP, "45000\n");
    s
}

fn rig(json: &str) -> Rig {
    Rig::new(vec![make()], device(json))
}

fn config() -> Config {
    Config {
        min: 60,
        ..Config::default()
    }
}

const CURVE: &[Point] = &[(40, 20), (60, 60), (80, 100)];

#[test]
fn rules_percents_and_pwm() {
    let c = config();
    assert_eq!(pwm_for_percent(&c, 0), 0); // off, not the lowest running speed
    assert_eq!(pwm_for_percent(&c, 100), 255);
    assert_eq!(pwm_for_percent(&c, 30), 119); // 60 + 195 * 30 %
    assert_eq!(percent_at(CURVE, 30000), 20); // below the first point
    assert_eq!(percent_at(CURVE, 45000), 30);
    assert_eq!(percent_at(CURVE, 65000), 70);
    assert_eq!(percent_at(CURVE, 90000), 100); // above the last
    assert_eq!(percent_at(&[], 45000), 100);
}

#[test]
fn rules_a_fall_waits_three_degrees() {
    let c = config();
    assert_eq!(loop_pwm(&c, CURVE, 45000, None), 119);
    assert_eq!(loop_pwm(&c, CURVE, 65000, Some(119)), 197); // rising: at once
    assert_eq!(loop_pwm(&c, CURVE, 63000, Some(197)), 197); // 2 °C lower: held (66 °C's 200 is above)
    assert_eq!(loop_pwm(&c, CURVE, 58000, Some(197)), 181); // down to the curve at 61 °C
    assert_eq!(loop_pwm(&c, CURVE, 30000, Some(181)), 99);
}

#[test]
fn rules_parse_the_block() {
    let parse = |json: &str| {
        let s = device(json);
        parse_config(s.device(), s.sysfs())
    };
    let c = parse(DEVICE).expect("a fan");
    assert_eq!(c.pwm, PWM.as_bytes());
    assert_eq!(c.enable.as_deref(), Some(ENABLE.as_bytes())); // found beside the PWM
    assert_eq!(c.manual_enable, 1);
    assert_eq!(c.auto_enable, Some(2));
    assert_eq!(c.min, 60);
    assert_eq!(c.max, 255);
    assert_eq!(c.sensor, TEMP.as_bytes());
    assert_eq!(c.cool.expect("a curve").len(), 3);

    // By path, with the importer's sensor, a curve out of order left out.
    let c = parse(
        r#"{"thermal": {"sensor": "/sys/class/thermal/thermal_zone0/temp"},
            "fan": {"pwm": "/sys/class/hwmon/hwmon1/pwm1",
                    "curves": {"cool": [[50, 10], [40, 20]], "auto": [[30, 0], [90, 100]]}}}"#,
    )
    .expect("a fan");
    assert_eq!(c.pwm, PWM.as_bytes());
    assert_eq!(c.auto_enable, None);
    assert_eq!(c.sensor, b"/sys/class/thermal/thermal_zone0/temp");
    assert_eq!(c.cool, None);
    assert!(c.auto.is_some());

    // No usable fan.
    let importers = r#"{"fans": [{"type": "pwm", "path": "/sys/class/hwmon/hwmon1/pwm1"}]}"#;
    assert!(parse(importers).is_err()); // the importer's array is not the block
    let refused = parse(r#"{"fan": {"hwmon": "nope"}}"#);
    assert_eq!(refused, Err("no hwmon named nope".into()));
    assert!(parse(r#"{"fan": {"pwm": "/sys/class/hwmon/hwmon9/pwm1"}}"#).is_err());
    assert!(parse(r#"{"fan": {"pwm": "/etc/passwd"}}"#).is_err());
}

#[test]
fn each_mode() {
    let rig = rig(DEVICE);
    rig.start();
    assert!(rig.running("Fan"));
    // Auto (unset): the kernel's control; the session sets nothing else and keeps no timer.
    assert_eq!(rig.read(ENABLE), "2");
    assert_eq!(rig.read(PWM), "0\n");
    assert_eq!(rig.host.next_deadline(), NEVER);

    rig.set_key(MODE_KEY, "off");
    assert_eq!(rig.read(ENABLE), "1");
    assert_eq!(rig.read(PWM), "0");
    assert_eq!(rig.host.next_deadline(), NEVER);
    rig.set_key(MODE_KEY, "max");
    assert_eq!(rig.read(PWM), "255");
    assert_eq!(rig.host.next_deadline(), NEVER);

    // Cool: device.json's curve, every 2 s.
    rig.set_key(MODE_KEY, "cool");
    assert_eq!(rig.read(PWM), "119");
    assert_eq!(rig.host.next_deadline(), rig.clock.get() + INTERVAL);
    rig.write(TEMP, "65000\n");
    rig.advance(1000);
    assert_eq!(rig.read(PWM), "119"); // not yet
    rig.advance(1000);
    assert_eq!(rig.read(PWM), "197");
    rig.write(TEMP, "63000\n");
    rig.advance(2000);
    assert_eq!(rig.read(PWM), "197");
    rig.write(TEMP, "58000\n");
    rig.advance(2000);
    assert_eq!(rig.read(PWM), "181");

    // Back to auto: the kernel again, and the loop stops.
    rig.set_key(MODE_KEY, "auto");
    assert_eq!(rig.read(ENABLE), "2");
    assert_eq!(rig.host.next_deadline(), NEVER);
    // An unknown value is auto.
    rig.set_key(MODE_KEY, "turbo");
    assert_eq!(rig.read(ENABLE), "2");
}

#[test]
fn an_unreadable_temperature_runs_at_max() {
    let rig = rig(DEVICE);
    rig.set(MODE_KEY, "cool");
    rig.write(TEMP, "garbage\n");
    rig.start();
    assert_eq!(rig.read(PWM), "255");
    assert!(rig.logged("cannot read the temperature"));
    rig.write(TEMP, "45000\n");
    rig.advance(2000);
    assert_eq!(rig.read(PWM), "130"); // falling from max: the curve at 48 °C first
}

#[test]
fn auto_without_kernel_control_runs_the_loop() {
    let rig = rig(r#"{"fan": {"hwmon": "pwmfan", "min": 60, "thermal_zone": "soc-thermal"}}"#);
    rig.start();
    assert_eq!(rig.read(ENABLE), "1"); // the session drives it
    assert_eq!(rig.read(PWM), "0"); // the built-in auto curve is quiet at 45 °C
    assert_eq!(rig.host.next_deadline(), rig.clock.get() + INTERVAL);
    rig.write(TEMP, "65000\n");
    rig.advance(2000);
    assert_eq!(rig.read(PWM), "167"); // 55 % at 65 °C
}

#[test]
fn a_wake_writes_the_mode_again() {
    let rig = rig(DEVICE);
    rig.set(MODE_KEY, "max");
    rig.start();
    assert_eq!(rig.read(PWM), "255");
    rig.write(ENABLE, "0\n"); // the driver forgot in the suspend
    rig.write(PWM, "0\n");
    rig.sleep_steps(SleepPhase::PostWake);
    assert_eq!(rig.read(ENABLE), "1");
    assert_eq!(rig.read(PWM), "255");
}

#[test]
fn no_fan_no_work() {
    let rig = Rig::of(make(), r#"{"id": "no-fan"}"#);
    rig.start();
    assert!(rig.running("Fan"));
    assert!(rig.logged("no fan to drive"));
    rig.set_key(MODE_KEY, "max");
    rig.sleep_steps(SleepPhase::PostWake);
    assert_eq!(rig.host.next_deadline(), NEVER);
    assert!(!rig.exists(PWM));
}
