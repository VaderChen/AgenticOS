use super::Device;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};

const PAGE_SIZE: usize = 24;

/// 同一個回答內的續頁沿用一次掃描，避免熱插拔讓項目跳頁。
#[derive(Default)]
pub(crate) struct Pages {
    filter: Option<String>,
    rows: Vec<Device>,
}

impl Pages {
    pub(crate) fn query(
        &mut self,
        filter: &str,
        page: &str,
        collect: impl FnOnce() -> Result<Vec<Device>>,
    ) -> Result<Value> {
        let page = match page.trim() {
            "" => 1,
            text => text.parse::<usize>().context("invalid_hardware_page")?,
        };
        ensure!(page > 0, "invalid_hardware_page");
        let start = (page - 1)
            .checked_mul(PAGE_SIZE)
            .context("invalid_hardware_page")?;
        let filter = filter.trim().to_lowercase();
        if page == 1 || self.filter.as_ref() != Some(&filter) {
            *self = Self::default();
            let mut rows = collect()?;
            if !filter.is_empty() {
                rows.retain(|d| {
                    [
                        &d.bus,
                        &d.id,
                        &d.name,
                        &d.hardware_version,
                        &d.firmware_version,
                        &d.driver,
                        &d.driver_version,
                    ]
                    .iter()
                    .any(|field| field.to_lowercase().contains(&filter))
                });
            }
            self.rows = rows;
            self.filter = Some(filter);
        }
        let total = self.rows.len();
        let end = start.saturating_add(PAGE_SIZE).min(total);
        Ok(json!({
            "page": page, "total": total, "next_page": (end < total).then(|| page + 1),
            "devices": &self.rows[start.min(total)..end],
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use anyhow::bail;

    #[test]
    fn later_pages_use_one_scan_and_refresh_discards_stale_results() -> Result<()> {
        let devices = |count: usize| {
            Ok((0..count)
                .map(|i| Device {
                    bus: "usb".into(),
                    id: i.to_string(),
                    name: String::new(),
                    hardware_version: String::new(),
                    firmware_version: String::new(),
                    driver: String::new(),
                    driver_version: String::new(),
                })
                .collect())
        };
        let mut pages = Pages::default();
        let first = pages.query("USB", "", || devices(25))?;
        assert_eq!(first["next_page"], 2);
        let second = pages.query(" usb ", "2", || panic!("續頁重複掃描"))?;
        assert_eq!(second["devices"][0]["id"], "24");
        assert!(second["next_page"].is_null());
        assert_eq!(
            pages.query("usb", "3", || panic!("空頁重複掃描"))?["devices"],
            json!([])
        );
        assert!(
            pages
                .query("usb", "0", || panic!("錯誤頁碼啟動掃描"))
                .is_err()
        );
        assert_eq!(pages.query("pci", "2", || devices(25))?["total"], 0);
        assert_eq!(pages.query("usb", "1", || devices(1))?["total"], 1);
        assert!(pages.query("usb", "1", || bail!("裝置已離線")).is_err());
        assert_eq!(pages.query("usb", "2", || devices(26))?["total"], 26);
        Ok(())
    }
}
