mod support;
use serde_json::Value;
use std::{
    fs,
    io::Write,
    os::unix::fs::{PermissionsExt, symlink},
    path::Path,
    process::{Command, Output, Stdio},
};
use tempfile::tempdir;

const BOARD: &str = "TB-X705F-SMOKE";
fn command(dir: &Path, args: &[&str]) -> Command {
    let mut c = Command::new(env!("CARGO_BIN_EXE_agenticos-update"));
    c.current_dir(dir).args(args);
    c
}
fn ok(r: Output) -> Vec<u8> {
    assert!(r.status.success(), "{}", String::from_utf8_lossy(&r.stderr));
    r.stdout
}
fn run(p: &Path, args: &[&str]) -> Vec<u8> {
    ok(command(p, args).output().unwrap())
}
fn fail(p: &Path, args: &[&str]) {
    assert!(!command(p, args).output().unwrap().status.success());
}
fn prepare(p: &Path) {
    run(p, &["keygen", "key"]);
    for (name, num, size) in [
        ("base", 1, 65536),
        ("one", 2, 8192),
        ("two", 3, 12288),
        ("three", 4, 16384),
    ] {
        fs::write(p.join(format!("{name}.img")), support::image(num, size)).unwrap();
        run(
            p,
            &[
                "pack",
                "key/release.pk8",
                BOARD,
                &num.to_string(),
                &format!("{name}.img"),
                &format!("{name}.aos"),
            ],
        );
    }
    run(
        p,
        &[
            "sandbox-init",
            "device",
            BOARD,
            "key/release.pub",
            "base.img",
        ],
    );
}
fn state(p: &Path) -> Value {
    serde_json::from_slice(&run(p, &["--sandbox", "device", "status"])).unwrap()
}
fn padded(p: &Path, name: &str) -> Vec<u8> {
    let mut b = fs::read(p.join(name)).unwrap();
    b.resize(65536, 0);
    b
}
#[test]
fn signed_updates_keep_last_confirmed_image() {
    let t = tempdir().unwrap();
    let p = t.path();
    prepare(p);
    let d = ["--sandbox", "device"];
    let original = padded(p, "base.img");
    let check = |want: Vec<u8>| assert_eq!(fs::read(p.join("device/boot.test")).unwrap(), want);
    for f in ["broken.aos", "short.aos"] {
        let mut b = fs::read(p.join("one.aos")).unwrap();
        if f == "short.aos" {
            b.truncate(b.len() - 11)
        } else {
            let i = b.len() - 1;
            b[i] ^= 1;
        }
        fs::write(p.join(f), b).unwrap();
        fail(p, &[d[0], d[1], "apply", f]);
        check(original.clone());
    }
    run(p, &["keygen", "other"]);
    fail(p, &["verify", "other/release.pub", BOARD, "one.aos"]);
    fail(p, &["verify", "key/release.pub", "TB-X705F", "one.aos"]);
    let mut c = command(p, &[d[0], d[1], "apply", "-"])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .spawn()
        .unwrap();
    c.stdin
        .take()
        .unwrap()
        .write_all(&fs::read(p.join("one.aos")).unwrap())
        .unwrap();
    assert!(c.wait().unwrap().success());
    check(padded(p, "one.img"));
    fail(p, &[d[0], d[1], "confirm", "9"]);
    run(p, &[d[0], d[1], "confirm", "2"]);
    fail(p, &[d[0], d[1], "apply", "base.aos"]);
    run(p, &[d[0], d[1], "apply", "two.aos"]);
    run(p, &[d[0], d[1], "apply", "three.aos"]);
    check(padded(p, "three.img"));
    run(p, &[d[0], d[1], "rollback"]);
    check(padded(p, "one.img"));
    assert_eq!(state(p)["current"], 2);
    fail(p, &[d[0], d[1], "apply", "three.aos"]);
}
#[test]
fn power_loss_and_damaged_backup() {
    let t = tempdir().unwrap();
    let p = t.path();
    prepare(p);
    let cmd = |arg: &str| run(p, &["--sandbox", "device", arg]);
    run(p, &["--sandbox", "device", "apply", "one.aos"]);
    let mut s = state(p);
    let backup = p.join(format!(
        "device/state/backup-{}.img",
        s["previous"]["digest"].as_str().unwrap()
    ));
    let base = fs::read(&backup).unwrap();
    for phase in ["Writing", "Restoring"] {
        s["pending"]["phase"] = phase.into();
        fs::write(
            p.join("device/state/state.json"),
            serde_json::to_vec(&s).unwrap(),
        )
        .unwrap();
        fs::write(p.join("device/boot.test"), vec![0xfe; 65536]).unwrap();
        fs::write(&backup, vec![0x55; 65536]).unwrap();
        fail(p, &["--sandbox", "device", "recover"]);
        assert_eq!(
            fs::read(p.join("device/boot.test")).unwrap(),
            vec![0xfe; 65536]
        );
        fs::write(&backup, &base).unwrap();
        cmd("recover");
        cmd("recover");
        assert_eq!(fs::read(p.join("device/boot.test")).unwrap(), base);
    }
    fs::remove_file(p.join("device/boot.test")).unwrap();
    symlink(p.join("base.img"), p.join("device/boot.test")).unwrap();
    fail(p, &["--sandbox", "device", "status"]);
}
#[test]
fn reconcile_linux_boot_after_usb_rescue() {
    let t = tempdir().unwrap();
    let p = t.path();
    prepare(p);
    let do_it = |args: &[&str]| {
        let mut cmd = command(p, &["--sandbox", "device"]);
        ok(cmd.args(args).output().unwrap());
    };
    fs::remove_file(p.join("device/state/state.json")).unwrap();
    fail(p, &["--sandbox", "device", "apply", "two.aos"]);
    do_it(&["adopt", "base.aos"]);
    do_it(&["apply", "two.aos"]);
    do_it(&["confirm", "3"]);
    let rescue = padded(p, "base.img");
    fs::write(p.join("device/boot.test"), &rescue).unwrap();
    fail(p, &["--sandbox", "device", "apply", "three.aos"]);
    fail(p, &["--sandbox", "device", "adopt", "two.aos"]);
    do_it(&["adopt", "base.aos"]);
    assert_eq!(state(p)["highest_seen"], 3);
    assert_eq!(state(p)["current"], 1);
    assert_eq!(fs::read(p.join("device/boot.test")).unwrap(), rescue);
    fail(p, &["--sandbox", "device", "apply", "two.aos"]);
    do_it(&["apply", "three.aos"]);
    do_it(&["rollback"]);
    assert_eq!(fs::read(p.join("device/boot.test")).unwrap(), rescue);
}
#[test]
fn independent_fastboot_uses_paired_board_and_boot_only() {
    let t = tempdir().unwrap();
    let p = t.path();
    prepare(p);
    let board = serde_json::json!({"board":BOARD,"android_device":"X705F","fastboot_product":"msm8953","boot_device":"/dev/block/bootdevice/by-name/boot","boot_bytes":65536,"state_mount":"/cache"});
    fs::write(p.join("board.json"), board.to_string()).unwrap();
    for (name, text) in [
        (
            "fake-adb",
            "#!/bin/sh\ncase \"$*\" in\n'-d shell getprop ro.product.device') echo X705F;;\n'-d shell readlink -f /dev/block/bootdevice/by-name/boot') echo /dev/block/mmcblk0p21;;\n'-d shell cat /sys/class/block/mmcblk0p21/../device/cid') echo 0123456789abcdef0123456789abcdef;;\n'-d get-devpath') echo usb:port1;;\n'-d shell getprop sys.boot_completed') echo 1;;\n'-d reboot bootloader') exit 0;;\n*) exit 1;;\nesac\n",
        ),
        (
            "fake-fb",
            "#!/bin/sh\ncase \"$*\" in\n'devices -l') echo 'different-serial fastboot usb:port1';;\n'-s different-serial getvar product') echo \"product: ${FAKE_PRODUCT:-msm8953}\" >&2;;\n'-s different-serial getvar unlocked') echo 'unlocked: yes' >&2;;\n'-s different-serial getvar partition-size:boot') echo 'partition-size:boot: 0x10000' >&2;;\n'-s different-serial reboot') echo reboot >> operations;;\n'-s different-serial flash boot '*) test -z \"$FAIL_WRITE\" || exit 7; cp \"$5\" fake-boot; echo boot >> operations;;\n*) exit 1;;\nesac\n",
        ),
    ] {
        let f = p.join(name);
        fs::write(&f, text).unwrap();
        fs::set_permissions(f, fs::Permissions::from_mode(0o755)).unwrap();
    }
    let cli = |a: &[&str]| {
        let mut c = command(p, a);
        c.env("ADB", p.join("fake-adb"))
            .env("FASTBOOT", p.join("fake-fb"));
        c
    };
    ok(cli(&["bind-linux", "board.json", "storage.id"])
        .output()
        .unwrap());
    let id = fs::read_to_string(p.join("storage.id")).unwrap();
    assert_eq!(id.trim().len(), 64);
    assert!(!id.contains("0123456789abcdef"));
    ok(cli(&["usb-pair", "board.json", "key/release.pub", "kit"])
        .output()
        .unwrap());
    assert!(
        !cli(&["usb-restore", "kit"])
            .output()
            .unwrap()
            .status
            .success()
    );
    ok(cli(&["usb-baseline", "kit", "base.aos"]).output().unwrap());
    assert!(
        !cli(&["usb-baseline", "kit", "two.aos"])
            .output()
            .unwrap()
            .status
            .success()
    );
    fs::write(p.join("operations"), "").unwrap();
    assert!(
        !cli(&["usb-update", "kit", "two.aos"])
            .env("FAKE_PRODUCT", "wrong")
            .output()
            .unwrap()
            .status
            .success()
    );
    assert!(
        !cli(&["usb-update", "kit", "two.aos"])
            .env("FAIL_WRITE", "1")
            .output()
            .unwrap()
            .status
            .success()
    );
    assert_eq!(fs::read_to_string(p.join("operations")).unwrap(), "");
    ok(cli(&["usb-update", "kit", "two.aos"]).output().unwrap());
    assert_eq!(fs::read(p.join("fake-boot")).unwrap(), padded(p, "two.img"));
    assert!(
        !cli(&["usb-update", "kit", "one.aos"])
            .output()
            .unwrap()
            .status
            .success()
    );
    ok(cli(&["usb-restore", "kit"]).output().unwrap());
    assert_eq!(
        fs::read(p.join("fake-boot")).unwrap(),
        fs::read(p.join("base.img")).unwrap()
    );
    assert_eq!(
        fs::read_to_string(p.join("operations")).unwrap(),
        "boot\nreboot\nboot\nreboot\n"
    );
}
