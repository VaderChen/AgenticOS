//! Android 的資料庫名稱僅用作目前應用程式內的索引，永不解析成主機路徑。
use super::*;
use rusqlite::{
    Connection,
    config::DbConfig,
    hooks::{AuthAction, AuthContext, Authorization},
    limits::Limit::*,
    params_from_iter,
    types::Value as Cell,
};

const PARAMS: &str = "Landroid/database/sqlite/SQLiteDatabase$OpenParams;";
const BUILDER: &str = "Landroid/database/sqlite/SQLiteDatabase$OpenParams$Builder;";
const HELPER: &str = "Landroid/database/sqlite/SQLiteOpenHelper;";
const DATABASE: &str = "Landroid/database/sqlite/SQLiteDatabase;";
const MATRIX: &str = "Landroid/database/MatrixCursor;";
const CURSOR: &str = "Landroid/database/sqlite/SQLiteCursor;";
const VALUES: &str = "Landroid/content/ContentValues;";
const SQL_ERROR: &str = "Landroid/database/sqlite/SQLiteException;";
const STATE: &str = "Ljava/lang/IllegalStateException;";
const ARG: &str = "Ljava/lang/IllegalArgumentException;";
const MAX_BYTES: usize = 4 * 1024 * 1024;
const MAX_FIELDS: usize = 128;
// 保留原工作階段的頁數總額，分配給背景服務使用的多個小資料庫。
const MAX_DATABASES: usize = 16;
const MAIN_PAGES: usize = 8192 / MAX_DATABASES;
const TEMP_PAGES: usize = 2048 / MAX_DATABASES;

const QUERY_BUILDER: &str = "Landroid/database/sqlite/SQLiteQueryBuilder;";
const UTILS: &str = "Landroid/database/DatabaseUtils;";
pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        HELPER
            | DATABASE
            | CURSOR
            | MATRIX
            | VALUES
            | QUERY
            | STATEMENT
            | PARAMS
            | BUILDER
            | QUERY_BUILDER
            | UTILS
    ) && !matches!(
        m.name.as_str(),
        "getClass" | "hashCode" | "equals" | "toString"
    )
}

#[derive(Default)]
pub(super) struct Storage {
    helpers: HashMap<u32, Helper>,
    // 關閉後仍可重新開啟具名資料庫。舊物件編號不可取得新的連線。
    named: HashMap<String, usize>,
    modes: HashMap<usize, u32>,
    stores: Vec<Option<Store>>,
    handles: HashMap<u32, usize>,
    cursors: HashMap<u32, Cursor>,
    programs: HashMap<u32, Program>,
}

struct Helper {
    context: u32,
    name: Option<String>,
    version: i32,
    current: u32,
    opening: bool,
    error_handler: u32,
}

struct Cursor {
    names: Vec<String>,
    rows: Vec<Vec<Cell>>,
    pos: i32,
}

#[derive(Default)]
struct Transaction {
    success: bool,
    child_failed: bool,
    listener: u32,
    notifying: bool,
}
struct Store {
    db: Connection,
    transaction: Vec<Transaction>,
    temporary: bool,
}

// 不允許 SQL 改變暫存位置、掛接外部檔案、載入擴充或修改執行限制。
fn authorize(ctx: AuthContext<'_>) -> Authorization {
    use AuthAction::*;
    match ctx.action {
        Pragma {
            pragma_name,
            pragma_value: Some(mode),
        } if pragma_name.eq_ignore_ascii_case("temp_store")
            && (mode.eq_ignore_ascii_case("MEMORY") || mode == "2") =>
        {
            Authorization::Allow
        }
        Pragma { pragma_name, .. }
            if matches!(
                pragma_name.to_ascii_lowercase().as_str(),
                "user_version"
                    | "recursive_triggers"
                    | "pragma_list"
                    | "table_info"
                    | "index_list"
                    | "index_info"
                    | "index_xinfo"
                    | "query_only"
                    | "foreign_keys"
                    | "foreign_key_list"
            ) =>
        {
            Authorization::Allow
        }
        Function { function_name } if function_name.eq_ignore_ascii_case("load_extension") => {
            Authorization::Deny
        }
        Attach { .. }
        | Detach { .. }
        | Pragma { .. }
        | CreateVtable { .. }
        | DropVtable { .. }
        | Unknown { .. } => Authorization::Deny,
        _ => Authorization::Allow,
    }
}
impl Store {
    fn new(temporary: bool) -> rusqlite::Result<Self> {
        let mut db = Connection::open_in_memory()?;
        db.set_db_config(DbConfig::SQLITE_DBCONFIG_DEFENSIVE, true)?;
        db.set_db_config(DbConfig::SQLITE_DBCONFIG_TRUSTED_SCHEMA, false)?;
        db.execute_batch(&format!("PRAGMA temp_store=MEMORY; PRAGMA foreign_keys=OFF; PRAGMA max_page_count={MAIN_PAGES}; PRAGMA temp.max_page_count={TEMP_PAGES};"))?;
        for (limit, max) in [
            (SQLITE_LIMIT_LENGTH, 1_048_576),
            (SQLITE_LIMIT_SQL_LENGTH, 65536),
            (SQLITE_LIMIT_COLUMN, MAX_FIELDS as i32),
            (SQLITE_LIMIT_EXPR_DEPTH, 50),
            (SQLITE_LIMIT_COMPOUND_SELECT, 8),
            (SQLITE_LIMIT_VDBE_OP, 25000),
            (SQLITE_LIMIT_ATTACHED, 0),
            (SQLITE_LIMIT_LIKE_PATTERN_LENGTH, 1024),
            (SQLITE_LIMIT_VARIABLE_NUMBER, 256),
            (SQLITE_LIMIT_TRIGGER_DEPTH, 10),
        ] {
            db.set_limit(limit, max)?;
        }
        db.authorizer(Some(authorize))?;
        db.set_prepared_statement_cache_capacity(10);
        Ok(Self {
            db,
            transaction: vec![],
            temporary,
        })
    }

    fn connection(&mut self) -> rusqlite::Result<&Connection> {
        // 避免一個遞迴查詢耗盡整個事件的時間。
        let mut ticks = 0;
        self.db.progress_handler(
            1000,
            Some(move || {
                ticks += 1;
                ticks > 2000
            }),
        )?;
        Ok(&self.db)
    }

    fn begin(&mut self, exclusive: bool) -> Result<()> {
        ensure!(
            self.transaction.len() < 32
                && self
                    .transaction
                    .last()
                    .is_none_or(|t| !t.success && !t.notifying),
            "交易巢狀狀態錯誤"
        );
        if self.transaction.is_empty() {
            self.connection()?.execute(
                if exclusive {
                    "BEGIN EXCLUSIVE"
                } else {
                    "BEGIN IMMEDIATE"
                },
                [],
            )?;
        }
        self.transaction.push(Transaction::default());
        Ok(())
    }
    fn end(&mut self) -> Result<()> {
        let current = self.transaction.pop().context("尚未開始交易")?;
        let failed = !current.success || current.child_failed;
        if let Some(parent) = self.transaction.last_mut() {
            parent.child_failed |= failed;
        } else {
            let sql = if failed { "ROLLBACK" } else { "COMMIT" };
            if let Err(e) = self.connection()?.execute(sql, []) {
                self.abort()?;
                return Err(e.into());
            }
        }
        Ok(())
    }
    fn abort(&mut self) -> Result<()> {
        self.transaction.clear();
        if !self.db.is_autocommit() {
            self.connection()?.execute("ROLLBACK", [])?;
        }
        Ok(())
    }

