//! 依 tests/android_native_smoke.py 產生的純 DEX 樣本測試，不需要執行外部 APK。
use super::*;

pub(super) fn fixture() -> Result<App> {
    let root = std::env::var_os("AOS_ANDROID_FIXTURES")
        .unwrap_or_else(|| "build/android-direct/fixtures".into());
    App::load(&Path::new(&root).join("control.apk"))
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_optional_class() -> Result<()> {
    let mut app = fixture()?;
    let ty = "Lorg/apache/http/params/BasicHttpParams;";
    app.package.metadata["target_sdk"] = json!(28);
    app.package.metadata["uses_libraries"] = json!([]);
    assert!(!app.provided(ty));
    let mut own = Class::default();
    own.parent = "Ljava/lang/Object;".into();
    app.classes.insert(ty.into(), (0, own));
    assert!(!app.subtype(ty.into(), "Lorg/apache/http/params/HttpParams;")?);
    app.package.metadata["uses_libraries"] = json!(["org.apache.http.legacy"]);
    assert!(app.provided(ty));
    assert!(app.subtype(ty.into(), "Lorg/apache/http/params/HttpParams;")?);
    assert!(!app.provided("Lorg/apache/http/Unknown;"));
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_binary_xml_bounds() -> Result<()> {
    let mut app = fixture()?;
    let manifest = package::read(&mut app.package.archive, "AndroidManifest.xml", 1024 * 1024)?;
    let valid = |data: &[u8]| xml::walk_layout(data, |_| Some(())).is_some();
    assert!(valid(&manifest));
    assert!(!valid(&manifest[..manifest.len() - 1]));
    let mut at = 8;
    let mut checked = 0;
    while at < manifest.len() {
        let data = &manifest[at..];
        let kind = u16::from_le_bytes(data[..2].try_into()?);
        let header = at + u16::from_le_bytes(data[2..4].try_into()?) as usize;
        if kind == 0x102 && checked == 0 {
            for (pos, bad) in [(8, 19u16), (10, 19), (12, 513), (8, u16::MAX)] {
                let mut altered = manifest.clone();
                altered[header + pos..header + pos + 2].copy_from_slice(&bad.to_le_bytes());
                assert!(!valid(&altered));
            }
            checked += 1;
        }
        if kind == 0x103 {
            let mut altered = manifest.clone();
            altered[header + 4] ^= 1;
            assert!(!valid(&altered));
            checked += 1;
            break;
        }
        at += u32::from_le_bytes(data[4..8].try_into()?) as usize;
    }
    assert_eq!(checked, 2);
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_event_limits() -> Result<()> {
    let mut app = fixture()?;
    assert_eq!(app.budget, STARTUP_WORK);
    app.started = std::time::Instant::now() - INPUT_TIME;
    app.tick()?;
    app.started = std::time::Instant::now() - STARTUP_TIME;
    assert!(app.tick().is_err());
    app.begin_input();
    assert_eq!(app.budget, INPUT_WORK);
    app.tick()?;
    app.started = std::time::Instant::now() - INPUT_TIME;
    assert!(app.tick().is_err());
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_permission_observer() -> Result<()> {
    let mut app = fixture()?;
    let owner = "Landroid/content/pm/PackageManager;";
    let id = app.named(owner, "")?;
    let cb = app.named(
        "Landroid/content/pm/PackageManager$OnPermissionsChangedListener;",
        "",
    )?;
    let method = |op| {
        Member::new(
            owner,
            op,
            "(Landroid/content/pm/PackageManager$OnPermissionsChangedListener;)V",
        )
    };
    let err = app
        .api(&method("addOnPermissionsChangeListener"), &[id, cb])
        .unwrap_err();
    let thrown = exceptions::thrown_id(&err).context("預期權限例外")?;
    assert_eq!(app.obj(thrown)?.ty, "Ljava/lang/SecurityException;");
    app.api(&method("removeOnPermissionsChangeListener"), &[id, cb])?;
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_wake_permission() -> Result<()> {
    let mut app = fixture()?;
    let power = app.named(power::MANAGER, "")?;
    let tag = app.string("test")?;
    let lock = app.power_api(
        &Member::new(
            power::MANAGER,
            "newWakeLock",
            "(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;",
        ),
        &[power, 1, tag],
    )?;
    let err = app
        .power_api(&Member::new(power::LOCK, "acquire", "()V"), &[lock])
        .unwrap_err();
    let thrown = exceptions::thrown_id(&err).context("預期權限例外")?;
    assert_eq!(app.obj(thrown)?.ty, "Ljava/lang/SecurityException;");
    assert_eq!(
        app.power_api(&Member::new(power::LOCK, "isHeld", "()Z"), &[lock])?,
        0
    );
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_inherited_fields() -> Result<()> {
    let mut app = fixture()?;
    let mut parent = Class::default();
    let mut child = Class {
        parent: "LParent;".into(),
        interfaces: vec!["LConstants;".into()],
        ..Class::default()
    };
    let mut constants = Class::default();
    let p = Member::new("LParent;", "name", "Ljava/lang/String;");
    let shadow = Member::new("LChild;", "shadow", "I");
    parent.declared.insert(p.clone(), 4);
    parent
        .declared
        .insert(Member::new("LParent;", "shadow", "I"), 1);
    child
        .declared
        .insert(Member::new("LChild;", "name", "J"), 1);
    child.declared.insert(shadow.clone(), 1);
    constants
        .declared
        .insert(Member::new("LConstants;", "value", "I"), 0x19);
    for (name, class) in [
        ("LParent;", parent),
        ("LChild;", child),
        ("LConstants;", constants),
    ] {
        app.classes.insert(name.to_owned(), (0, class));
    }
    let child = app.named("LChild;", "")?;
    let text = app.string("父欄位")?;
    app.put_instance_field(child, &p, text.into())?;
    let resolved =
        app.resolve_dex_field(&Member::new("LChild;", "name", "Ljava/lang/String;"), false)?;
    assert_eq!(resolved, p);
    assert_eq!(
        app.obj(child)?.fields.get(&resolved),
        Some(&u64::from(text))
    );
    assert_eq!(app.resolve_dex_field(&shadow, false)?, shadow);
    assert_eq!(
        app.resolve_dex_field(&Member::new("LChild;", "value", "I"), true)?
            .owner,
        "LConstants;"
    );
    assert!(app.resolve_dex_field(&shadow, true).is_err());
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_shared_fields() -> Result<()> {
    let mut app = fixture()?;
    let (a, b) = (app.named("LExample;", "")?, app.named("LExample;", "")?);
    let key = Member::new("LExample;", "n", "I");
    let before = app.allocated;
    app.put_instance_field(a, &key, 1)?;
    let first = app.allocated;
    app.put_instance_field(b, &key.clone(), 2)?;
    let second = app.allocated;
    assert!(second - first < first - before);
    app.put_instance_field(a, &key, 3)?;
    assert_eq!(app.allocated, second);
    let (ka, va) = app.obj(a)?.fields.get_key_value(&key).unwrap();
    let (kb, vb) = app.obj(b)?.fields.get_key_value(&key).unwrap();
    assert!(Rc::ptr_eq(ka, kb));
    assert_eq!((*va, *vb), (3, 2));
    app.put_instance_field(b, &Member::new("LExample;", "n", "J"), 4)?;
    app.put_instance_field(b, &Member::new("LParent;", "n", "I"), 5)?;
    assert_eq!(app.obj(b)?.fields.len(), 3);
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_reachability() -> Result<()> {
    let mut app = fixture()?;
    let value = app.string("資料")?;
    let fence = Member::new(
        "Ljava/lang/ref/Reference;",
        "reachabilityFence",
        "(Ljava/lang/Object;)V",
    );
    for reference in [0, value] {
        assert_eq!(app.invoke(&fence, &[reference], 0x71)?, 0);
    }
    assert_eq!(app.obj(value)?.text, "資料");
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_wide_interfaces() -> Result<()> {
    let mut app = fixture()?;
    let mut cls = Class::default();
    for i in 0..180 {
        let name = format!("LI{i};");
        let mut edge = Class::default();
        edge.interfaces.push("LShared;".into());
        app.classes.insert(name.clone(), (0, edge));
        cls.interfaces.push(name);
    }
    app.classes.insert("LShared;".into(), (0, Class::default()));
    app.classes.insert("LImpl;".into(), (0, cls));
    assert!(app.subtype("LImpl;".into(), "LI10;")?);
    assert!(!app.ancestry.contains_key("LImpl;"));
    assert!(!app.subtype("LImpl;".into(), "LNotHere;")?);
    assert_eq!(app.ancestry["LImpl;"].len(), 182);
    assert!(app.subtype("LImpl;".into(), "LShared;")?);
    assert!(app.subtype("[LImpl;".into(), "[LI179;")?);
    assert!(!app.subtype("[LImpl;".into(), "[LOther;")?);
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_many_offsets() -> Result<()> {
    let mut app = fixture()?;
    let owner = "LManyFields;";
    let mut cls = Class::default();
    for i in 0..=32768 {
        cls.declared
            .insert(Member::new(owner, &format!("field{i}"), "I"), 1);
    }
    app.classes.insert(owner.to_owned(), (0, cls));
    let mut fields = vec![];
    for i in 0..=32768 {
        let field = app.named("Ljava/lang/reflect/Field;", "")?;
        app.bind_member(field, Member::new(owner, &format!("field{i}"), "I"))?;
        fields.push(field);
        if i == 32768 {
            assert!(app.field_offset(field).is_err());
        } else {
            assert_eq!(app.field_offset(field)?, 8 * (i + 1) as u64);
        }
    }
    for i in [0, 4096, 32767] {
        assert_eq!(app.field_offset(fields[i])?, (i + 1) as u64 * 8);
    }
    let wrong = app.named("Ljava/lang/Object;", "")?;
    assert!(
        app.atomic_field("getInt", "(Ljava/lang/Object;J)I", &[0, wrong, 8, 0])
            .is_err()
    );
    assert_eq!(app.offset_index.len(), 32768);
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_primitive_offsets() -> Result<()> {
    let mut app = fixture()?;
    let owner = "LRecord;";
    let mut cls = Class::default();
    for ty in ["Z", "B", "C", "S", "F", "D"] {
        cls.declared.insert(Member::new(owner, ty, ty), 1);
    }
    app.classes.insert(owner.to_owned(), (0, cls));
    let id = app.named(owner, "")?;
    for (kind, ty, expected) in [
        ("Boolean", "Z", 1u64),
        ("Byte", "B", 0xffff_ff81),
        ("Short", "S", 0xffff_8081),
        ("Char", "C", 0x8081),
        ("Float", "F", 0x0123_8081),
        ("Double", "D", 0x4567_89ab_0123_8081),
    ] {
        let field = app.named("Ljava/lang/reflect/Field;", ty)?;
        app.bind_member(field, Member::new(owner, ty, ty))?;
        let index = app.field_offset(field)? as u32;
        assert!(index != 0 && index.is_multiple_of(8));
        assert!(
            app.atomic_field("getInt", "(Ljava/lang/Object;J)I", &[0, id, index + 1, 0])
                .is_err()
        );
        if ty == "B" {
            app.atomic_field(
                "putInt",
                "(Ljava/lang/Object;JI)V",
                &[0, id, index & !3, 0, 0xaabbccff],
            )?;
            assert_eq!(
                app.atomic_field("getInt", "(Ljava/lang/Object;J)I", &[0, id, index & !3, 0])?,
                255
            );
            assert_eq!(
                app.atomic_field("getByte", "(Ljava/lang/Object;J)B", &[0, id, index, 0])?,
                u32::MAX as u64
            );
            assert_eq!(
                app.atomic_field("getInt", "(Ljava/lang/Object;J)I", &[0, id, index - 8, 0])?,
                1
            );
        }
        let mut args = vec![0, id, index, 0, 0x0123_8081];
        if ty == "D" {
            args.push(0x4567_89ab);
        }
        app.atomic_field(
            &format!("put{kind}"),
            &format!("(Ljava/lang/Object;J{ty})V"),
            &args,
        )?;
        assert_eq!(
            app.atomic_field(
                &format!("get{kind}Volatile"),
                &format!("(Ljava/lang/Object;J){ty}"),
                &args[..4]
            )?,
            expected
        );
        assert!(
            app.atomic_field(
                "getObject",
                "(Ljava/lang/Object;J)Ljava/lang/Object;",
                &args[..4]
            )
            .is_err()
        );
    }
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_atomic_arrays() -> Result<()> {
    let mut app = fixture()?;
    let a = app.array("[Ljava/lang/String;", 2)?;
    let value = app.string("資料")?;
    let cas = "(Ljava/lang/Object;JLjava/lang/Object;Ljava/lang/Object;)Z";
    let get = "(Ljava/lang/Object;J)Ljava/lang/Object;";
    assert_eq!(
        app.atomic_field("compareAndSwapObject", cas, &[0, a, 0, 0, 0, value])?,
        1
    );
    assert_eq!(
        app.atomic_field("compareAndSwapObject", cas, &[0, a, 0, 0, 0, 0])?,
        0
    );
    assert_eq!(
        app.atomic_field("getObjectVolatile", get, &[0, a, 0, 0])?,
        value as u64
    );
    assert!(
        app.atomic_field("compareAndSwapObject", cas, &[0, a, 4, 0, 0, a])
            .is_err()
    );
    for (lo, hi) in [(1, 0), (8, 0), (0, 1)] {
        assert!(
            app.atomic_field("getObjectVolatile", get, &[0, a, lo, hi])
                .is_err()
        );
    }
    let b = app.array("[J", 2)?;
    assert_eq!(
        app.atomic_field(
            "getAndAddLong",
            "(Ljava/lang/Object;JJ)J",
            &[0, b, 8, 0, 1, 2]
        )?,
        0
    );
    assert_eq!(
        app.atomic_field("getLongVolatile", "(Ljava/lang/Object;J)J", &[0, b, 8, 0])?,
        0x200000001
    );
    assert_eq!(
        app.atomic_field("getLongVolatile", "(Ljava/lang/Object;J)J", &[0, b, 0, 0])?,
        0
    );
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_byte_array() -> Result<()> {
    let mut app = fixture()?;
    let before = app.allocated;
    let bytes = app.array("[B", 65536)?;
    assert!(app.obj(bytes)?.items.is_empty());
    assert_eq!(app.obj(bytes)?.bytes.len(), 65536);
    assert_eq!(
        app.allocated - before,
        65536 + 2 + std::mem::size_of::<Object>()
    );
    assert!(app.array("[B", 4 * 1024 * 1024 + 1).is_err());
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_view_state() -> Result<()> {
    use std::mem::size_of;
    let mut app = fixture()?;
    let a = app.named("Landroid/view/View;", "")?;
    let b = app.named("Landroid/view/View;", "")?;
    let before = app.allocated;
    assert!(app.obj(a)?.view.is_none());
    assert_eq!(app.obj(a)?.color, None);
    assert_eq!(app.allocated, before);
    app.view_mut(a)?.color = Some(5);
    assert!(app.view_ids.contains(&a) && !app.view_ids.contains(&b));
    let once = app.allocated;
    app.view_mut(a)?.color = Some(7);
    assert_eq!(app.allocated, once);
    assert_eq!(app.obj(a)?.color, Some(7));
    assert_eq!(app.obj(b)?.color, None);
    assert!(app.obj(b)?.view.is_none());
    assert_eq!(
        app.allocated,
        before + size_of::<ViewState>() + VIEW_INDEX_BYTES
    );
    assert!(size_of::<Object>() < size_of::<ViewState>());
    eprintln!(
        "物件本體 {} 位元組，檢視狀態 {} 位元組",
        size_of::<Object>(),
        size_of::<ViewState>()
    );
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_resources() -> Result<()> {
    let mut app = fixture()?;
    let class = Some("Lorg/example/Direct;");
    assert_eq!(app.class_resource(class, "AndroidManifest.xml", false)?, 0);
    assert_eq!(app.class_resource(class, "/no-such-file", false)?, 0);
    let url = app.class_resource(class, "/AndroidManifest.xml", false)?;
    let path = app.apk_path(0)?;
    assert_eq!(
        app.obj(url)?.text,
        format!("jar:file:{path}!/AndroidManifest.xml")
    );
    let input = app.resource_url(url, "openStream", "()Ljava/io/InputStream;")?;
    let n = app.read_entry("available", "()I", &[input])?;
    assert_eq!(u64::from(n), app.package.manifest_bytes);
    assert_eq!(app.read_entry("read", "()I", &[input])?, 3);
    let zip = app.named("Ljava/util/zip/ZipFile;", "")?;
    let forbidden = app.string("/etc/hosts")?;
    assert!(
        app.zip_api("<init>", "(Ljava/lang/String;)V", &[zip, forbidden])
            .is_err()
    );
    let filename = app.string(&path)?;
    app.zip_api("<init>", "(Ljava/lang/String;)V", &[zip, filename])?;
    let dex = app.string("classes.dex")?;
    let entry = app.zip_api(
        "getEntry",
        "(Ljava/lang/String;)Ljava/util/zip/ZipEntry;",
        &[zip, dex],
    )?;
    let input = app.zip_api(
        "getInputStream",
        "(Ljava/util/zip/ZipEntry;)Ljava/io/InputStream;",
        &[zip, entry],
    )?;
    let buffer = app.array("[B", 10)?;
    assert_eq!(
        app.read_entry("read", "([BII)I", &[input, buffer, 2, 8])?,
        8
    );
    assert_eq!(
        &app.obj(buffer)?.bytes[2..],
        &[100, 101, 120, 10, 48, 51, 53, 0]
    );
    assert!(
        app.read_entry("read", "([BII)I", &[input, buffer, 2, 9])
            .is_err()
    );
    app.zip_api("close", "()V", &[zip])?;
    assert!(app.zip_api("size", "()I", &[zip]).is_err());
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_reflection() -> Result<()> {
    let mut app = fixture()?;
    let owner = "Lorg/example/Direct;";
    let ctor = app.reflect_executable(graphics::RECT, None, 0, true)?;
    let rect = app.invoke_method(ctor, 0, 0)?;
    assert_eq!(app.obj(rect)?.ty, graphics::RECT);
    let consumed_field = app.field_by_name(insets::TYPE.into(), "CONSUMED", false)?;
    let consumed = app.reflect_read(consumed_field, 0)?;
    let value = Member::new(insets::TYPE, "isConsumed", "()Z");
    assert_eq!(app.platform_call(&value, &[consumed])?, 1);
    let inputs = app.array("[Ljava/lang/Class;", 1)?;
    let rect_class = app.class_value(graphics::RECT)?;
    app.obj_mut(inputs)?.items[0] = rect_class;
    let constructor = app.reflect_executable(insets::TYPE, None, inputs, true)?;
    let args = app.array("[Ljava/lang/Object;", 1)?;
    app.obj_mut(args)?.items[0] = rect;
    let insets = app.invoke_method(constructor, 0, args)?;
    assert_eq!(app.platform_call(&value, &[insets])?, 0);
    assert!(
        app.reflect_method(graphics::RECT, "<init>", 0, true)
            .is_err()
    );
    let params = app.array("[Ljava/lang/Class;", 1)?;
    let view = app.class_value("Landroid/view/View;")?;
    app.obj_mut(params)?.items[0] = view;
    assert!(
        app.reflect_method(owner, "setContentView", params, false)
            .is_err()
    );
    let inherited = app.reflect_method(owner, "setContentView", params, true)?;
    assert_eq!(
        app.obj(inherited)?.member.as_ref().unwrap().owner,
        "Landroid/app/Activity;"
    );
    let input = app.string("字𝄞")?;
    let method = app.reflect_method("Ljava/lang/String;", "length", 0, false)?;
    let result = app.invoke_method(method, input, 0)?;
    assert_eq!(app.obj(result)?.scalar, 3);
    assert!(app.invoke_method(method, 0, 0).is_err());
    let int = app.class_value("I")?;
    app.obj_mut(params)?.items[0] = int;
    let convert = app.reflect_method("Ljava/lang/String;", "valueOf", params, true)?;
    app.obj_mut(params)?.items[0] = view;
    let args = app.array("[Ljava/lang/Object;", 1)?;
    app.obj_mut(args)?.items[0] = result;
    let output = app.invoke_method(convert, 0, args)?;
    assert_eq!(app.obj(output)?.text, "3");
    let version = app.field_by_name("Landroid/os/Build$VERSION;".into(), "SDK_INT", true)?;
    let level = app.reflect_read(version, 0)?;
    assert_eq!(app.obj(level)?.scalar, 28);
    let min = Member::new("Ljava/lang/Math;", "min", "(JJ)J");
    assert_eq!(
        app.api_wide(&min, &[0, 0x80000000, 42, 0])?,
        i64::MIN as u64
    );
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_collections() -> Result<()> {
    let mut app = fixture()?;
    let bits = Member::new("Ljava/lang/Float;", "floatToIntBits", "(F)I");
    assert_eq!(app.platform_call(&bits, &[0xffc12345])?, 0x7fc00000);
    let rotate = Member::new("Ljava/lang/Integer;", "rotateLeft", "(II)I");
    assert_eq!(app.platform_call(&rotate, &[1, u32::MAX])?, 0x80000000);
    let wide = "Landroid/util/SparseLongArray;";
    let a = app.named(wide, "")?;
    let mut op =
        |n: &str, s: &str, words: &[u32]| app.platform_call(&Member::new(wide, n, s), words);
    op("<init>", "()V", &[a])?;
    op("append", "(IJ)V", &[a, 7, 0, 0])?;
    op("append", "(IJ)V", &[a, u32::MAX, 0x76543210, 0xfedcba98])?;
    assert_eq!(op("valueAt", "(I)J", &[a, 0])?, 0xfedcba9876543210);
    assert_eq!(op("get", "(IJ)J", &[a, 1, 5, 3])?, (3u64 << 32) + 5);
    assert_eq!(op("indexOfKey", "(I)I", &[a, 0])?, u64::from(!1u32));
    op("delete", "(I)V", &[a, 7])?;
    assert_eq!(op("size", "()I", &[a])?, 1);
    let tree = "Ljava/util/TreeSet;";
    let set = app.named(tree, "")?;
    let x = app.string("乙")?;
    let y = app.string("一")?;
    let dup = app.string("乙")?;
    let input = app.array("[Ljava/lang/String;", 2)?;
    app.obj_mut(input)?.items.copy_from_slice(&[x, y]);
    let list = app.api(
        &Member::new(
            "Ljava/util/Arrays;",
            "asList",
            "([Ljava/lang/Object;)Ljava/util/List;",
        ),
        &[input],
    )?;
    let dst = app.array("[Ljava/lang/String;", 0)?;
    let copy = app.invoke(
        &Member::new(
            "Ljava/util/List;",
            "toArray",
            "([Ljava/lang/Object;)[Ljava/lang/Object;",
        ),
        &[list, dst],
        0x72,
    )? as u32;
    assert_eq!(app.obj(copy)?.ty, "[Ljava/lang/String;");
    assert_eq!(app.obj(copy)?.items, [x, y]);
    app.obj_mut(copy)?.items[0] = 0;
    assert_eq!(app.obj(input)?.items, [x, y]);
    let add = Member::new(tree, "add", "(Ljava/lang/Object;)Z");
    for (i, ok) in [(x, 1), (y, 1), (dup, 0)] {
        assert_eq!(app.platform_call(&add, &[set, i])?, ok);
    }
    assert_eq!(app.obj(set)?.items, [y, x]);
    let json = app.named("Lorg/json/JSONArray;", "")?;
    app.json_array("<init>", "(Ljava/util/Collection;)V", &[json, set])?;
    assert_eq!(app.obj(json)?.text, r#"["一","乙"]"#);
    let item = app.json_array("getString", "(I)Ljava/lang/String;", &[json, 1])?;
    assert_eq!(app.obj(item)?.text, "乙");
    Ok(())
}
#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_matrix_and_rect() -> Result<()> {
    let mut app = fixture()?;
    let a = app.named(graphics::MATRIX, "")?;
    let f = f32::to_bits;
    let points = app.array("[F", 2)?;
    app.obj_mut(points)?.items = vec![f(2.), f(1.)];
    let mut op = |n: &str, s: &str, words: &[u32]| {
        app.platform_call(&Member::new(graphics::MATRIX, n, s), words)
    };
    op("<init>", "()V", &[a])?;
    op("setTranslate", "(FF)V", &[a, f(5.), f(4.)])?;
    op("postScale", "(FF)Z", &[a, f(2.), f(3.)])?;
    op("mapPoints", "([F)V", &[a, points])?;
    assert_eq!(app.obj(points)?.items, [f(14.), f(15.)]);
    let rect = app.named(graphics::RECT, "")?;
    let mut op = |n: &str, s: &str, words: &[u32]| {
        app.platform_call(&Member::new(graphics::RECT, n, s), words)
    };
    op("<init>", "(IIII)V", &[rect, 1, 2, 10, 17])?;
    assert_eq!(op("contains", "(II)Z", &[rect, 1, 2])?, 1);
    assert_eq!(op("contains", "(II)Z", &[rect, 10, 5])?, 0);
    assert_eq!(op("height", "()I", &[rect])?, 15);
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_class_cache() -> Result<()> {
    let mut app = fixture()?;
    let name = "Lorg/example/Direct;";
    app.initialize(name)?;
    let id = app.class_value(name)?;
    let state = Member::new(name, "state", "I");
    app.statics.insert(state.clone(), 37);
    // 依序填滿宣告快取並觸發實際重載。
    app.class_order.retain(|(s, _)| s != name);
    app.classes.remove(name);
    app.class_bytes = app.class_order.iter().map(|p| p.1).sum();
    for i in app.class_order.len()..CLASS_CACHE_COUNT {
        let dummy = format!("Ltest/{i};");
        let class = Class::default();
        let bytes = class.cache_bytes(&dummy);
        app.class_order.push_back((dummy.clone(), bytes));
        app.class_bytes += bytes;
        app.classes.insert(dummy, (0, class));
    }
    let active = app.class_order.front().unwrap().0.clone();
    app.class(&active)?;
    app.class(name)?;
    app.initialize(name)?;
    assert!(app.classes.contains_key(&active));
    assert_eq!(app.classes.len(), CLASS_CACHE_COUNT);
    assert_eq!(app.class_order.len(), CLASS_CACHE_COUNT);
    assert_eq!(
        app.class_bytes,
        app.class_order.iter().map(|p| p.1).sum::<usize>()
    );
    assert!(app.class_bytes <= CLASS_CACHE_BYTES && app.class_evictions > 0);
    assert_eq!(app.class_value(name)?, id);
    assert_eq!(app.static_field(&state)?, 37);
    Ok(())
}

#[test]
#[ignore = "需先產生 assets.apk"]
fn fixture_asset_lines() -> Result<()> {
    let root = std::env::var_os("AOS_ANDROID_FIXTURES")
        .unwrap_or_else(|| "build/android-direct/fixtures".into());
    let mut app = App::load(&Path::new(&root).join("assets.apk"))?;
    let ctx = app.named("Landroid/app/Activity;", "")?;
    let mgr = app.api(
        &Member::new(
            "Landroid/app/Activity;",
            "getAssets",
            "()Landroid/content/res/AssetManager;",
        ),
        &[ctx],
    )?;
    assert!(app.asset_file("/text.txt")?.is_none());
    assert!(app.asset_file("../classes.dex")?.is_none());
    assert_eq!(
        app.asset_names("palette", false)?,
        ["a.dat", "b.dat", "nested"]
    );
    let key = app.string("text.txt")?;
    let stream = app.asset_api(
        "open",
        "(Ljava/lang/String;)Ljava/io/InputStream;",
        &[mgr, key],
    )?;
    let mut id = stream;
    for (ty, sig) in [
        ("Ljava/io/BufferedInputStream;", "(Ljava/io/InputStream;)V"),
        ("Ljava/io/InputStreamReader;", "(Ljava/io/InputStream;)V"),
        ("Ljava/io/BufferedReader;", "(Ljava/io/Reader;)V"),
    ] {
        let reader = app.named(ty, "")?;
        app.api(&Member::new(ty, "<init>", sig), &[reader, id])?;
        id = reader;
    }
    let read = Member::new(
        "Ljava/io/BufferedReader;",
        "readLine",
        "()Ljava/lang/String;",
    );
    for expected in [
        "a".repeat(65535),
        String::new(),
        "分頁".into(),
        "結尾".into(),
    ] {
        let line = app.api(&read, &[id])?;
        assert_eq!(app.obj(line)?.text, expected);
    }
    assert_eq!(app.api(&read, &[id])?, 0);
    app.api(
        &Member::new("Ljava/io/BufferedReader;", "close", "()V"),
        &[id],
    )?;
    assert!(!app.asset_streams.contains_key(&stream));
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_animator_frames() -> Result<()> {
    let mut app = fixture()?;
    let ty = "Landroid/animation/ValueAnimator;";
    let op = |name, sig| Member::new(ty, name, sig);
    let values = app.array("[F", 2)?;
    app.obj_mut(values)?.items = vec![1f32.to_bits(), 5f32.to_bits()];
    let id = app.animator_api(
        &op("ofFloat", "([F)Landroid/animation/ValueAnimator;"),
        &[values],
    )? as u32;
    let start = op("start", "()V");
    let active = op("isStarted", "()Z");
    app.animator_api(&start, &[id])?;
    app.animator_api(&op("cancel", "()V"), &[id])?;
    app.animator_api(&start, &[id])?;
    app.finish_animator(id, 1, false)?;
    assert_eq!(app.animator_api(&active, &[id])?, 1);
    app.frame_callbacks()?;
    assert_eq!(app.animator_api(&active, &[id])?, 0);
    let final_value =
        app.animator_api(&op("getAnimatedValue", "()Ljava/lang/Object;"), &[id])? as u32;
    assert_eq!(app.obj(final_value)?.scalar, 5f32.to_bits() as u64);
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_configuration() -> Result<()> {
    let mut app = fixture()?;
    let ty = configuration::TY;
    let get = Member::new(
        "Landroid/content/res/Resources;",
        "getConfiguration",
        "()Landroid/content/res/Configuration;",
    );
    let res = app.named(&get.owner, "")?;
    let current = app.api(&get, &[res])?;
    assert_eq!(current, app.api(&get, &[res])?);
    let copy = app.named(ty, "")?;
    app.api(
        &Member::new(ty, "<init>", "(Landroid/content/res/Configuration;)V"),
        &[copy, current],
    )?;
    assert_ne!(current, copy);
    assert_eq!(app.configuration_changes(current, copy, true)?, 0);
    let delta = app.named(ty, "")?;
    let field = |name: &str| Member::new(ty, name, "I");
    for (key, value) in [
        ("screenLayout", 0x80),
        ("uiMode", 0x20),
        ("screenWidthDp", 0),
        ("screenHeightDp", 640),
        ("colorMode", 2),
    ] {
        app.obj_mut(delta)?.fields.insert(field(key), value);
    }
    let check = |name: &str| Member::new(ty, name, "(Landroid/content/res/Configuration;)I");
    let flags = 0x2000 | 0x200 | 0x400 | 0x4000;
    assert_eq!(app.api(&check("diff"), &[current, delta])?, flags);
    assert_eq!(app.obj(current)?.fields, app.obj(copy)?.fields);
    assert_eq!(app.api(&check("updateFrom"), &[current, delta])?, flags);
    let fields = &app.obj(current)?.fields;
    // 僅更新版面方向，不可丟失明確指定的非圓形螢幕位元。
    assert_eq!(app.obj(copy)?.fields[&field("screenLayout")], 0x100 | 0x62);
    assert_eq!(fields[&field("screenLayout")], 0x100 | 0xa2);
    assert_eq!(fields[&field("uiMode")], 0x21);
    assert_eq!(fields[&field("screenWidthDp")], WIDTH as u64);
    assert_eq!(fields[&field("screenHeightDp")], 640);
    assert_eq!(app.configuration_changes(current, current, true)?, 0);
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_work_queue() -> Result<()> {
    let mut app = fixture()?;
    let thread = "Ljava/lang/Thread;";
    let local = app.named("Ljava/lang/ThreadLocal;", "")?;
    let main = app.current_thread()?;
    let task = app.named(thread, "")?;
    let name = app.string("worker")?;
    app.api(
        &Member::new(
            thread,
            "<init>",
            "(Ljava/lang/Runnable;Ljava/lang/String;)V",
        ),
        &[task, 0, name],
    )?;
    app.thread_local("set", &[local, main])?;
    let handler = app.named("Landroid/os/Handler;", "")?;
    let start = Member::new(thread, "start", "()V");
    app.api(&start, &[task])?;
    let post = Member::new(
        "Landroid/os/Handler;",
        "postAtFrontOfQueue",
        "(Ljava/lang/Runnable;)Z",
    );
    app.api(&post, &[handler, task])?;
    assert!(
        matches!(app.pending.front(),Some(concurrent::Task::Post(target,id)) if *target==handler && *id==task)
    );
    app.api(
        &Member::new(&post.owner, "removeCallbacks", "(Ljava/lang/Runnable;)V"),
        &[handler, task],
    )?;
    assert!(matches!(app.pending.front(),Some(concurrent::Task::Start(id)) if *id==task));
    app.running_thread = task;
    assert_eq!(app.thread_local("get", &[local])?, 0);
    app.thread_local("set", &[local, task])?;
    app.running_thread = 0;
    let alive = Member::new(thread, "isAlive", "()Z");
    assert_eq!(app.api(&alive, &[task])?, 1);
    app.idle()?;
    assert_eq!(app.api(&alive, &[task])?, 0);
    assert_eq!(app.thread_local("get", &[local])?, main);
    assert!(app.api(&start, &[task]).is_err());
    // 佇列可以跨畫格保留，第二批仍應依原本次序完整派送。
    for _ in 0..131 {
        app.pending.push_back(concurrent::Task::Post(handler, task));
    }
    app.idle()?;
    assert_eq!(app.pending.len(), 3);
    assert!(
        matches!(app.pending.front(),Some(concurrent::Task::Post(h,t)) if *h==handler && *t==task)
    );
    app.idle()?;
    assert!(app.pending.is_empty());
    let support = "Ljava/util/concurrent/locks/LockSupport;";
    for _ in 0..2 {
        app.api(
            &Member::new(support, "unpark", "(Ljava/lang/Thread;)V"),
            &[main],
        )?;
    }
    let park = Member::new(support, "park", "()V");
    app.api(&park, &[])?;
    assert!(app.api(&park, &[]).is_err());
    let signal = Member::new("Ljava/lang/Object;", "notifyAll", "()V");
    assert!(app.api(&signal, &[main]).is_err());
    app.monitor(main, true)?;
    app.api(&signal, &[main])?;
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_view_and_locale() -> Result<()> {
    let mut app = fixture()?;
    let displays = app.named(services::DISPLAYS, "")?;
    let pt = app.api(
        &Member::new(
            services::DISPLAYS,
            "getStableDisplaySize",
            "()Landroid/graphics/Point;",
        ),
        &[displays],
    )?;
    for (axis, value) in [("x", app.width), ("y", app.height)] {
        assert_eq!(
            app.obj(pt)?
                .fields
                .get(&Member::new("Landroid/graphics/Point;", axis, "I"))
                .copied(),
            Some(value as u64)
        );
    }
    let policy = app.named(services::POLICY, "")?;
    assert_eq!(
        app.api(
            &Member::new(services::POLICY, "getDeviceOwner", "()Ljava/lang/String;"),
            &[policy]
        )?,
        0
    );
    let view = "Landroid/view/View;";
    let id = app.named(view, "")?;
    app.view_mut(id)?.attached = true;
    app.tree_observer(id)?;
    app.api(&Member::new(view, "scrollBy", "(II)V"), &[id, u32::MAX, 13])?;
    assert_eq!(
        app.api(&Member::new(view, "getScrollX", "()I"), &[id])?,
        u32::MAX
    );
    assert_eq!(app.api(&Member::new(view, "getScrollY", "()I"), &[id])?, 13);
    assert!(app.observers.scrolled);
    app.dispatch_tree(&[])?;
    assert!(!app.observers.scrolled);
    app.set_touch_mode(true)?;
    assert_eq!(
        app.api(&Member::new(view, "isInTouchMode", "()Z"), &[id])?,
        1
    );
    let us = app.default_locale()?;
    let uk = app.static_field(&Member::new(
        configuration::LOCALE,
        "UK",
        configuration::LOCALE,
    ))? as u32;
    let list = app.named(configuration::LIST, "")?;
    let locales = app.array("[Ljava/util/Locale;", 3)?;
    app.obj_mut(locales)?.items = vec![uk, us, uk];
    app.api(
        &Member::new(configuration::LIST, "<init>", "([Ljava/util/Locale;)V"),
        &[list, locales],
    )?;
    assert_eq!(app.obj(list)?.items, vec![uk, us]);
    let tags = app.api(
        &Member::new(
            configuration::LIST,
            "toLanguageTags",
            "()Ljava/lang/String;",
        ),
        &[list],
    )?;
    assert_eq!(app.obj(tags)?.text, "en-GB,en-US");
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_values_and_arrays() -> Result<()> {
    let mut app = fixture()?;
    assert!(app.subtype("[Ljava/lang/String;".into(), "[Ljava/lang/Object;")?);
    assert!(app.subtype("[[I".into(), "[Ljava/lang/Object;")?);
    assert!(!app.subtype("[I".into(), "[Ljava/lang/Object;")?);
    assert!(!app.subtype("I".into(), "Ljava/lang/Object;")?);
    let constructors = app.reflect_constructors(graphics::RECT, true)?;
    assert!(app.obj(constructors)?.items.iter().any(|&id| {
        app.obj(id)
            .unwrap()
            .member
            .as_ref()
            .is_some_and(|m| m.owner == graphics::RECT && m.name == "<init>" && m.sig == "(IIII)V")
    }));
    let array = app.array("[J", 2)?;
    app.obj_mut(array)?.items = vec![1, 2];
    app.obj_mut(array)?.high_words = vec![3, 4];
    let copy = Member::new("Ljava/util/Arrays;", "copyOfRange", "([JII)[J");
    let subset = app.api(&copy, &[array, 1, 4])?;
    assert_eq!(app.obj(subset)?.items, [2, 0, 0]);
    assert_eq!(app.obj(subset)?.high_words, [4, 0, 0]);
    assert!(app.api(&copy, &[array, 3, 5]).is_err());
    assert!(app.api(&copy, &[array, 1, 0]).is_err());
    let number = app.named("Ljava/lang/Double;", "")?;
    app.obj_mut(number)?.scalar = (-2.375f64).to_bits();
    let args = app.array("[Ljava/lang/Object;", 1)?;
    app.obj_mut(args)?.items[0] = number;
    let fmt = app.string("%1$07.2f %%")?;
    let result = app.api(
        &Member::new(
            "Ljava/lang/String;",
            "format",
            "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;",
        ),
        &[fmt, args],
    )?;
    assert_eq!(app.obj(result)?.text, "-002.38 %");
    let long = "Ljava/lang/Long;";
    let text = app.api(
        &Member::new(long, "toString", "(JI)Ljava/lang/String;"),
        &[0, 1 << 31, 16],
    )?;
    assert_eq!(app.obj(text)?.text, "-8000000000000000");
    assert_eq!(
        app.api(
            &Member::new(long, "compareUnsigned", "(JJ)I"),
            &[0, 1 << 31, 0, 0]
        )?,
        1
    );
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_throwable() -> Result<()> {
    let mut app = fixture()?;
    let owner = "Ljava/lang/NullPointerException;";
    let cause = app.named(owner, "")?;
    let e = app.named(owner, "")?;
    app.call_stack
        .push(Member::new("LLib/Test;", "call", "()V"));
    app.api(&Member::new(owner, "<init>", "()V"), &[e])?;
    app.call_stack.clear();
    let get = Member::new(owner, "getStackTrace", "()[Ljava/lang/StackTraceElement;");
    let frames = app.api(&get, &[e])?;
    let top = app.obj(frames)?.items[0];
    let frame = "Ljava/lang/StackTraceElement;";
    for (method, text) in [("getClassName", "Lib.Test"), ("getMethodName", "call")] {
        let id = app.api(&Member::new(frame, method, "()Ljava/lang/String;"), &[top])?;
        assert_eq!(app.obj(id)?.text, text);
    }
    let set = Member::new(owner, "setStackTrace", "([Ljava/lang/StackTraceElement;)V");
    app.api(&set, &[e, frames])?;
    app.obj_mut(frames)?.items[0] = 0;
    assert!(app.api(&set, &[e, frames]).is_err());
    let snapshot = app.api(&get, &[e])?;
    assert_eq!(app.obj(snapshot)?.items, [top]);
    app.api(
        &Member::new(owner, "addSuppressed", "(Ljava/lang/Throwable;)V"),
        &[e, cause],
    )?;
    let suppressed = app.api(
        &Member::new(owner, "getSuppressed", "()[Ljava/lang/Throwable;"),
        &[e],
    )?;
    assert_eq!(app.obj(suppressed)?.items, [cause]);
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_size_and_png() -> Result<()> {
    let mut app = fixture()?;
    let view = "Landroid/view/View;";
    let id = app.named(view, "")?;
    app.api(
        &Member::new(view, "measure", "(II)V"),
        &[id, 0x40000020, 0x40000044],
    )?;
    assert_eq!(app.obj(id)?.measured, Some([32, 68]));
    let layout = Member::new(view, "layout", "(IIII)V");
    app.api(&layout, &[id, 7, 8, 39, 76])?;
    assert_eq!(app.obj(id)?.layout_rect, Some([7, 8, 32, 68]));
    assert!(app.api(&layout, &[id, 0, 0, 16384, 16384]).is_err());
    let mut pix = tiny_skia::Pixmap::new(2, 2).unwrap();
    pix.fill(tiny_skia::Color::from_rgba8(1, 2, 3, 255));
    let png = pix.encode_png()?;
    let image = app.cache_bitmap(41, &png)?;
    assert_eq!(image, app.cache_bitmap(41, &png)?);
    let read = Member::new("Landroid/graphics/Bitmap;", "getPixel", "(II)I");
    assert_eq!(app.api(&read, &[image, 1, 1])?, 0xff010203);
    assert!(app.api(&read, &[image, 1, 2]).is_err());
    let uri = Member::new(settings::SYSTEM, "CONTENT_URI", settings::URI);
    let first = app.static_field(&uri)?;
    assert_eq!(app.static_field(&uri)?, first);
    assert_eq!(app.obj(first as u32)?.text, "content://settings/system");
    Ok(())
}

#[test]
#[ignore = "需先產生 control.apk"]
fn fixture_uid_importance() -> Result<()> {
    let mut app = fixture()?;
    let ty = "Landroid/app/ActivityManager;";
    let am = app.named(ty, "")?;
    let get = Member::new(ty, "getUidImportance", "(I)I");
    let uid = app.process_uid();
    assert_eq!(app.api(&get, &[am, uid])?, 100);
    assert_eq!(app.api(&get, &[am, 999999])?, 1000);
    let obj = app.named("Ljava/lang/Object;", "")?;
    let add = Member::new(
        ty,
        "addOnUidImportanceListener",
        "(Landroid/app/ActivityManager$OnUidImportanceListener;I)V",
    );
    let remove = Member::new(
        ty,
        "removeOnUidImportanceListener",
        "(Landroid/app/ActivityManager$OnUidImportanceListener;)V",
    );
    app.api(&add, &[am, obj, 200])?;
    assert_eq!(app.services.importance_listeners.get(&obj), Some(&200));
    let pending = app.pending.len();
    app.notify_importance(uid, 1000, 300)?;
    assert_eq!(app.pending.len(), pending);
    app.notify_importance(uid, 300, 100)?;
    assert_eq!(app.pending.len(), pending + 1);
    app.api(&remove, &[am, obj])?;
    assert!(app.services.importance_listeners.is_empty());
    Ok(())
}

#[test]
#[ignore = "需先產生 all.apk"]
fn fixture_library_lookup() -> Result<()> {
    let root = std::env::var_os("AOS_ANDROID_FIXTURES")
        .unwrap_or_else(|| "build/android-direct/fixtures".into());
    let mut app = App::load(&Path::new(&root).join("all.apk"))?;
    let loader = app.package_loader()?;
    let system = app.system_loader()?;
    let abi = app.selected.context("缺少檢查用 ABI")?;
    let expected = format!("{}!/lib/{abi}/libpixel.so", app.apk_path(0)?);
    let found = app.find_native_library(loader, "pixel")?;
    assert_eq!(app.obj(found)?.text, expected);
    assert_eq!(app.find_native_library(loader, "../pixel")?, 0);
    assert_eq!(app.find_native_library(loader, "missing")?, 0);
    assert_eq!(app.find_native_library(system, "pixel")?, 0);
    assert!(app.native.is_empty());
    Ok(())
}
