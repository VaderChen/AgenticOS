package org.example.navigation;

import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.sqlite.SQLiteConstraintException;
import android.database.sqlite.SQLiteDatabase;
import android.database.sqlite.SQLiteException;
import android.database.sqlite.SQLiteOpenHelper;
import android.database.sqlite.SQLiteCursor;
import android.database.sqlite.SQLiteCursorDriver;
import android.database.sqlite.SQLiteQuery;
import android.database.sqlite.SQLiteQueryBuilder;
import android.database.sqlite.SQLiteStatement;
import android.os.CancellationSignal;
import android.os.OperationCanceledException;
import android.graphics.Bitmap;
import android.text.Editable;
import android.widget.EditText;
import java.lang.reflect.Array;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;

final class Storage extends SQLiteOpenHelper {
    int stage;
    Storage(Context context, int version) {
        super(context, "samples", null, version);
    }

    static void check(boolean value, String message) {
        if (!value) throw new IllegalStateException(message);
    }

    public void onConfigure(SQLiteDatabase db) {
        check(!db.inTransaction(), "配置不可在升版交易內");
        db.setMaxSqlCacheSize(32);
        boolean invalid = false;
        try {
            db.setMaxSqlCacheSize(101);
        } catch (IllegalStateException expected) {
            invalid = true;
        }
        check(invalid, "未限制陳述式快取");
        check(!db.enableWriteAheadLogging() && !db.isWriteAheadLoggingEnabled(), "記憶體資料庫不應使用 WAL");
        stage = 1;
    }
    public void onCreate(SQLiteDatabase db) {
        check(stage == 1 && db.inTransaction(), "建表順序");
        db.execSQL("CREATE TABLE entries(id INTEGER PRIMARY KEY, title TEXT UNIQUE NOT NULL, data BLOB, count INTEGER)");
        stage = 2;
    }
    public void onOpen(SQLiteDatabase db) {
        check(!db.inTransaction() && (stage == 1 || stage == 2), "開啟順序");
        SQLiteDatabase.CursorFactory plain = new SQLiteDatabase.CursorFactory() {
            public Cursor newCursor(SQLiteDatabase db, SQLiteCursorDriver driver, String table, SQLiteQuery query) {
                return new SQLiteCursor(driver, table, query);
            }
        };
        Cursor empty = db.rawQueryWithFactory(plain, "PRAGMA foreign_keys = ON", null, null);
        check(!empty.moveToFirst(), "設定連線後應回傳空游標");
        empty.close();
        Cursor setting = db.rawQuery("PRAGMA foreign_keys", null);
        check(setting.moveToFirst() && setting.getInt(0)==1, "外鍵限制未啟用");
        setting.close();
        stage = 3;
    }
    public void onUpgrade(SQLiteDatabase db, int oldVersion, int newVersion) {
        check(stage == 1 && oldVersion == 1 && newVersion == 2 && db.inTransaction(), "升版順序");
        db.execSQL("ALTER TABLE entries ADD COLUMN tag TEXT");
        stage = 2;
    }

    private enum Phase { FIRST, LAST }

    private static void graphicsAndText(Context context) {
        Bitmap image = Bitmap.createBitmap(2, 2, Bitmap.Config.RGB_565);
        int[] colors = {0xff00ff00, 0xff0000ff, 0xffff0000, 0xffffffff};
        image.setPixels(colors, 2, -2, 0, 0, 2, 2);
        int[] read = new int[4];
        image.getPixels(read, 0, 2, 0, 0, 2, 2);
        check(read[0] == colors[2] && read[3] == colors[1] &&
                !image.hasAlpha() && image.getByteCount() == 8, "像素順序");
        try {
            image.setPixels(colors, 0, -2, 0, 0, 2, 2);
            throw new IllegalStateException("超出像素範圍");
        } catch (ArrayIndexOutOfBoundsException expected) { }
        check(image.getPixel(0,0) == colors[2], "越界寫入改變舊資料");
        image.setPixel(0, 1, 0x00123456);
        check(image.getPixel(0,1) == 0xff103452, "RGB 565 色深");
        int[][] matrix = (int[][])Array.newInstance(int.class, 2, 3);
        matrix[0][1] = 8;
        check(matrix[1][1] == 0 && matrix[0][1] == 8, "陣列維度");
        check(Phase.valueOf("LAST") == Phase.LAST, "列舉查詢");
        check(StandardCharsets.UTF_8.equals(Charset.forName("utf8")) &&
                StandardCharsets.UTF_8.newEncoder().canEncode("A中") &&
                !StandardCharsets.ISO_8859_1.newEncoder().canEncode("中") &&
                "A中".getBytes(StandardCharsets.UTF_8).length == 4 &&
                "é".getBytes(StandardCharsets.ISO_8859_1)[0] == -23, "字集轉換");
        EditText editor = new EditText(context);
        editor.setEditableFactory(Editable.Factory.getInstance());
        editor.setText("A測");
        Editable buffer = editor.getText();
        buffer.append("試");
        buffer.replace(0,1,"B");
        check(editor.getText() == buffer && "B測試".equals(editor.getText().toString()), "可編輯文字");
        editor.setText((CharSequence)null);
        buffer.clear();
        check(editor.getText()!=buffer && editor.getText().length()==0, "更換文字緩衝區");
    }

