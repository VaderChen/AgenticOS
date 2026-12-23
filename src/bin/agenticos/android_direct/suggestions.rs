//! 近期查詢交由本套件自己的 ContentProvider 儲存。未提供跨套件寫入權限。
use super::*;

pub(super) const TYPE: &str = "Landroid/provider/SearchRecentSuggestions;";
pub(super) const INSERT: &str =
    "(Landroid/net/Uri;Landroid/content/ContentValues;)Landroid/net/Uri;";
pub(super) const DELETE: &str = "(Landroid/net/Uri;Ljava/lang/String;[Ljava/lang/String;)I";

impl App {
    pub(super) fn recent_suggestions(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), args) {
            (
                "<init>",
                "(Landroid/content/Context;Ljava/lang/String;I)V",
                [id, ctx, authority, mode],
            ) => {
                if *authority == 0 || self.obj(*authority)?.text.is_empty() || mode & 1 == 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "近期搜尋需要提供者及查詢模式",
                    );
                }
                let url = format!("content://{}/suggestions", self.obj(*authority)?.text);
                let uri = self.named(settings::URI, &url)?;
                let obj = self.obj_mut(*id)?;
                obj.base_context = *ctx;
                obj.listener = uri;
                obj.scalar = u64::from(*mode);
            }
            ("saveRecentQuery", "(Ljava/lang/String;Ljava/lang/String;)V", [id, query, line]) => {
                if *query == 0 || self.obj(*query)?.text.is_empty() {
                    return Ok(0);
                }
                if self.obj(*id)?.scalar & 2 == 0 && *line != 0 && !self.obj(*line)?.text.is_empty()
                {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "單行搜尋不可指定第二行",
                    );
                }
                self.enqueue_main(concurrent::Task::Suggestion(*id, *query, *line), 0, false)?;
            }
            ("clearHistory", "()V", [id]) => self.write_suggestion(*id, 0, 0)?,
            ("truncateHistory", "(Landroid/content/ContentResolver;I)V", [id, resolver, n]) => {
                if (*n as i32) < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "筆數不可為負數");
                }
                ensure!(*resolver == self.resolver, "需要工作階段的解析器");
                self.limit_suggestions(self.obj(*id)?.listener, *n)?;
            }
            _ => bail!("尚未支援近期查詢介面 {}{}", m.name, m.sig),
        }
        Ok(0)
    }

    fn suggestion_change(&mut self, uri: u32, name: &str, sig: &str, value: u32) -> Result<()> {
        let op = (|| -> Result<()> {
            let id = self.provider_client(uri, true, false)?;
            if id == 0 {
                return Ok(());
            }
            let args = [id, uri, value, 0];
            let n = if sig == INSERT { 3 } else { 4 };
            let result = self.content_provider_api(
                &Member::new(content_provider::CLIENT, name, sig),
                &args[..n],
            );
            self.content_provider_api(
                &Member::new(content_provider::CLIENT, "close", "()V"),
                &[id],
            )?;
            result?;
            Ok(())
        })();
        // 搜尋紀錄是選用功能。只有提供者拋出的 Java RuntimeException 可在此處理。
        if let Err(error) = &op
            && let Some(ex) = exceptions::thrown_id(error)
            && self.is_type(ex, "Ljava/lang/RuntimeException;")?
        {
            return Ok(());
        }
        op
    }

    fn limit_suggestions(&mut self, uri: u32, n: u32) -> Result<()> {
        let selection = if n == 0 {
            0
        } else {
            self.string(&format!(
                "_id IN (SELECT _id FROM suggestions ORDER BY date DESC LIMIT -1 OFFSET {n})"
            ))?
        };
        self.suggestion_change(uri, "delete", DELETE, selection)
    }

    pub(super) fn write_suggestion(&mut self, id: u32, query: u32, line: u32) -> Result<()> {
        let uri = self.obj(id)?.listener;
        if query == 0 {
            return self.limit_suggestions(uri, 0);
        }
        let time = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)?
            .as_millis() as u64;
        let date = self.box_result("J", time)?;
        let values = self.named("Landroid/content/ContentValues;", "")?;
        for (k, v) in [
            ("display1", query),
            ("display2", line),
            ("query", query),
            ("date", date),
        ] {
            if k == "display2" && self.obj(id)?.scalar & 2 == 0 {
                continue;
            }
            let key = self.string(k)?;
            self.charge(8)?;
            self.obj_mut(values)?.items.extend([key, v]);
        }
        self.suggestion_change(uri, "insert", INSERT, values)?;
        self.limit_suggestions(uri, 250)
    }
}