    fn read(&mut self, sql: &str, args: &[Cell]) -> Result<(Cursor, usize)> {
        let mut stmt = self.connection()?.prepare_cached(sql)?;
        ensure!(
            // Room 透過 CursorFactory 設定連線 PRAGMA，SQLite 會回傳零欄。
            // 僅接受已由 authorize 核准的單一唯讀陳述式，禁止交易控制指令。
            stmt.readonly()
                && (stmt.column_count() > 0
                    || sql
                        .split_whitespace()
                        .next()
                        .is_some_and(|word| word.eq_ignore_ascii_case("PRAGMA"))),
            "查詢必須是唯讀陳述式"
        );
        let names: Vec<_> = stmt.column_names().into_iter().map(str::to_owned).collect();
        let mut size: usize = names.iter().map(String::len).sum();
        let mut result = stmt.query(params_from_iter(args))?;
        let mut rows = vec![];
        while let Some(row) = result.next()? {
            ensure!(rows.len() < 16384, "查詢筆數超過上限");
            let mut cells = Vec::with_capacity(names.len());
            size += std::mem::size_of::<Vec<Cell>>() + names.len() * std::mem::size_of::<Cell>();
            for i in 0..names.len() {
                let v: Cell = row.get(i)?;
                size += value_size(&v);
                ensure!(size <= MAX_BYTES, "資料庫查詢過大");
                cells.push(v);
            }
            rows.push(cells);
        }
        Ok((
            Cursor {
                names,
                rows,
                pos: -1,
            },
            size,
        ))
    }
}

fn value_size(v: &Cell) -> usize {
    match v {
        Cell::Text(t) => t.len(),
        Cell::Blob(b) => b.len(),
        _ => 8,
    }
}

fn identifier(name: &str) -> String {
    format!("\"{}\"", name.replace('"', "\"\""))
}

impl App {
    fn store_mut(&mut self, id: u32) -> Result<&mut Store> {
        let Some(&slot) = self.storage.handles.get(&id) else {
            return self.exception(STATE, "資料庫已關閉");
        };
        self.storage.stores[slot].as_mut().context("資料庫狀態遺失")
    }

    fn close_db(&mut self, id: u32) -> Result<()> {
        if let Some(slot) = self.storage.handles.remove(&id)
            && !self.storage.handles.values().any(|&s| s == slot)
            && let Some(store) = &mut self.storage.stores[slot]
        {
            store.abort()?;
            if store.temporary {
                self.storage.stores[slot] = None;
            }
        }
        Ok(())
    }