    static final class TransactionEvents implements android.database.sqlite.SQLiteTransactionListener {
        String events="";
        boolean fail;
        public void onBegin(){events+="B";}
        public void onCommit(){events+="C";if(fail)throw new IllegalStateException("取消提交");}
        public void onRollback(){events+="R";}
    }
    static void verifyStatements(SQLiteDatabase db) {
        db.execSQL("CREATE TABLE binds(id INTEGER PRIMARY KEY, data BLOB, num INTEGER, note TEXT)");
        SQLiteStatement insert = db.compileStatement("INSERT INTO binds(data,num,note) VALUES(?,?,?)");
        insert.bindBlob(1, new byte[]{-1, 2});
        insert.bindLong(2, 5000000000L);
        insert.bindString(3, "標記");
        check(insert.executeInsert() == 1, "預備插入語句");
        insert.clearBindings();
        insert.bindNull(1);
        check(insert.executeInsert() == 2, "清除參數");
        insert.close();
        SQLiteStatement count = db.compileStatement("SELECT count(*) FROM binds WHERE data IS NULL");
        check(count.simpleQueryForLong() == 1, "預備純量查詢");
        check(android.database.DatabaseUtils.queryNumEntries(db,"binds")==2
            && android.database.DatabaseUtils.queryNumEntries(db,"binds","note=?",new String[]{"標記"})==1
            && android.database.DatabaseUtils.queryNumEntries(db,"binds","note=?",new String[]{"' OR 1=1 --"})==0
            && android.database.DatabaseUtils.longForQuery(db,"SELECT num FROM binds WHERE id=?",new String[]{"1"})==5000000000L
            && "標記".equals(android.database.DatabaseUtils.stringForQuery(db,"SELECT note FROM binds WHERE id=1",null)),"資料庫工具純量與查詢條件");
        count.close();
        SQLiteDatabase.CursorFactory factory = new SQLiteDatabase.CursorFactory() {
            public Cursor newCursor(SQLiteDatabase db, SQLiteCursorDriver driver, String table, SQLiteQuery query) {
                query.bindLong(1, 5000000000L);
                return new SQLiteCursor(driver, table, query);
            }
        };
        CancellationSignal signal = new CancellationSignal();
        String sql = "SELECT data, note FROM binds WHERE num=?";
        Cursor cursor = db.rawQueryWithFactory(factory, sql, new String[0], null, signal);
        check(cursor.moveToFirst() && cursor.getBlob(0)[0] == -1 &&
                "標記".equals(cursor.getString(1)) && !cursor.moveToNext(), "工廠繫結參數");
        cursor.close();
        signal.cancel();
        try {
            db.rawQueryWithFactory(factory, sql, new String[0], null, signal);
            throw new IllegalStateException("未拒絕已取消的查詢");
        } catch (OperationCanceledException expected) {}
        db.execSQL("DROP TABLE binds");
    }

    private static void atomicStorage(Context context) {
        java.io.File path=new java.io.File(context.getFilesDir(),"safe/transaction");
        android.util.AtomicFile file=new android.util.AtomicFile(path);
        try {
            check(file.getBaseFile().equals(path),"原子檔案路徑");
            java.io.FileOutputStream initial=file.startWrite();
            initial.write(8);
            file.finishWrite(initial);
            java.io.FileOutputStream canceled=file.startWrite();
            canceled.write(9);
            check(file.readFully()[0]==8,"暫存內容不可見");
            file.failWrite(canceled);
            check(file.readFully()[0]==8,"取消寫入保留原檔");
            java.io.FileInputStream original=file.openRead();
            java.io.FileOutputStream update=file.startWrite();
            update.write(new byte[]{11,12});
            file.finishWrite(update);
            check(original.read()==8 && file.readFully()[1]==12,"開啟中的舊檔與替換結果");
            original.close();
            file.delete();
            check(!path.exists() && path.getParentFile().delete(),"刪除原子檔案與測試目錄");
            try {file.openRead(); throw new AssertionError("不應開啟已刪除檔案");}
            catch(java.io.FileNotFoundException expected){}
        } catch(java.io.IOException e){throw new AssertionError(e);}
    }

