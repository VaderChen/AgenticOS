//! 逐核補上 sysfs 未提供的型號、硬體修訂及微碼版號。
use super::Device;
use std::{collections::BTreeMap, io::BufRead};

#[derive(Default)]
struct Cpu {
    model: String,
    implementer: Option<u32>,
    part: Option<u32>,
    variant: Option<u32>,
    revision: Option<u32>,
    stepping: Option<u32>,
    microcode: String,
}

fn number(value: &str) -> Option<u32> {
    if let Some(hex) = value.strip_prefix("0x") {
        u32::from_str_radix(hex, 16).ok()
    } else {
        value.parse().ok()
    }
}

impl Cpu {
    fn apply(&self, device: &mut Device) {
        if device.name == device.id || device.name.starts_with("cpu:") {
            if !self.model.is_empty() {
                device.name.clone_from(&self.model);
            } else if let (Some(implementer), Some(part)) = (self.implementer, self.part) {
                device.name = format!("ARM implementer {implementer:#04x}, part {part:#05x}");
            }
        }
        if device.hardware_version.is_empty() {
            device.hardware_version = match (self.variant, self.revision, self.stepping) {
                (Some(variant), Some(revision), _) => format!("r{variant}p{revision}"),
                (_, Some(revision), _) => format!("revision {revision}"),
                (_, _, Some(stepping)) => format!("stepping {stepping}"),
                _ => String::new(),
            };
        }
        if device.firmware_version.is_empty() {
            device.firmware_version.clone_from(&self.microcode);
        }
    }
}

pub(super) fn supplement(rows: &mut [Device], mut input: impl BufRead) {
    let mut nodes: BTreeMap<usize, &mut Device> = rows
        .iter_mut()
        .filter(|row| row.bus == "cpu")
        .filter_map(|row| Some((row.id.strip_prefix("cpu")?.parse().ok()?, row)))
        .collect();
    let mut current = None;
    let mut cpu = Cpu::default();
    let mut line = String::new();
    loop {
        line.clear();
        let Ok(count) = input.read_line(&mut line) else {
            break;
        };
        let field = line.split_once(':').map(|(k, v)| (k.trim(), v.trim()));
        // 核心可能省略段落空行。以 processor 欄位分段，避免將上個核心的資料套到下一顆。
        if count == 0 || matches!(field, Some(("processor", _))) {
            if let Some(device) = current.take() {
                cpu.apply(device);
            }
            if count == 0 {
                break;
            }
            cpu = Cpu::default();
            current = field.and_then(|(_, id)| nodes.remove(&id.parse::<usize>().ok()?));
        } else if current.is_some()
            && let Some((key, value)) = field
        {
            match key {
                "model name" => {
                    cpu.model = super::clean_string(value.as_bytes()).unwrap_or_default()
                }
                "CPU implementer" => cpu.implementer = number(value),
                "CPU part" => cpu.part = number(value),
                "CPU variant" => cpu.variant = number(value),
                "CPU revision" => cpu.revision = number(value),
                "stepping" => cpu.stepping = number(value),
                "microcode" if number(value).is_some() => cpu.microcode = value.to_owned(),
                _ => {}
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn device(n: usize) -> Device {
        let id = format!("cpu{n}");
        Device {
            bus: "cpu".into(),
            graphics_adapter: false,
            name: id.clone(),
            id,
            hardware_version: String::new(),
            firmware_version: String::new(),
            driver: String::new(),
            driver_version: String::new(),
        }
    }

    #[test]
    fn arm_records_follow_processor_ids_and_preserve_sysfs() {
        let mut rows = [device(0), device(1), device(3)];
        rows[2].name = "sysfs model".into();
        rows[2].hardware_version = "MIDR 0x412fd052".into();
        let input = b"processor: 3\nCPU variant: 0x2\nCPU revision: 2\nCPU part: 0xd05\nCPU implementer: 0x41\nprocessor: 0\nCPU implementer: 0x41\nCPU part: 0xd03\nCPU variant: 0x0\nCPU revision: 4\nSerial: invisible\n";
        supplement(&mut rows, input.as_slice());
        assert_eq!(rows[0].name, "ARM implementer 0x41, part 0xd03");
        assert_eq!(rows[0].hardware_version, "r0p4");
        assert_eq!(rows[1].name, "cpu1");
        assert!(rows[1].hardware_version.is_empty());
        assert_eq!(rows[2].name, "sysfs model");
        assert_eq!(rows[2].hardware_version, "MIDR 0x412fd052");
    }

    #[test]
    fn x64_uses_model_and_stepping_and_prefers_sysfs_microcode() {
        let mut rows = [device(0), device(1)];
        rows[0].name = "cpu:type:x86,ven0000".into();
        rows[1].firmware_version = "0x86".into();
        let input = b"processor: 0\nmodel name: Test   CPU\nstepping: 8\nmicrocode: 0x85\n\nprocessor: 1\nstepping: junk\nmicrocode: 0x77";
        supplement(&mut rows, input.as_slice());
        assert_eq!(rows[0].name, "Test CPU");
        assert_eq!(rows[0].hardware_version, "stepping 8");
        assert_eq!(rows[0].firmware_version, "0x85");
        assert_eq!(rows[1].name, "cpu1");
        assert!(rows[1].hardware_version.is_empty());
        assert_eq!(rows[1].firmware_version, "0x86");
    }
}