    fn database_path(&mut self, context: u32, name: &str) -> Result<String> {
        if name.starts_with('/') {
            return Ok(name.to_owned());
        }
        if name.contains('/') || matches!(name, "." | "..") {
            return self.exception(ARG, "資料庫名稱無效");
        }
        let root = self.context_dir(context, "getDatabasePath")?;
        Ok(format!("{}/{}", self.obj(root)?.text, name))
    }
    pub(super) fn change_db_mode(&mut self, path: &str, mode: u32) -> bool {
        if let Some(&slot) = self.storage.named.get(path) {
            self.storage.modes.insert(slot, mode);
            true
        } else {
            false
        }
    }
    pub(super) fn delete_db(&mut self, context: u32, name: u32) -> Result<u32> {
        if name == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少資料庫名稱");
        }
        let path = self.database_path(context, &self.obj(name)?.text.clone())?;
        let Some(slot) = self.storage.named.remove(&path) else {
            return Ok(0);
        };
        self.storage.modes.remove(&slot);
        // 保留已開啟連線，最後一個控制代碼關閉後才回收。
        if self.storage.handles.values().any(|&s| s == slot) {
            if let Some(store) = &mut self.storage.stores[slot] {
                store.temporary = true
            }
        } else {
            self.storage.stores[slot] = None
        }
        Ok(1)
    }
    fn attach_db(
        &mut self,
        name: Option<String>,
        handler: u32,
        factory: u32,
        flags: u32,
    ) -> Result<u32> {
        const CANT_OPEN: &str = "Landroid/database/sqlite/SQLiteCantOpenDatabaseException;";
        let ro = flags & 1 != 0;
        if let Some(n) = &name {
            if n.is_empty()
                || n.len() > 4096
                || n.contains('\0')
                || n.split('/').any(|s| s == "..")
                || (n.starts_with('/') && !self.owned_path(n))
            {
                return self.exception(CANT_OPEN, "無法開啟該資料庫路徑");
            }
            if let Some(mode) = self
                .storage
                .named
                .get(n)
                .and_then(|slot| self.storage.modes.get(slot))
                && (mode & 0o400 == 0 || !ro && mode & 0o200 == 0)
            {
                return self.exception(CANT_OPEN, "沒有資料庫存取權");
            }
            if !self.storage.named.contains_key(n) && (ro || flags & 0x10000000 == 0) {
                return self.exception(CANT_OPEN, "指定的資料庫不存在");
            }
        }
        if factory != 0 && !self.is_type(factory, FACTORY)? {
            return self.exception(ARG, "游標工廠型別錯誤");
        }
        if handler != 0 && !self.is_type(handler, "Landroid/database/DatabaseErrorHandler;")? {
            return self.exception(ARG, "資料庫錯誤處理器型別錯誤");
        }
        let path = name.as_deref().unwrap_or(":memory:").to_owned();
        let storage = &mut self.storage;
        let slot = if let Some(&s) = name.as_ref().and_then(|n| storage.named.get(n)) {
            s
        } else {
            let s = storage
                .stores
                .iter()
                .position(Option::is_none)
                .unwrap_or(storage.stores.len());
            if s >= MAX_DATABASES {
                return self.exception(CANT_OPEN, "資料庫數量超過上限");
            }
            let store = Some(Store::new(name.is_none())?);
            if s == storage.stores.len() {
                storage.stores.push(store);
            } else {
                storage.stores[s] = store;
            }
            if let Some(n) = name {
                storage.named.insert(n, s);
            }
            s
        };
        let db = self.named(DATABASE, &path)?;
        self.obj_mut(db)?.listener = handler;
        self.storage.handles.insert(db, slot);
        self.obj_mut(db)?.scalar = ro as u64;
        self.obj_mut(db)?.id = factory;
        Ok(db)
    }
    fn verify_statement(&mut self, db: u32, sql: &str) -> Result<()> {
        if self.obj(db)?.scalar != 0
            && !self
                .store_mut(db)?
                .connection()?
                .prepare_cached(sql)?
                .readonly()
        {
            return self.exception(
                "Landroid/database/sqlite/SQLiteReadOnlyDatabaseException;",
                "資料庫為唯讀",
            );
        }
        Ok(())
    }
    fn open_db(&mut self, helper: u32) -> Result<u32> {
        let state = self
            .storage
            .helpers
            .get(&helper)
            .context("尚未初始化 SQLiteOpenHelper")?;
        if state.opening {
            return self.exception(STATE, "不可遞迴開啟資料庫");
        }
        if self.storage.handles.contains_key(&state.current) {
            return Ok(state.current);
        }
        let (name, version, handler) = (state.name.clone(), state.version, state.error_handler);
        let context = state.context;
        let name = name
            .as_deref()
            .map(|n| self.database_path(context, n))
            .transpose()?;
        let db = self.attach_db(name, handler, 0, 0x10000000)?;
        self.storage.helpers.get_mut(&helper).unwrap().opening = true;
        let result = self.configure_db(helper, db, version);
        self.storage.helpers.get_mut(&helper).unwrap().opening = false;
        if let Err(error) = result {
            self.close_db(db)?;
            return Err(error);
        }
        self.storage.helpers.get_mut(&helper).unwrap().current = db;
        Ok(db)
    }

    fn configure_db(&mut self, helper: u32, db: u32, version: i32) -> Result<()> {
        let sig = "(Landroid/database/sqlite/SQLiteDatabase;)V";
        self.lifecycle(helper, "onConfigure", sig, &[helper, db])?;
        let old: i32 =
            self.store_mut(db)?
                .connection()?
                .query_row("PRAGMA user_version", [], |r| r.get(0))?;
        if version != old {
            self.store_mut(db)?.begin(true)?;
            let result = if old == 0 {
                self.lifecycle(helper, "onCreate", sig, &[helper, db])
            } else {
                let op = if version > old {
                    "onUpgrade"
                } else {
                    "onDowngrade"
                };
                let method =
                    Member::new(HELPER, op, "(Landroid/database/sqlite/SQLiteDatabase;II)V");
                self.invoke(&method, &[helper, db, old as u32, version as u32], 0x6e)
                    .map(|_| ())
            };
            if let Err(error) = result {
                self.store_mut(db)?.abort()?;
                return Err(error);
            }
            let store = self.store_mut(db)?;
            store
                .connection()?
                .pragma_update(None, "user_version", version)?;
            store
                .transaction
                .last_mut()
                .context("結構更新期間交易已結束")?
                .success = true;
            store.end()?;
        }
        self.lifecycle(helper, "onOpen", sig, &[helper, db])
    }

    fn sql_text(&self, id: u32) -> Result<&str> {
        if id == 0 {
            return Ok("");
        }
        Ok(&self.obj(id)?.text)
    }

    fn sql_value(&self, id: u32) -> Result<Cell> {
        if id == 0 {
            return Ok(Cell::Null);
        }
        let o = self.obj(id)?;
        Ok(match o.ty.as_str() {
            "Ljava/lang/Long;" => Cell::Integer(o.scalar as i64),
            "Ljava/lang/Boolean;"
            | "Ljava/lang/Integer;"
            | "Ljava/lang/Byte;"
            | "Ljava/lang/Short;" => Cell::Integer(o.scalar as i32 as i64),
            "Ljava/lang/Double;" => Cell::Real(f64::from_bits(o.scalar)),
            "Ljava/lang/Float;" => Cell::Real(f32::from_bits(o.scalar as u32) as f64),
            "[B" => Cell::Blob(o.bytes.clone()),
            "Ljava/lang/String;" => Cell::Text(o.text.clone()),
            ty => bail!("無法繫結資料庫參數 {ty}"),
        })
    }

    fn sql_args(&self, id: u32, out: &mut Vec<Cell>) -> Result<()> {
        if id != 0 {
            let items = &self.obj(id)?.items;
            ensure!(items.len() + out.len() <= 256, "繫結參數過多");
            let mut size: usize = out.iter().map(value_size).sum();
            for &v in items {
                let val = self.sql_value(v)?;
                size += value_size(&val);
                ensure!(size <= MAX_BYTES, "繫結資料過大");
                out.push(val);
            }
        }
        Ok(())
    }

    fn content_values(&mut self, name: &str, sig: &str, a: &[u32]) -> Result<u64> {
        let Some((&id, args)) = a.split_first() else {
            bail!("缺少 ContentValues");
        };
        let entries = &self.obj(id)?.items;
        match (name, args) {
            ("<init>", []) => (),
            ("<init>", [capacity]) if sig == "(I)V" => {
                if (*capacity as i32) < 0 {
                    return self.exception(ARG, "初始容量不能為負數");
                }
            }
            ("<init>", [other]) if sig == "(Landroid/content/ContentValues;)V" => {
                let o = self.obj(*other)?;
                ensure!(o.ty == VALUES, "ContentValues 來源型別錯誤");
                let copy = o.items.clone();
                self.charge(copy.len() * 4)?;
                self.obj_mut(id)?.items = copy;
            }
            ("clear", []) => self.obj_mut(id)?.items.clear(),
            ("size", []) => return Ok((entries.len() / 2) as u64),
            (_, [key, ..]) => {
                self.obj(*key)?;
                let pos = entries
                    .chunks_exact(2)
                    .position(|pair| self.equal(pair[0], *key))
                    .map(|i| i * 2);
                match (name, args) {
                    ("put", [_, _]) | ("putNull", [_]) => {
                        let v = args.get(1).copied().unwrap_or(0);
                        if let Some(p) = pos {
                            self.obj_mut(id)?.items[p + 1] = v;
                        } else {
                            ensure!(entries.len() < MAX_FIELDS * 2, "ContentValues 欄位過多");
                            self.charge(8)?;
                            self.obj_mut(id)?.items.extend([*key, v]);
                        }
                    }
                    ("get", [_]) => return Ok(pos.map_or(0, |p| entries[p + 1]) as u64),
                    ("getAsString", [_]) => {
                        let v = pos.map_or(0, |p| entries[p + 1]);
                        if v == 0 {
                            return Ok(0);
                        }
                        let text = self.obj(v)?.text.clone();
                        return Ok(self.string(&text)?.into());
                    }
                    ("containsKey", [_]) => return Ok(pos.is_some().into()),
                    ("remove", [_]) => {
                        if let Some(p) = pos {
                            self.obj_mut(id)?.items.drain(p..p + 2);
                        }
                    }
                    _ => bail!("尚未支援此 API"),
                }
            }
            _ => bail!("尚未支援此 API"),
        }
        Ok(0)
    }
    fn sql_query(&mut self, db: u32, sql: &str, args: u32) -> Result<u64> {
        let mut params = vec![];
        self.sql_args(args, &mut params)?;
        let (cursor, size) = self.store_mut(db)?.read(sql, &params)?;
        self.charge(size)?;
        let id = self.named(CURSOR, "")?;
        self.storage.cursors.insert(id, cursor);
        Ok(id.into())
    }

    fn query_builder(&mut self, id: u32, name: &str, args: &[u32]) -> Result<u64> {
        match (name, args) {
            ("<init>", []) => {}
            ("setTables", [table]) => self.obj_mut(id)?.listener = *table,
            ("getTables", []) => return Ok(self.obj(id)?.listener.into()),
            ("setDistinct", [flag]) => self.obj_mut(id)?.scalar = (*flag != 0).into(),
            ("isDistinct", []) => return Ok((self.obj(id)?.scalar != 0).into()),
            ("query", [db, cols, filter, binds, group, having, order, tail @ ..])
                if tail.len() <= 2 =>
            {
                let builder = self.obj(id)?;
                let table = builder.listener;
                if table == 0 {
                    return Ok(0);
                }
                let sql = self.query_statement(
                    builder.scalar != 0,
                    &[
                        table,
                        *cols,
                        *filter,
                        *binds,
                        *group,
                        *having,
                        *order,
                        tail.first().copied().unwrap_or(0),
                    ],
                )?;
                let text = self.string(&sql)?;
                return self.sql_factory(
                    *db,
                    0,
                    text,
                    *binds,
                    table,
                    tail.get(1).copied().unwrap_or(0),
                );
            }
            _ => bail!("尚未支援 SQLiteQueryBuilder.{name}"),
        }
        Ok(0)
    }

    fn query_statement(&self, distinct: bool, a: &[u32]) -> Result<String> {
        let [table, cols, filter, _, group, having, order, rest @ ..] = a else {
            bail!("查詢參數不足");
        };
        ensure!(rest.len() <= 1, "尚未支援此查詢");
        let mut sql = String::from(if distinct {
            "SELECT DISTINCT "
        } else {
            "SELECT "
        });
        if *cols == 0 || self.obj(*cols)?.items.is_empty() {
            sql.push('*');
        } else {
            let columns = &self.obj(*cols)?.items;
            ensure!(columns.len() <= MAX_FIELDS, "欄位過多");
            for (i, &id) in columns.iter().enumerate() {
                if i != 0 {
                    sql.push(',');
                }
                sql.push_str(self.sql_text(id)?);
                ensure!(sql.len() <= 65536, "查詢過長");
            }
        }
        for (prefix, id) in [
            (" FROM ", *table),
            (" WHERE ", *filter),
            (" GROUP BY ", *group),
            (" HAVING ", *having),
            (" ORDER BY ", *order),
            (" LIMIT ", rest.first().copied().unwrap_or(0)),
        ] {
            let text = self.sql_text(id)?;
            if !text.is_empty() {
                sql.push_str(prefix);
                sql.push_str(text);
            }
        }
        Ok(sql)
    }

    fn write_rows(&mut self, id: u32, name: &str, args: &[u32]) -> Result<u64> {
        let (table, values, null_col, filter, bindings) = match (name, args) {
            ("delete", [t, f, b]) => (*t, 0, 0, *f, *b),
            ("update", [t, v, f, b]) => (*t, *v, 0, *f, *b),
            ("insert" | "insertOrThrow" | "replace" | "replaceOrThrow", [t, n, v]) => {
                (*t, *v, *n, 0, 0)
            }
            _ => bail!("尚未支援此寫入方法"),
        };
        let table = identifier(self.sql_text(table)?);
        let mut params = vec![];
        let mut keys = vec![];
        if values != 0 {
            let mut size = 0;
            for pair in self.obj(values)?.items.chunks_exact(2) {
                let val = self.sql_value(pair[1])?;
                let column = identifier(self.sql_text(pair[0])?);
                size += value_size(&val) + column.len();
                ensure!(size <= MAX_BYTES && keys.len() < MAX_FIELDS, "寫入資料過大");
                keys.push(column);
                params.push(val);
            }
        }
        let insert = !matches!(name, "update" | "delete");
        let mut sql = match name {
            "delete" => format!("DELETE FROM {table}"),
            "update" if keys.is_empty() => return self.exception(ARG, "沒有可更新的欄位"),
            "update" => format!("UPDATE {table} SET {}=?", keys.join("=?, ")),
            _ => {
                let op = if name.starts_with("replace") {
                    "REPLACE"
                } else {
                    "INSERT"
                };
                if keys.is_empty() {
                    if null_col == 0 {
                        return self.exception(ARG, "沒有可新增的欄位");
                    }
                    keys.push(identifier(self.sql_text(null_col)?));
                    params.push(Cell::Null);
                }
                format!(
                    "{op} INTO {table} ({}) VALUES ({})",
                    keys.join(","),
                    vec!["?"; keys.len()].join(",")
                )
            }
        };
        let selection = self.sql_text(filter)?;
        if !selection.is_empty() {
            sql.push_str(" WHERE ");
            sql.push_str(selection);
        }
        self.sql_args(bindings, &mut params)?;
        let db = self.store_mut(id)?.connection()?;
        match db.execute(&sql, params_from_iter(&params)) {
            Ok(0) if insert => Ok(u64::MAX),
            Ok(_) if insert => Ok(db.last_insert_rowid() as u64),
            Ok(n) => Ok(n as u64),
            Err(_) if matches!(name, "insert" | "replace") => Ok(u64::MAX),
            Err(e) => Err(e.into()),
        }
    }

    pub(super) fn transfer_cursor(&mut self, id: u32, to: &mut App) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        let cursor = self
            .storage
            .cursors
            .remove(&id)
            .context("不支援跨套件的自訂游標")?;
        let size = cursor
            .rows
            .iter()
            .flatten()
            .map(|v| value_size(v) + 32)
            .sum::<usize>()
            + cursor.names.iter().map(|s| s.len() + 32).sum::<usize>();
        ensure!(size <= MAX_BYTES, "跨套件游標過大");
        to.charge(size)?;
        let out = to.named(CURSOR, "")?;
        to.storage.cursors.insert(out, cursor);
        Ok(out)
    }
    fn cursor_api(&mut self, name: &str, id: u32, args: &[u32]) -> Result<u64> {
        if name == "close" {
            self.storage.cursors.remove(&id);
            return Ok(0);
        }
        let cur = self.storage.cursors.get_mut(&id);
        if name == "isClosed" {
            return Ok(cur.is_none().into());
        }
        let Some(c) = cur else {
            return self.exception(STATE, "游標已關閉");
        };
        let count = c.rows.len() as i32;
        let mov = match (name, args) {
            ("getCount", []) => return Ok(count as u64),
            ("getPosition", []) => return Ok(c.pos as u32 as u64),
            ("getColumnCount", []) => return Ok(c.names.len() as u64),
            ("getColumnNames", []) => {
                let names = c.names.clone();
                let array = self.array("[Ljava/lang/String;", names.len())?;
                for (i, s) in names.iter().enumerate() {
                    let key = self.string(s)?;
                    self.obj_mut(array)?.items[i] = key;
                }
                return Ok(array.into());
            }
            ("getColumnName", [i]) => {
                let name = c.names.get(*i as usize).context("欄位超出範圍")?.clone();
                return Ok(self.string(&name)?.into());
            }
            ("getColumnIndex" | "getColumnIndexOrThrow", [col]) => {
                let text = &self
                    .objects
                    .get(*col as usize)
                    .context("缺少欄位名稱")?
                    .text;
                let short = text.rsplit('.').next().unwrap_or("");
                if let Some(i) = c.names.iter().position(|s| s.eq_ignore_ascii_case(short)) {
                    return Ok(i as u64);
                }
                if name == "getColumnIndex" {
                    return Ok(u32::MAX.into());
                }
                return self.exception(ARG, "查無此欄位");
            }
            ("moveToFirst", []) => 0,
            ("moveToLast", []) => count - 1,
            ("moveToNext", []) => c.pos + 1,
            ("moveToPrevious", []) => c.pos - 1,
            ("moveToPosition", [p]) => *p as i32,
            ("move", [p]) => c.pos.saturating_add(*p as i32),
            ("isBeforeFirst", []) => return Ok((count == 0 || c.pos < 0).into()),
            ("isAfterLast", []) => return Ok((count == 0 || c.pos >= count).into()),
            ("isFirst", []) => return Ok((count > 0 && c.pos == 0).into()),
            ("isLast", []) => return Ok((count > 0 && c.pos == count - 1).into()),
            (_, [col]) => {
                let Some(v) = c
                    .rows
                    .get(c.pos as usize)
                    .and_then(|row| row.get(*col as usize))
                else {
                    return self.exception(
                        "Landroid/database/CursorIndexOutOfBoundsException;",
                        "游標位置或欄位超出範圍",
                    );
                };
                let integer = || match v {
                    Cell::Integer(x) => *x,
                    Cell::Real(x) => *x as i64,
                    Cell::Text(t) => t.trim().parse().unwrap_or(0),
                    _ => 0,
                };
                let real = || match v {
                    Cell::Integer(x) => *x as f64,
                    Cell::Real(x) => *x,
                    Cell::Text(t) => t.trim().parse().unwrap_or(0.),
                    _ => 0.,
                };
                return Ok(match name {
                    "isNull" => (*v == Cell::Null).into(),
                    "getType" => match v {
                        Cell::Null => 0,
                        Cell::Integer(_) => 1,
                        Cell::Real(_) => 2,
                        Cell::Text(_) => 3,
                        Cell::Blob(_) => 4,
                    },
                    "getLong" => integer() as u64,
                    "getInt" => integer() as u32 as u64,
                    "getShort" => integer() as i16 as u32 as u64,
                    "getFloat" => (real() as f32).to_bits().into(),
                    "getDouble" => real().to_bits(),
                    "getString" => {
                        let s = match v {
                            Cell::Null => return Ok(0),
                            Cell::Text(s) => s.clone(),
                            Cell::Integer(x) => x.to_string(),
                            Cell::Real(x) => x.to_string(),
                            Cell::Blob(_) => {
                                return self.exception(SQL_ERROR, "二進位欄位不能當文字讀取");
                            }
                        };
                        self.string(&s)?.into()
                    }
                    "getBlob" => {
                        let b = match v {
                            Cell::Null => return Ok(0),
                            Cell::Blob(b) => b.clone(),
                            Cell::Text(t) => t.as_bytes().to_vec(),
                            _ => return self.exception(SQL_ERROR, "數值欄位不是二進位資料"),
                        };
                        let out = self.array("[B", b.len())?;
                        self.obj_mut(out)?.bytes = b;
                        out.into()
                    }
                    _ => bail!("尚未支援此 API"),
                });
            }
            _ => bail!("尚未支援此 API"),
        };
        c.pos = mov.clamp(-1, count);
        Ok((0..count).contains(&c.pos).into())
    }

    pub(super) fn database_api(&mut self, m: &Member, a: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        if m.owner == DATABASE && name == "releaseMemory" && a.is_empty() {
            return Ok(0);
        }
        let Some((&id, args)) = a.split_first() else {
            bail!("缺少資料庫物件");
        };
        let result = match m.owner.as_str() {
            QUERY_BUILDER => self.query_builder(id, name, args),
            HELPER => self.helper_api(id, name, args),
            PARAMS | BUILDER => self.open_params(&m.owner, id, name, args),
            UTILS => self.database_util(id, name, args),
            DATABASE => self.database_command(id, name, &m.sig, args),
            VALUES => self.content_values(name, &m.sig, a),
            QUERY | STATEMENT => self.program_api(id, name, args),
            CURSOR if name == "<init>" => {
                let ([driver, _, query] | [_, driver, _, query]) = args else {
                    bail!("不支援此游標建構子");
                };
                ensure!(
                    self.obj(*driver)?.ty == DRIVER && self.obj(*driver)?.listener == *query,
                    "查詢與游標驅動程式不符"
                );
                let p = self.storage.programs.remove(query).context("查詢已關閉")?;
                self.check_cancelled(p.signal)?;
                let (cursor, size) = self.store_mut(p.db)?.read(&p.sql, &p.params)?;
                self.charge(size)?;
                self.storage.cursors.insert(id, cursor);
                Ok(0)
            }
            MATRIX if name == "<init>" => {
                let ([cols] | [cols, _]) = args else {
                    bail!("游標欄位參數錯誤");
                };
                if *cols == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少游標欄位");
                }
                let fields = &self.obj(*cols)?.items;
                ensure!(fields.len() <= MAX_FIELDS, "游標欄位過多");
                let mut names = Vec::with_capacity(fields.len());
                let mut size = 0;
                for &column in fields {
                    let text = &self.obj(column)?.text;
                    size += text.len() + 32;
                    ensure!(size <= MAX_BYTES, "游標欄位名稱過長");
                    names.push(text.clone());
                }
                self.charge(size)?;
                self.obj_mut(id)?.scalar = size as u64;
                self.storage.cursors.insert(
                    id,
                    Cursor {
                        names,
                        rows: Vec::new(),
                        pos: -1,
                    },
                );
                Ok(0)
            }
            MATRIX if name == "addRow" => {
                let [row] = args else {
                    bail!("游標資料參數錯誤");
                };
                if *row == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少資料列");
                }
                let Some(cursor) = self.storage.cursors.get(&id) else {
                    return self.exception(STATE, "游標已關閉");
                };
                let width = cursor.names.len();
                let mut values = Vec::with_capacity(width);
                if m.sig == "([Ljava/lang/Object;)V" {
                    if self.obj(*row)?.items.len() != width {
                        return self.exception(ARG, "欄位數目不符");
                    }
                    self.sql_args(*row, &mut values)?;
                } else if m.sig == "(Ljava/lang/Iterable;)V" {
                    let it = self.invoke(
                        &Member::new("Ljava/lang/Iterable;", "iterator", "()Ljava/util/Iterator;"),
                        &[*row],
                        0x72,
                    )? as u32;
                    let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
                    let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
                    let mut size = 0;
                    while self.invoke(&has, &[it], 0x72)? != 0 {
                        if values.len() >= width {
                            return self.exception(ARG, "資料欄位過多");
                        }
                        let key = self.invoke(&next, &[it], 0x72)? as u32;
                        let v = self.sql_value(key)?;
                        size += value_size(&v);
                        ensure!(size <= MAX_BYTES, "單列資料過大");
                        values.push(v);
                    }
                    if values.len() != width {
                        return self.exception(ARG, "資料欄位不足");
                    }
                } else {
                    bail!("未知游標資料列型別");
                }
                let size = values.iter().map(|v| value_size(v) + 32).sum::<usize>() + 24;
                let total = self.obj(id)?.scalar as usize + size;
                ensure!(total <= MAX_BYTES, "游標資料過大");
                self.charge(size)?;
                let cursor = self.storage.cursors.get_mut(&id).context("游標已關閉")?;
                ensure!(cursor.rows.len() < 16384, "游標列數超限");
                cursor.rows.push(values);
                self.obj_mut(id)?.scalar = total as u64;
                Ok(0)
            }
            MATRIX | CURSOR => self.cursor_api(name, id, args),
            _ => bail!("尚未支援此 API"),
        };
        if let Err(ref error) = result
            && let Some(sql) = error.downcast_ref::<rusqlite::Error>()
        {
            let ty = match sql.sqlite_error_code() {
                Some(rusqlite::ErrorCode::DatabaseCorrupt | rusqlite::ErrorCode::NotADatabase) => {
                    if m.owner == DATABASE && self.obj(id)?.listener != 0 {
                        let handler = self.obj(id)?.listener;
                        self.invoke(
                            &Member::new(
                                "Landroid/database/DatabaseErrorHandler;",
                                "onCorruption",
                                "(Landroid/database/sqlite/SQLiteDatabase;)V",
                            ),
                            &[handler, id],
                            0x72,
                        )?;
                    }
                    "Landroid/database/sqlite/SQLiteDatabaseCorruptException;"
                }
                Some(rusqlite::ErrorCode::ConstraintViolation) => {
                    "Landroid/database/sqlite/SQLiteConstraintException;"
                }
                Some(rusqlite::ErrorCode::DiskFull) => {
                    "Landroid/database/sqlite/SQLiteFullException;"
                }
                _ => SQL_ERROR,
            };
            return self.exception(ty, &sql.to_string());
        }
        result
    }

    fn helper_api(&mut self, id: u32, name: &str, args: &[u32]) -> Result<u64> {
        match (name, args) {
            ("<init>", [_, key, 0, version] | [_, key, 0, version, _]) => {
                let error_handler = args.get(4).copied().unwrap_or(0);
                ensure!(
                    error_handler == 0
                        || self
                            .is_type(error_handler, "Landroid/database/DatabaseErrorHandler;")?,
                    "錯誤處理器型別不符"
                );
                if *version as i32 <= 0 {
                    return self.exception(ARG, "資料庫版本必須大於零");
                }
                let name = if *key == 0 {
                    None
                } else {
                    Some(self.sql_text(*key)?.to_owned())
                };
                self.storage.helpers.insert(
                    id,
                    Helper {
                        context: args[0],
                        name,
                        version: *version as i32,
                        current: 0,
                        opening: false,
                        error_handler,
                    },
                );
            }
            ("setIdleConnectionTimeout", [_, _]) => {
                let current = self
                    .storage
                    .helpers
                    .get(&id)
                    .context("尚未初始化 SQLiteOpenHelper")?
                    .current;
                if self.storage.handles.contains_key(&current) {
                    return self.exception(STATE, "已開啟資料庫，不可變更閒置時間");
                }
                // 與 OpenParams 共用校驗。工作階段的記憶體資料庫沒有可回收的閒置連線。
                self.open_params(BUILDER, id, name, args)?;
            }
            // 連線只使用記憶體資料庫，SQLite 在此模式無法開啟 WAL。
            ("setWriteAheadLoggingEnabled", [_]) => {
                let current = self
                    .storage
                    .helpers
                    .get(&id)
                    .context("尚未初始化 SQLiteOpenHelper")?
                    .current;
                if self.storage.handles.contains_key(&current)
                    && !self.store_mut(current)?.transaction.is_empty()
                {
                    return self.exception(STATE, "交易中不可變更日誌模式");
                }
            }
            ("getReadableDatabase" | "getWritableDatabase", []) => {
                return Ok(self.open_db(id)?.into());
            }
            ("getDatabaseName", []) => {
                let n = self.storage.helpers.get(&id).and_then(|x| x.name.clone());
                return Ok(if let Some(n) = n {
                    self.string(&n)?.into()
                } else {
                    0
                });
            }
            ("close", []) => {
                if let Some(h) = self.storage.helpers.get(&id) {
                    if h.opening {
                        return self.exception(STATE, "正在開啟資料庫");
                    }
                    self.close_db(h.current)?;
                }
            }
            ("onOpen" | "onConfigure", [_]) => (),
            ("onDowngrade", [_, _, _]) => return self.exception(SQL_ERROR, "不支援資料庫降版"),
            _ => bail!("尚未支援此 API"),
        }
        Ok(0)
    }

    fn transaction_callback(&mut self, id: u32, event: &str) -> Result<()> {
        let tx = self
            .store_mut(id)?
            .transaction
            .last_mut()
            .context("尚未開始交易")?;
        let listener = tx.listener;
        if listener == 0 {
            return Ok(());
        }
        tx.notifying = true;
        let result = self.invoke(
            &Member::new(
                "Landroid/database/sqlite/SQLiteTransactionListener;",
                event,
                "()V",
            ),
            &[listener],
            0x72,
        );
        let tx = self
            .store_mut(id)?
            .transaction
            .last_mut()
            .context("回呼期間交易已結束")?;
        tx.notifying = false;
        if result.is_err() {
            tx.success = false;
        }
        result.map(|_| ())
    }
    fn open_params(&mut self, ty: &str, id: u32, name: &str, args: &[u32]) -> Result<u64> {
        let copy = |app: &mut App, src: u32, dst: u32| -> Result<()> {
            let o = app.obj(src)?;
            let (flags, handler, factory, options) = (o.scalar, o.listener, o.id, o.fields.clone());
            let target = app.obj_mut(dst)?;
            target.fields = options;
            target.scalar = flags;
            target.listener = handler;
            target.id = factory;
            Ok(())
        };
        match (ty, name, args) {
            (BUILDER, "<init>", []) => return Ok(0),
            (BUILDER, "<init>", [src]) => {
                copy(self, *src, id)?;
                return Ok(0);
            }
            (BUILDER, "setOpenFlags", [flags]) => self.obj_mut(id)?.scalar = u64::from(*flags),
            (BUILDER, "addOpenFlags", [flags]) => self.obj_mut(id)?.scalar |= u64::from(*flags),
            (BUILDER, "removeOpenFlags", [flags]) => self.obj_mut(id)?.scalar &= u64::from(!flags),
            (BUILDER, "setErrorHandler", [handler]) => self.obj_mut(id)?.listener = *handler,
            (BUILDER, "setCursorFactory", [factory]) => self.obj_mut(id)?.id = *factory,
            // 記憶體資料庫沒有閒置的連線池。Builder 仍要驗證並保存呼叫者設定。
            (BUILDER, "setIdleConnectionTimeout", [_, _]) => {
                let ms = api::pair(args, 0)?;
                if (ms as i64) < 0 {
                    return self.exception(ARG, "閒置時間不可為負值");
                }
                self.put_instance_field(id, &Member::new(PARAMS, "idleTimeout", "J"), ms)?;
            }
            (PARAMS, "getIdleConnectionTimeout", []) => {
                return Ok(self
                    .obj(id)?
                    .fields
                    .get(&Member::new(PARAMS, "idleTimeout", "J"))
                    .copied()
                    .unwrap_or(u64::MAX));
            }
            (PARAMS, "getOpenFlags", []) => return Ok(self.obj(id)?.scalar),
            (PARAMS, "getErrorHandler", []) => return Ok(self.obj(id)?.listener.into()),
            (PARAMS, "getCursorFactory", []) => return Ok(self.obj(id)?.id.into()),
            (BUILDER, "build", []) | (PARAMS, "toBuilder", []) => {
                let out = self.named(if ty == BUILDER { PARAMS } else { BUILDER }, "")?;
                copy(self, id, out)?;
                return Ok(out.into());
            }
            _ => bail!("尚未支援 SQLite 開啟參數 {name}"),
        }
        Ok(id.into())
    }

    fn database_command(&mut self, id: u32, name: &str, sig: &str, args: &[u32]) -> Result<u64> {
        match (name, args) {
            ("close", []) => self.close_db(id)?,
            ("openDatabase", [params])
                if sig.starts_with(
                    "(Ljava/io/File;Landroid/database/sqlite/SQLiteDatabase$OpenParams;",
                ) =>
            {
                if id == 0 || *params == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少檔案或開啟參數");
                }
                let path = self.text(id)?;
                let o = self.obj(*params)?;
                ensure!(o.ty == PARAMS, "開啟參數型別錯誤");
                return self
                    .attach_db(
                        (path != ":memory:").then_some(path),
                        o.listener,
                        o.id,
                        o.scalar as u32,
                    )
                    .map(u64::from);
            }
            ("openDatabase", [factory, flags] | [factory, flags, _])
                if sig.starts_with(
                    "(Ljava/lang/String;Landroid/database/sqlite/SQLiteDatabase$CursorFactory;I",
                ) =>
            {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少資料庫路徑");
                }
                let path = self.text(id)?;
                return self
                    .attach_db(
                        (path != ":memory:").then_some(path),
                        args.get(2).copied().unwrap_or(0),
                        *factory,
                        *flags,
                    )
                    .map(u64::from);
            }
            ("openOrCreateDatabase", [factory] | [factory, _]) => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少資料庫路徑");
                }
                let path = self.text(id)?;
                return self
                    .attach_db(
                        (path != ":memory:").then_some(path),
                        args.get(1).copied().unwrap_or(0),
                        *factory,
                        0x10000000,
                    )
                    .map(u64::from);
            }
            ("create", [])
                if sig.starts_with("(Landroid/database/sqlite/SQLiteDatabase$CursorFactory;") =>
            {
                return self.attach_db(None, 0, id, 0x10000000).map(u64::from);
            }
            ("getPath", []) => return Ok(self.string(&self.obj(id)?.text.clone())?.into()),
            ("deleteDatabase", []) if sig == "(Ljava/io/File;)Z" => {
                return self.delete_db(0, id).map(u64::from);
            }
            ("isOpen", []) => return Ok(self.storage.handles.contains_key(&id).into()),
            (
                "isWriteAheadLoggingEnabled"
                | "enableWriteAheadLogging"
                | "disableWriteAheadLogging",
                [],
            ) => {
                if !self.store_mut(id)?.transaction.is_empty()
                    && name != "isWriteAheadLoggingEnabled"
                {
                    return self.exception(STATE, "交易中不可變更日誌模式");
                }
                return Ok(0);
            }
            ("isReadOnly", []) => {
                self.store_mut(id)?;
                return Ok(self.obj(id)?.scalar);
            }
            ("setVersion" | "insertOrThrow" | "replaceOrThrow" | "delete" | "update", _)
                if self.obj(id)?.scalar != 0 =>
            {
                return self.exception(
                    "Landroid/database/sqlite/SQLiteReadOnlyDatabaseException;",
                    "資料庫為唯讀",
                );
            }
            ("insert" | "replace", _) if self.obj(id)?.scalar != 0 => return Ok(u64::MAX),
            ("setMaxSqlCacheSize", [n]) => {
                if *n > 100 {
                    return self.exception(STATE, "陳述式快取數量必須介於 0 到 100");
                }
                self.store_mut(id)?
                    .db
                    .set_prepared_statement_cache_capacity(*n as usize);
            }
            ("getVersion", []) => {
                return Ok(self.store_mut(id)?.connection()?.query_row(
                    "PRAGMA user_version",
                    [],
                    |r| r.get::<_, i32>(0),
                )? as u32 as u64);
            }
            ("setVersion", [v]) => {
                self.store_mut(id)?
                    .connection()?
                    .pragma_update(None, "user_version", *v as i32)?
            }
            ("setForeignKeyConstraintsEnabled", [enabled]) => self
                .store_mut(id)?
                .connection()?
                .pragma_update(None, "foreign_keys", *enabled != 0)?,
            ("inTransaction", []) => {
                return Ok((!self.store_mut(id)?.transaction.is_empty()).into());
            }
            ("beginTransaction" | "beginTransactionNonExclusive", [])
            | ("beginTransactionWithListener" | "beginTransactionWithListenerNonExclusive", [_]) => {
                if self
                    .store_mut(id)?
                    .transaction
                    .last()
                    .is_some_and(|t| t.success || t.notifying)
                {
                    return self.exception(STATE, "交易已標記成功或正在通知");
                }
                let store = self.store_mut(id)?;
                store.begin(!name.ends_with("NonExclusive"))?;
                store.transaction.last_mut().unwrap().listener = args.first().copied().unwrap_or(0);
                if let Err(e) = self.transaction_callback(id, "onBegin") {
                    self.store_mut(id)?.end()?;
                    return Err(e);
                }
            }
            ("setTransactionSuccessful", []) => match self.store_mut(id)?.transaction.last_mut() {
                Some(t) if !t.success && !t.notifying => t.success = true,
                _ => return self.exception(STATE, "沒有可標記的交易"),
            },
            ("endTransaction", []) => {
                let Some(current) = self
                    .store_mut(id)?
                    .transaction
                    .last()
                    .filter(|t| !t.notifying)
                else {
                    return self.exception(STATE, "沒有可結束的交易");
                };
                let event = if current.success && !current.child_failed {
                    "onCommit"
                } else {
                    "onRollback"
                };
                let result = self.transaction_callback(id, event);
                self.store_mut(id)?.end()?;
                result?;
            }
            ("execSQL", [text] | [text, _]) => {
                let sql = self.sql_text(*text)?.to_owned();
                self.verify_statement(id, &sql)?;
                let mut params = vec![];
                if let Some(&list) = args.get(1) {
                    self.sql_args(list, &mut params)?;
                }
                self.store_mut(id)?
                    .connection()?
                    .execute(&sql, params_from_iter(&params))?;
            }
            (
                "rawQueryWithFactory",
                [factory, text, bindings, edit] | [factory, text, bindings, edit, _],
            ) => {
                return self.sql_factory(
                    id,
                    *factory,
                    *text,
                    *bindings,
                    *edit,
                    args.get(4).copied().unwrap_or(0),
                );
            }
            ("compileStatement", [text]) => {
                let sql = self.sql_text(*text)?.to_owned();
                return Ok(self.sql_program(id, STATEMENT, sql, vec![], 0)?.into());
            }
            ("rawQuery", [text, bindings, signal]) => {
                return self.sql_factory(id, 0, *text, *bindings, 0, *signal);
            }
            ("rawQuery", [text, bindings]) => {
                return self.sql_factory(id, 0, *text, *bindings, 0, 0);
            }
            ("query", _) => {
                let (distinct, a) = if sig.starts_with("(Z") {
                    let (&distinct, rest) = args.split_first().context("缺少查詢參數")?;
                    (distinct != 0, rest)
                } else {
                    (false, args)
                };
                let sql = self.query_statement(distinct, a)?;
                let text = self.string(&sql)?;
                return self.sql_factory(id, 0, text, a[3], a[0], 0);
            }
            (
                "insert" | "replace" | "insertOrThrow" | "replaceOrThrow" | "delete" | "update",
                _,
            ) => return self.write_rows(id, name, args),
            _ => bail!("尚未支援此 API"),
        }
        Ok(0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn isolation_and_limits() -> Result<()> {
        let mut db = Store::new(true)?;
        db.connection()?
            .execute("CREATE TABLE entries(key INTEGER)", [])?;
        db.connection()?.execute("PRAGMA temp_store=MEMORY", [])?;
        db.connection()?
            .execute("PRAGMA recursive_triggers='ON'", [])?;
        let (empty, _) = db.read("PRAGMA foreign_keys = ON", &[])?;
        assert!(empty.names.is_empty() && empty.rows.is_empty());
        assert_eq!(
            db.read("PRAGMA foreign_keys", &[])?.0.rows[0][0],
            Cell::Integer(1)
        );
        assert!(db.read("PRAGMA temp_store=FILE", &[]).is_err());
        assert!(db.read("BEGIN", &[]).is_err());
        db.read("PRAGMA query_only=ON", &[])?;
        assert_eq!(
            db.read("PRAGMA query_only", &[])?.0.rows[0][0],
            Cell::Integer(1)
        );
        assert!(
            db.connection()?
                .execute("INSERT INTO entries VALUES (1)", [])
                .is_err()
        );
        db.read("PRAGMA query_only=OFF", &[])?;
        assert_eq!(
            db.read("PRAGMA query_only", &[])?.0.rows[0][0],
            Cell::Integer(0)
        );
        let mut other = Store::new(true)?;
        assert!(other.read("SELECT key FROM entries", &[]).is_err());
        for sql in [
            "ATTACH DATABASE ':memory:' AS aux",
            "PRAGMA temp_store=FILE",
            "PRAGMA temp_store=1",
            "PRAGMA temp_store_directory='/tmp'",
            "PRAGMA writable_schema=ON",
            "PRAGMA max_page_count=100000",
            "VACUUM INTO ':memory:'",
            "INSERT INTO entries VALUES(1); INSERT INTO entries VALUES(2)",
        ] {
            assert!(db.connection()?.execute(sql, []).is_err(), "{sql}");
        }
        assert!(db.read("DELETE FROM entries RETURNING key", &[]).is_err());
        assert!(db.read("SELECT zeroblob(1048577)", &[]).is_err());
        assert!(db.read("WITH RECURSIVE c(i) AS (SELECT 0 UNION ALL SELECT i+1 FROM c) SELECT sum(i) FROM c",&[]).is_err());
        assert_eq!(
            db.read("SELECT COUNT(*) FROM entries", &[])?.0.rows[0][0],
            Cell::Integer(0)
        );
        Ok(())
    }
}

