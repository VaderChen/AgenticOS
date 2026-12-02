//! 平台無關的桌面會話。裝置 ID 只在後端解讀，名稱及提示不會成為控制指令。
#![cfg_attr(not(target_os = "linux"), allow(dead_code))]

#[derive(Default, Debug, PartialEq)]
pub struct Adapter {
    pub name: String,
    pub powered: bool,
    pub discovering: bool,
}
#[derive(Clone, Debug, PartialEq)]
pub struct Device {
    pub id: String,
    pub name: String,
    pub paired: bool,
    pub connected: bool,
    pub trusted: bool,
    pub icon: &'static str,
}
#[derive(Default, Debug, PartialEq)]
pub struct Snapshot {
    pub adapter: Option<Adapter>,
    pub devices: Vec<Device>,
}
fn field(s: &str) -> String {
    s.chars()
        .take(256)
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect()
}
impl Snapshot {
    pub fn emit_adapter(&self) {
        if let Some(a) = &self.adapter {
            println!(
                "adapter\t1\t{}\t{}\t{}",
                u8::from(a.powered),
                u8::from(a.discovering),
                field(&a.name)
            );
        } else {
            println!("adapter\t0\t0\t0\t");
        }
    }
    pub fn emit(&self) {
        println!("begin");
        self.emit_adapter();
        for d in &self.devices {
            d.emit("device");
        }
        println!("end");
    }
}
impl Device {
    pub fn emit(&self, event: &str) {
        println!(
            "{event}\t{}\t{}\t{}\t{}\t{}\t{}",
            field(&self.id),
            u8::from(self.paired),
            u8::from(self.connected),
            u8::from(self.trusted),
            self.icon,
            field(&self.name)
        );
    }
}
pub fn removed(id: &str) {
    println!("remove\t{}", field(id));
}
pub fn result(verb: &str, outcome: Result<(), &str>) {
    match outcome {
        Ok(()) => println!("result\t{}\tok\t", field(verb)),
        Err(err) => println!("result\t{}\terror\t{}", field(verb), field(err)),
    }
}
pub fn prompt(token: u32, kind: &str, target: &str, value: &str) {
    println!(
        "prompt\t{token}\t{kind}\t{}\t{}",
        field(target),
        field(value)
    );
}

pub enum Action<'a> {
    Watch,
    Refresh,
    Scan(bool),
    Power(bool),
    Pair(&'a str),
    Connect(&'a str),
    Disconnect(&'a str),
    Forget(&'a str),
    Reply {
        token: u32,
        accept: bool,
        value: &'a str,
    },
}
impl<'a> Action<'a> {
    pub fn parse(line: &'a str) -> Option<Self> {
        let args: Vec<_> = line.split('\t').collect();
        Some(match args.as_slice() {
            ["watch"] => Self::Watch,
            ["refresh"] => Self::Refresh,
            ["scan"] => Self::Scan(true),
            ["stop"] => Self::Scan(false),
            ["power", "on"] => Self::Power(true),
            ["power", "off"] => Self::Power(false),
            ["pair", id] if !id.is_empty() => Self::Pair(id),
            ["connect", id] if !id.is_empty() => Self::Connect(id),
            ["disconnect", id] if !id.is_empty() => Self::Disconnect(id),
            ["forget", id] if !id.is_empty() => Self::Forget(id),
            ["reply", token, "reject"] => Self::Reply {
                token: token.parse().ok()?,
                accept: false,
                value: "",
            },
            ["reply", token, "accept"] | ["reply", token, "accept", ""] => Self::Reply {
                token: token.parse().ok()?,
                accept: true,
                value: "",
            },
            ["reply", token, "accept", value]
                if value.len() <= 16 && !value.chars().any(char::is_control) =>
            {
                Self::Reply {
                    token: token.parse().ok()?,
                    accept: true,
                    value,
                }
            }
            _ => return None,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn untrusted_labels_remain_one_field() {
        assert_eq!(field("Pad\tX\nend\r"), "Pad X end ");
        assert!(matches!(
            Action::parse("reply\t5\taccept\t012345"),
            Some(Action::Reply {
                value: "012345",
                ..
            })
        ));
        assert!(Action::parse("reply\t5\treject\tother").is_none());
        assert!(Action::parse("forget\t").is_none());
    }
}