    static void exercise(Context context) {
        SQLiteDatabase[] memory = new SQLiteDatabase[9];
        for (int i = 0; i < memory.length; i++) {
            memory[i] = SQLiteDatabase.create(null);
            memory[i].setVersion(i + 1);
        }
        for (int i = 0; i < memory.length; i++) {
            check(memory[i].getVersion() == i + 1, "多個記憶體資料庫隔離");
            memory[i].close();
        }
        atomicStorage(context);
        graphicsAndText(context);
        Storage helper = new Storage(context, 1);
        try {
            helper.setIdleConnectionTimeout(-1);
            throw new IllegalStateException("未拒絕負值閒置時間");
        } catch (IllegalArgumentException expected) {}
        helper.setIdleConnectionTimeout(0);
        SQLiteDatabase db = helper.getWritableDatabase();
        try {
            helper.setIdleConnectionTimeout(1);
            throw new AssertionError("開啟資料庫後不應接受閒置設定");
        } catch (IllegalStateException expected) {}
        check(helper.stage == 3 && db.getVersion() == 1 && helper.getReadableDatabase() == db, "連線與版本");
        verifyStatements(db);
        ContentValues row = new ContentValues();
        row.put("title", "測試'資料");
        row.put("data", new byte[]{-1, 0, 32});
        row.put("count", 5000000000L);
        long id = db.insertOrThrow("entries", null, row);
        check(id == 1 && db.insert("entries", null, row) == -1, "唯一鍵衝突");
        SQLiteQueryBuilder builder = new SQLiteQueryBuilder();
        builder.setTables("entries");
        builder.setDistinct(true);
        Cursor selected = builder.query(db, new String[]{"title"}, "id=?", new String[]{"1"},
                null, null, "id", "1");
        check("entries".equals(builder.getTables()) && selected.moveToFirst()
                && "測試'資料".equals(selected.getString(0)) && !selected.moveToNext(), "組合查詢與參數繫結");
        selected.close();
        try {
            db.insertOrThrow("entries", null, row);
            throw new IllegalStateException("未回報衝突");
        } catch (SQLiteConstraintException expected) { }
        TransactionEvents tx=new TransactionEvents();
        db.beginTransactionWithListener(tx);
        db.execSQL("DELETE FROM entries WHERE id=?", new Object[]{id});
        db.beginTransactionWithListenerNonExclusive(tx);
        db.endTransaction();
        db.setTransactionSuccessful();
        db.endTransaction();
        check("BBRR".equals(tx.events), "巢狀交易回滾通知");
        db.beginTransactionWithListener(tx);
        db.setTransactionSuccessful();
        db.endTransaction();
        check("BBRRBC".equals(tx.events), "提交通知");
        tx.fail=true;
        db.beginTransactionWithListener(tx);
        db.execSQL("DELETE FROM entries");
        db.setTransactionSuccessful();
        try {db.endTransaction();throw new AssertionError();} catch(IllegalStateException expected){}
        check(!db.inTransaction() && "BBRRBCBC".equals(tx.events), "提交回呼出錯須回滾");
        Cursor c = db.query("entries", null, "title=?", new String[]{"測試'資料"}, null, null, "id");
        check(c.getPosition() == -1 && c.getCount() == 1 && c.moveToFirst(), "巢狀回滾");
        check(c.getLong(c.getColumnIndexOrThrow("count")) == 5000000000L &&
                c.getBlob(c.getColumnIndex("data"))[0] == -1 &&
                "測試'資料".equals(c.getString(1)) && !c.moveToNext() && c.isAfterLast(), "游標資料型別");
        c.close();
        check(c.isClosed(), "關閉游標");
        db.beginTransaction();
        row.clear();
        row.put("title", "更新");
        row.putNull("data");
        String[] where = {String.valueOf(id)};
        check(db.update("entries", row, "id=?", where) == 1, "更新筆數");
        db.setTransactionSuccessful();
        db.endTransaction();
        helper.close();
        check(!db.isOpen(), "關閉連線");
        helper.setIdleConnectionTimeout(Long.MAX_VALUE);
        helper = new Storage(context, 2);
        db = helper.getReadableDatabase();
        c = db.rawQuery("SELECT title,data,tag FROM entries WHERE id=?", where);
        check(db.getVersion() == 2 && c.moveToNext() && "更新".equals(c.getString(0))
                && c.isNull(1) && c.isNull(2), "重開與升版");
        c.close();
        check(db.delete("entries", "id=?", where) == 1, "刪除筆數");
        try {
            db.execSQL("ATTACH DATABASE ':memory:' AS other");
            throw new IllegalStateException("不可掛接第二個資料庫");
        } catch (SQLiteException expected) { }
        Cursor mode = db.rawQuery("PRAGMA query_only=ON",null);
        mode.close();
        try {
            db.execSQL("INSERT INTO entries(title) VALUES('blocked')");
            check(false, "唯讀連線不可寫入");
        } catch(SQLiteException expected) { }
        db.rawQuery("PRAGMA query_only=OFF",null).close();
        db.execSQL("INSERT INTO entries(title) VALUES('ok')");
        java.io.File dbFile=context.getDatabasePath("samples");
        check(dbFile.equals(new java.io.File(db.getPath())) && dbFile.compareTo(new java.io.File(db.getPath()))==0 &&
            dbFile.hashCode()==(db.getPath().hashCode()^1234321),"檔案相等與雜湊");
        check(context.getDatabasePath("samples").getPath().equals(db.getPath()),"資料庫路徑");
        check(context.deleteDatabase("samples") && !context.deleteDatabase("samples"),"移除工作階段資料庫");
        Storage fresh = new Storage(context, 1);
        SQLiteDatabase replacement = fresh.getWritableDatabase();
        check(db.getVersion()==2 && replacement.getVersion()==1,"移除舊名稱後重新建立");
        helper.close();
        check(replacement.isOpen(),"舊連線關閉不得影響新資料庫");
        fresh.close();
        check(SQLiteDatabase.deleteDatabase(context.getDatabasePath("samples")),"依路徑移除");
        String path=dbFile.getPath();
        try{
            SQLiteDatabase.openDatabase(path,null,SQLiteDatabase.OPEN_READONLY);
            throw new AssertionError("開啟不存在的資料庫");
        }catch(android.database.sqlite.SQLiteCantOpenDatabaseException expected){}
        SQLiteDatabase rw=SQLiteDatabase.openDatabase(path,null,SQLiteDatabase.CREATE_IF_NECESSARY,null);
        rw.execSQL("CREATE TABLE flags(value INTEGER)");
        rw.execSQL("INSERT INTO flags VALUES(12)");
        SQLiteDatabase ro=SQLiteDatabase.openDatabase(path,null,SQLiteDatabase.OPEN_READONLY);
        check(ro.isReadOnly() && !rw.isReadOnly(),"讀寫旗標");
        try{
            ro.execSQL("UPDATE flags SET value=20");
            throw new AssertionError("唯讀更新");
        }catch(android.database.sqlite.SQLiteReadOnlyDatabaseException expected){}
        try{
            ro.compileStatement("DELETE FROM flags").executeUpdateDelete();
            throw new AssertionError("唯讀陳述式");
        }catch(android.database.sqlite.SQLiteReadOnlyDatabaseException expected){}
        rw.execSQL("UPDATE flags SET value=value+1");
        check(ro.compileStatement("SELECT value FROM flags").simpleQueryForLong()==13L,"唯讀讀取");
        rw.close();ro.close();
        check(SQLiteDatabase.deleteDatabase(dbFile),"刪除直接開啟的資料庫");
        SQLiteDatabase.OpenParams.Builder options=new SQLiteDatabase.OpenParams.Builder();
        options.setIdleConnectionTimeout(1700L).addOpenFlags(SQLiteDatabase.CREATE_IF_NECESSARY);
        SQLiteDatabase.OpenParams create=options.build();
        SQLiteDatabase.OpenParams read=options.removeOpenFlags(SQLiteDatabase.CREATE_IF_NECESSARY)
            .addOpenFlags(SQLiteDatabase.OPEN_READONLY).build();
        check(create.getOpenFlags()==SQLiteDatabase.CREATE_IF_NECESSARY &&
            create.getIdleConnectionTimeout()==1700L && read.getOpenFlags()==SQLiteDatabase.OPEN_READONLY,
            "開啟參數快照");
        SQLiteDatabase created=SQLiteDatabase.openDatabase(dbFile,create);
        created.setVersion(27);
        created.close();
        SQLiteDatabase reopened=SQLiteDatabase.openDatabase(dbFile,read);
        check(reopened.isReadOnly() && reopened.getVersion()==27,"以指定參數重開");
        reopened.close();
        check(SQLiteDatabase.deleteDatabase(dbFile),"刪除指定參數建立的資料庫");
    }
}