// CursorFactory 先拿到可繫結的 SQLiteQuery，使用該查詢建立游標時才讀取列。
const QUERY: &str = "Landroid/database/sqlite/SQLiteQuery;";
const DRIVER: &str = "Landroid/database/sqlite/SQLiteDirectCursorDriver;";
const FACTORY: &str = "Landroid/database/sqlite/SQLiteDatabase$CursorFactory;";
const STATEMENT: &str = "Landroid/database/sqlite/SQLiteStatement;";
struct Program {
    db: u32,
    sql: String,
    params: Vec<Cell>,
    signal: u32,
}

impl App {
    fn check_cancelled(&mut self, signal: u32) -> Result<()> {
        if signal != 0 && self.obj(signal)?.scalar != 0 {
            return self.exception("Landroid/os/OperationCanceledException;", "查詢已取消");
        }
        Ok(())
    }
    fn sql_program(
        &mut self,
        db: u32,
        ty: &str,
        sql: String,
        mut params: Vec<Cell>,
        signal: u32,
    ) -> Result<u32> {
        self.check_cancelled(signal)?;
        let stmt = self.store_mut(db)?.connection()?.prepare_cached(&sql)?;
        let count = stmt.parameter_count();
        let readonly = stmt.readonly();
        drop(stmt);
        ensure!(
            count <= 256 && self.storage.programs.len() < 1024,
            "資料庫陳述式過多"
        );
        if params.len() > count {
            return self.exception(ARG, "查詢參數過多");
        }
        ensure!(ty != QUERY || readonly, "查詢必須是唯讀陳述式");
        self.charge(
            sql.len() + count * size_of::<Cell>() + params.iter().map(value_size).sum::<usize>(),
        )?;
        params.resize(count, Cell::Null);
        let id = self.named(ty, "")?;
        self.storage.programs.insert(
            id,
            Program {
                db,
                sql,
                params,
                signal,
            },
        );
        Ok(id)
    }

