use agenticos::monitor::accounts::{self, GroupId, Query, Report};
use anyhow::{Result, bail};
use std::io::{self, Write};

const USAGE: &str = "用法  agenticos-monitor accounts [users|groups|user 帳號|group 群組] [--json]";

fn shorten(text: &str) -> (&str, &str) {
    if text.len() <= 119 {
        return (text, "");
    }
    let mut end = 119 - '…'.len_utf8();
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    (&text[..end], "…")
}

fn row(out: &mut impl Write, ui: bool, label: &str, value: &str) -> Result<()> {
    if ui {
        let (value, suffix) = shorten(value);
        // 顯示欄位有長度上限，名稱欄仍保留可直接查詢的完整帳號或群組。
        writeln!(out, "M\taccount\t{label}\t{value}{suffix}\t")?;
    } else {
        writeln!(out, "{label}\t{value}")?;
    }
    Ok(())
}

fn group_row(out: &mut impl Write, ui: bool, field: &str, group: &GroupId) -> Result<()> {
    row(out, ui, field, &format!("{} ({})", group.name, group.gid))
}

pub(super) fn print(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|arg| arg == "--json");
    let ui = args.last().is_some_and(|arg| arg == "--ui-events");
    let query = match &args[..args.len() - usize::from(json || ui)] {
        [] => Query::Users,
        [mode] => Query::new(mode, None)?,
        [mode, name] => Query::new(mode, Some(name))?,
        _ => bail!("{USAGE}"),
    };
    let mut out = io::stdout().lock();
    if ui {
        writeln!(out, "BEGIN\taccounts")?;
        out.flush()?;
    }
    let report = accounts::read(query)?;
    if json {
        serde_json::to_writer(&mut out, &report)?;
        writeln!(out)?;
        return Ok(());
    }
    let limited = match report {
        Report::Users(users) => {
            if !ui {
                writeln!(out, "NAME\tUID")?;
            }
            for identity in &users.items {
                row(&mut out, ui, &identity.name, &identity.uid.to_string())?;
            }
            users.limited()
        }
        Report::Groups(groups) => {
            if !ui {
                writeln!(out, "NAME\tGID")?;
            }
            for identity in &groups.items {
                row(&mut out, ui, &identity.name, &identity.gid.to_string())?;
            }
            groups.limited()
        }
        Report::User(user) => {
            row(&mut out, ui, "uid", &user.identity.uid.to_string())?;
            row(&mut out, ui, "gid", &user.identity.gid.to_string())?;
            row(&mut out, ui, "home", &user.home)?;
            row(&mut out, ui, "shell", &user.shell)?;
            for group in &user.primary_groups.items {
                group_row(&mut out, ui, "primary_group", group)?;
            }
            for group in &user.supplementary_groups.items {
                group_row(&mut out, ui, "supplementary_group", group)?;
            }
            user.primary_groups.limited() || user.supplementary_groups.limited()
        }
        Report::Group(group) => {
            row(&mut out, ui, "gid", &group.identity.gid.to_string())?;
            if group.primary_members.total + group.supplementary_members.total == 0 {
                row(&mut out, ui, "no_members", "")?;
            }
            for name in &group.primary_members.items {
                row(&mut out, ui, "primary_member", name)?;
            }
            for name in &group.supplementary_members.items {
                row(&mut out, ui, "supplementary_member", name)?;
            }
            group.primary_members.limited() || group.supplementary_members.limited()
        }
    };
    if ui {
        if limited {
            writeln!(out, "LIMIT")?;
        }
        writeln!(out, "END")?;
    } else if limited {
        eprintln!("部分項目未列出，可查詢單一使用者或群組，或以 --json 查看總筆數。");
    }
    out.flush()?;
    Ok(())
}
