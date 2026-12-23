//! BaseAdapter 的資料列由 APK 產生。ListView 與一般檢視共用掛接及繪圖路徑。
use super::*;

const BASE: &str = "Landroid/widget/BaseAdapter;";

#[derive(Default)]
pub(super) struct Lists {
    dirty: std::collections::HashSet<u32>,
    listeners: HashMap<u32, [u32; 2]>,
    rows: HashMap<u32, (u32, u32, u64)>,
}

impl App {
    pub(super) fn set_item_listener(&mut self, list: u32, listener: u32, long: bool) {
        self.lists.listeners.entry(list).or_default()[long as usize] = listener;
    }
    pub(super) fn notify_adapter(&mut self, adapter: u32) {
        for (id, v) in self.objects.iter().enumerate() {
            if v.adapter == adapter {
                self.lists.dirty.insert(id as u32);
            }
        }
        self.invalidate_frame();
    }
    pub(super) fn set_adapter(&mut self, list: u32, adapter: u32) -> Result<()> {
        let data = if adapter != 0 && self.is_type(adapter, "Landroid/widget/ArrayAdapter;")? {
            self.obj(adapter)?.listener
        } else {
            0
        };
        self.obj_mut(list)?.listener = data;
        let v = self.view_mut(list)?;
        v.adapter = adapter;

        let previous = std::mem::take(&mut v.children);
        for id in previous {
            self.lists.rows.remove(&id);
        }
        if data == 0 && adapter != 0 {
            self.lists.dirty.insert(list);
        }
        self.invalidate_frame();
        Ok(())
    }
    pub(super) fn refresh_rows(&mut self, list: u32) -> Result<()> {
        if !self.lists.dirty.remove(&list) {
            return Ok(());
        }
        let v = self.obj(list)?;
        if v.adapter == 0 || v.listener != 0 {
            return Ok(());
        }
        let adapter = v.adapter;
        let previous = v.children.clone();
        let count = self.invoke(&Member::new(BASE, "getCount", "()I"), &[adapter], 0x6e)? as i32;
        ensure!(count >= 0, "清單長度錯誤");
        let mut rows = vec![];
        // 桌面預覽最多佈置八列，不將整份資料查詢展開成檢視樹。
        for i in 0..(count as u32).min(8) {
            let convert = previous.get(i as usize).copied().unwrap_or(0);
            let row = self.invoke(
                &Member::new(
                    BASE,
                    "getView",
                    "(ILandroid/view/View;Landroid/view/ViewGroup;)Landroid/view/View;",
                ),
                &[adapter, i, convert, list],
                0x6e,
            )? as u32;
            self.obj(row)?;
            ensure!(row != list && !rows.contains(&row), "清單重複使用同一列");
            let key = self.invoke(&Member::new(BASE, "getItemId", "(I)J"), &[adapter, i], 0x6e)?;
            let enabled =
                self.invoke(&Member::new(BASE, "isEnabled", "(I)Z"), &[adapter, i], 0x6e)? != 0;
            if enabled {
                self.lists.rows.insert(row, (list, i, key));
            } else {
                self.lists.rows.remove(&row);
            }
            rows.push(row);
        }
        for id in previous {
            if !rows.contains(&id) {
                self.lists.rows.remove(&id);
            }
        }
        self.view_mut(list)?.children = rows;
        Ok(())
    }

    pub(super) fn item_listener(&self, row: u32, long: bool) -> u32 {
        self.lists
            .rows
            .get(&row)
            .and_then(|(list, _, _)| self.lists.listeners.get(list))
            .map_or(0, |v| v[long as usize])
    }

    pub(super) fn item_event(&mut self, row: u32, long: bool) -> Result<bool> {
        let listener = self.item_listener(row, long);
        if listener == 0 {
            return Ok(false);
        }
        let (list, index, key) = self.lists.rows[&row];
        let op = if long {
            Member::new(
                "Landroid/widget/AdapterView$OnItemLongClickListener;",
                "onItemLongClick",
                "(Landroid/widget/AdapterView;Landroid/view/View;IJ)Z",
            )
        } else {
            Member::new(
                "Landroid/widget/AdapterView$OnItemClickListener;",
                "onItemClick",
                "(Landroid/widget/AdapterView;Landroid/view/View;IJ)V",
            )
        };
        let result = self.invoke(
            &op,
            &[listener, list, row, index, key as u32, (key >> 32) as u32],
            0x72,
        )?;
        Ok(!long || result != 0)
    }
}