    fn sql_factory(
        &mut self,
        db: u32,
        factory: u32,
        text: u32,
        bindings: u32,
        edit: u32,
        signal: u32,
    ) -> Result<u64> {
        self.check_cancelled(signal)?;
        let sql = self.sql_text(text)?.to_owned();
        let factory = if factory == 0 {
            self.obj(db)?.id
        } else {
            factory
        };
        if factory == 0 {
            return self.sql_query(db, &sql, bindings);
        }
        let mut params = vec![];
        self.sql_args(bindings, &mut params)?;
        let query = self.sql_program(db, QUERY, sql, params, signal)?;
        let driver = self.named(DRIVER, "")?;
        self.obj_mut(driver)?.listener = query;
        let make = Member::new(
            FACTORY,
            "newCursor",
            "(Landroid/database/sqlite/SQLiteDatabase;Landroid/database/sqlite/SQLiteCursorDriver;Ljava/lang/String;Landroid/database/sqlite/SQLiteQuery;)Landroid/database/Cursor;",
        );
        let result = self.invoke(&make, &[factory, db, driver, edit, query], 0x72);
        if result.is_err() {
            self.storage.programs.remove(&query);
        }
        result
    }
    fn database_util(&mut self, db: u32, name: &str, args: &[u32]) -> Result<u64> {
        let (sql, bindings) = match (name, args) {
            ("queryNumEntries", [table])
            | ("queryNumEntries", [table, _])
            | ("queryNumEntries", [table, _, _]) => {
                let mut sql = format!("SELECT COUNT(*) FROM {}", self.sql_text(*table)?);
                let filter = self.sql_text(args.get(1).copied().unwrap_or(0))?;
                if !filter.is_empty() {
                    sql.push_str(" WHERE ");
                    sql.push_str(filter);
                }
                (sql, args.get(2).copied().unwrap_or(0))
            }
            ("longForQuery" | "stringForQuery", [query, bindings]) => {
                (self.sql_text(*query)?.to_owned(), *bindings)
            }
            _ => bail!("尚未支援此資料庫工具操作"),
        };
        ensure!(sql.len() <= 65536, "查詢過長");
        let mut params = vec![];
        self.sql_args(bindings, &mut params)?;
        let stmt = self.sql_program(db, STATEMENT, sql, params, 0)?;
        let method = if name == "stringForQuery" {
            "simpleQueryForString"
        } else {
            "simpleQueryForLong"
        };
        let result = self.program_api(stmt, method, &[]);
        self.storage.programs.remove(&stmt);
        result
    }
    fn program_api(&mut self, id: u32, name: &str, args: &[u32]) -> Result<u64> {
        if name == "close" {
            self.storage.programs.remove(&id);
            return Ok(0);
        }
        let Some(program) = self.storage.programs.get(&id) else {
            return self.exception(STATE, "陳述式已關閉");
        };
        if name == "clearBindings" {
            self.storage
                .programs
                .get_mut(&id)
                .unwrap()
                .params
                .fill(Cell::Null);
            return Ok(0);
        }
        if name.starts_with("bind") {
            let (&index, values) = args.split_first().context("缺少繫結位置")?;
            if index == 0 || index as usize > program.params.len() {
                return self.exception(
                    "Landroid/database/sqlite/SQLiteBindOrColumnIndexOutOfRangeException;",
                    "繫結位置越界",
                );
            }
            let cell = match (name, values) {
                ("bindNull", []) => Cell::Null,
                ("bindLong", [_, _]) => Cell::Integer(api::pair(values, 0)? as i64),
                ("bindDouble", [_, _]) => Cell::Real(f64::from_bits(api::pair(values, 0)?)),
                ("bindString" | "bindBlob", [0]) => return self.exception(ARG, "不可繫結空參照"),
                ("bindString" | "bindBlob", [v]) => self.sql_value(*v)?,
                _ => bail!("尚未支援此繫結操作"),
            };
            self.charge(value_size(&cell))?;
            self.storage.programs.get_mut(&id).unwrap().params[index as usize - 1] = cell;
            return Ok(0);
        }
        ensure!(
            args.is_empty() && self.obj(id)?.ty == STATEMENT,
            "尚未支援此陳述式方法"
        );
        let (db, sql, params) = (program.db, program.sql.clone(), program.params.clone());
        self.verify_statement(db, &sql)?;
        let conn = self.store_mut(db)?.connection()?;
        match name {
            "execute" | "executeInsert" | "executeUpdateDelete" => {
                let count = conn
                    .prepare_cached(&sql)?
                    .execute(params_from_iter(&params))?;
                Ok(match name {
                    "executeInsert" if count == 0 => u64::MAX,
                    "executeInsert" => conn.last_insert_rowid() as u64,
                    "executeUpdateDelete" => count as u64,
                    _ => 0,
                })
            }
            "simpleQueryForLong" | "simpleQueryForString" => {
                let result = conn
                    .prepare_cached(&sql)?
                    .query_row(params_from_iter(&params), |row| row.get::<_, Cell>(0));
                if matches!(result, Err(rusqlite::Error::QueryReturnedNoRows)) {
                    return self.exception(
                        "Landroid/database/sqlite/SQLiteDoneException;",
                        "查詢無資料",
                    );
                }
                let value = result?;
                if name == "simpleQueryForLong" {
                    return Ok(match value {
                        Cell::Integer(v) => v,
                        Cell::Real(v) => v as i64,
                        Cell::Text(v) => v.trim().parse().unwrap_or(0),
                        _ => 0,
                    } as u64);
                }
                let text = match value {
                    Cell::Null => return Ok(0),
                    Cell::Text(v) => v,
                    Cell::Integer(v) => v.to_string(),
                    Cell::Real(v) => v.to_string(),
                    Cell::Blob(_) => return self.exception(SQL_ERROR, "不能將二進位資料轉成字串"),
                };
                Ok(self.string(&text)?.into())
            }
            _ => bail!("尚未支援此陳述式操作"),
        }
    }
}
