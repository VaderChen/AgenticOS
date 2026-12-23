//! APK → 啟動類別 → 原生方法 → 桌面畫面。原生庫只在同架構的隔離子程序載入。
use super::{manifest_info as xml, package, *};
use dex::{Class, Dex, Member};
use std::{collections::HashMap, io::Write, rc::Rc};

const PLATFORM_SDK: u32 = 28;
mod accessibility;
mod activity;
mod adapters;
mod animator;
mod annotations;
mod api;
mod archive;
mod arrays;
#[cfg(test)]
mod asset_tests;
mod async_task;
mod audio;
mod big_decimal;
mod big_integer;
mod binding;
mod bit_set;
mod bitmap_factory;
mod broadcast;
mod bundle;
mod byte_buffer;
mod calendar;
mod certificates;
mod character;
mod charset;
mod cipher;
mod clip;
mod codec;
mod color_state;
#[cfg(test)]
mod compatibility_tests;
mod compile;
mod compound;
mod concurrent;
mod configuration;
mod constants;
mod content_provider;
mod data_stream;
mod database;
mod decoder;
mod dex;
mod dex_loader;
mod dialog;
mod digest;
mod display;
mod ec_spec;
mod enum_set;
mod exceptions;
mod files;
mod focus;
mod fragment;
mod frames;
mod gestures;
mod gl_matrix;
mod gradient;
mod graphics;
mod inet;
mod input_devices;
mod insets;
mod installed;
mod java_time;
mod jni;
mod jobs;
mod json_array;
mod key_spec;
mod layer_drawable;
mod layout_params;
mod legacy_http;
mod logging;
mod looper;
mod lru_cache;
mod media_codec;
mod media_session;
mod message_format;
mod native;
mod notifications;
mod observer;
mod parcel;
mod path_ops;
mod pattern;
mod pending_intent;
mod playback;
mod power;
mod preference;
mod progress;
mod properties;
mod provider;
mod random;
mod range;
mod reflection;
mod region;
mod render_node;
mod resources;
mod sax;
mod scrollbars;
mod scroller;
mod selection;
mod selector;
mod service_loader;
mod services;
mod settings;
mod shapes;
mod sparse;
mod storage;
mod streams;
mod strict_mode;
mod suggestions;
mod surface;
mod surface_view;
#[path = "../../../../linux/android/native/src/sysconf.rs"]
mod system_config;
mod text_layout;
mod text_style;
mod time_zone;
mod tls;
mod tls_session;
mod tween;
mod types;
mod uri;
mod vector;
mod view_config;
mod view_state;
mod view_stub;
mod web;
mod widget_measure;
mod xml_parser;
mod zip_stream;

fn u16at(b: &[u8], p: usize) -> Result<usize> {
    Ok(u16::from_le_bytes(b.get(p..p + 2).context("資料截斷")?.try_into()?) as usize)
}
fn u32at(b: &[u8], p: usize) -> Result<u32> {
    Ok(u32::from_le_bytes(
        b.get(p..p + 4).context("資料截斷")?.try_into()?,
    ))
}
const STREAM_TEXT_LIMIT: usize = 1024 * 1024;
const MEMORY_MIB: u32 = 512;
const CLASS_CACHE_COUNT: usize = 8192;
const CLASS_CACHE_BYTES: usize = 32 * 1024 * 1024;
const OBJECT_LIMIT: usize = jni::OBJECT_LIMIT;
// Compose 的首次組合會連續穿越多層 DEX 函式。深度與每次事件的指令配額分開限制。
const MAX_CALL_DEPTH: usize = 512;
const VIEW_INDEX_BYTES: usize = 16;
// 一般輸入和後續畫格共用同一工作量上限。
const INPUT_WORK: usize = 2_400_000;
// 首次畫格還須完成 Application、Activity、首次組合與清單項目的量測與排版。
const STARTUP_WORK: usize = INPUT_WORK * 2;
// 未最佳化建置在載入大量類別時較慢。僅放寬除錯建置的實際經過時間，工作量上限不變。
const TIME_FACTOR: u64 = if cfg!(debug_assertions) { 3 } else { 1 };
const STARTUP_TIME: std::time::Duration = std::time::Duration::from_secs(30 * TIME_FACTOR);
// 無桌面入口的套件初始化可能需要先掃描自身的模組。與獨立提供者共用一次性的上限。
const SERVICE_WORK: usize = INPUT_WORK * 4;
const SERVICE_TIME: std::time::Duration = STARTUP_TIME.saturating_mul(2);
const INPUT_TIME: std::time::Duration = std::time::Duration::from_secs(10 * TIME_FACTOR);
const WIDTH: u32 = 960;
const HEIGHT: u32 = 540;

// 平台欄位與 DEX 共用依完整簽章查詢的表。相同欄位的物件可以共享不可變鍵。
#[derive(Clone, Default, Debug, PartialEq)]
struct Fields(HashMap<Rc<Member>, u64>);
impl std::ops::Deref for Fields {
    type Target = HashMap<Rc<Member>, u64>;
    fn deref(&self) -> &Self::Target {
        &self.0
    }
}
impl std::ops::DerefMut for Fields {
    fn deref_mut(&mut self) -> &mut Self::Target {
        &mut self.0
    }
}
impl Fields {
    fn insert(&mut self, key: impl Into<Rc<Member>>, value: u64) -> Option<u64> {
        self.0.insert(key.into(), value)
    }
    fn extend<K: Into<Rc<Member>>>(&mut self, entries: impl IntoIterator<Item = (K, u64)>) {
        self.0
            .extend(entries.into_iter().map(|(k, v)| (k.into(), v)));
    }
}
impl FromIterator<(Member, u64)> for Fields {
    fn from_iter<I: IntoIterator<Item = (Member, u64)>>(entries: I) -> Self {
        let mut fields = Self::default();
        fields.extend(entries);
        fields
    }
}

#[derive(Default)]
struct Object {
    ty: String,
    fields: Fields,
    items: Vec<u32>,
    high_words: Vec<u32>,
    bytes: Vec<u8>,
    member: Option<Box<Member>>,
    text: String,
    id: u32,
    listener: u32,
    scalar: u64,
    base_context: u32,
    view: Option<Box<ViewState>>,
}

// 一般 DEX 物件、字串和陣列只保留核心欄位。讀取未設定的檢視屬性時
// 共用唯讀預設值，首次寫入才保留該物件自己的狀態並扣除配額。
#[derive(Default)]
struct ViewState {
    icons: compound::Icons,
    children: Vec<u32>,
    transitioning: Vec<u32>,
    detached_parent: u32,
    disappearing: bool,
    background: Option<u32>,
    foreground: u32,
    color: Option<u32>,
    image: u32,
    image_object: u32,
    image_scale: Option<u8>,
    tint: Option<u32>,
    tint_list: u32,
    tint_mode: u32,
    color_filter: u32,
    drawable_alpha: Option<u8>,
    tooltip: u32,
    key_listener: Option<u32>,
    on_key: u32,
    horizontal_text: bool,
    custom_editor: bool,
    omit_font_padding: bool,
    line_spacing: Option<(f32, f32)>,
    focus_listener: u32,
    edit_factory: u32,
    edit_buffer: u32,
    edit_owner: u32,
    horizontal: bool,
    draw_order: u32,
    screen_offset: [i32; 2],
    measured_by_parent: bool,
    custom_drawing_order: bool,
    gravity: Option<u32>,
    text_alignment: u32,
    auto_size: Option<std::sync::Arc<widget_measure::AutoSize>>,
    text_direction: u32,
    hidden: bool,
    invisible: bool,
    dialog: Option<(u32, u32)>,
    click: Option<(u32, String)>,
    touch: u32,
    touch_delegate: u32,
    gesture_exclusions: Vec<u32>,
    ime: u32,
    selection: Option<[u32; 2]>,
    watchers: Vec<u32>,
    movement: u32,
    no_links: bool,
    no_click_sound: bool,
    transition: u32,
    tags: HashMap<u32, u32>,
    ui: u32,
    window_ui: u32,
    ui_listener: u32,
    no_clip: u32,
    outline_provider: Option<u32>,
    clip_rect: Option<[i32; 4]>,
    description: u32,
    long_click: u32,
    hint: String,
    hint_color: Option<u32>,
    text_colors: [u32; 2],
    transformation: u32,
    disabled: bool,
    checked: bool,
    checked_listener: u32,
    notifying_checked: bool,
    adapter: u32,
    selected: bool,
    no_draw: bool,
    no_force_dark: bool,
    duplicate_parent: bool,
    child_states: bool,
    accessibility: u32,
    live_region: u32,
    stub: view_stub::Stub,
    text_paint: u32,
    pane_title: u32,
    heading: bool,
    screen_reader_focusable: bool,
    traversal_before: Option<u32>,
    traversal_after: Option<u32>,
    label_for: Option<u32>,
    attach_listeners: Vec<u32>,
    layout_listeners: Vec<u32>,
    last_layout: [u32; 4],
    attached: bool,
    spans: Vec<(u32, u32, u32, u32)>,
    bounds: [u32; 4],
    scroll: [u32; 2],
    viewport_axis: Option<usize>,
    scrollbars: [Option<bool>; 2],
    scrollbar_style: u32,
    edge_fade: [bool; 2],
    edge_length: Option<u32>,
    fixed_scrollbars: bool,
    scrollbar_fade: Option<std::time::Instant>,
    nested_scroll: bool,
    scroll_parent: Option<bool>,
    scroll_indicators: u32,
    scroll_listener: u32,
    overscroll: u32,
    last_size: [u32; 2],
    measured: Option<[u32; 2]>,
    layout_requested: bool,
    layout_rect: Option<[u32; 4]>,
    pending_edges: Option<[i32; 4]>,
    custom_touch: bool,
    focusable: u32,
    focusable_in_touch: bool,
    touch_blocks_focus: bool,
    descendant_focus: u32,
    layout_direction: Option<u32>,
    fits_system_windows: bool,
    pressed: bool,
    activated: bool,
    state_animator: u32,
    property_controller: u32,
    view_layer: u32,
    padding: [u32; 4],
    relative_padding: [Option<u32>; 2],
    backdrop: u32,
    drawable_callback: u32,
    drawable_dir: u32,
    mirror_rtl: bool,
    drawable_rect: u32,
    background_res: u32,
    insets_listener: u32,
    insets_pending: bool,
    insets_animation: u32,
    translation_callback: u32,
    content_capture: u32,
    layout_params: u32,
    hierarchy_listener: u32,
    accessibility_delegate: u32,
}

impl Object {
    // DEX byte[] 直接儲存位元組，只有取回暫存器時才做符號擴展。
    fn array_len(&self) -> usize {
        if self.ty == "[B" {
            self.bytes.len()
        } else {
            self.items.len()
        }
    }
}
impl std::ops::Deref for Object {
    type Target = ViewState;
    fn deref(&self) -> &ViewState {
        static EMPTY: std::sync::LazyLock<ViewState> = std::sync::LazyLock::new(ViewState::default);
        self.view.as_deref().unwrap_or_else(|| &EMPTY)
    }
}

impl Object {
    fn is_editor(&self) -> bool {
        self.custom_editor || self.ty == "Landroid/widget/EditText;"
    }
    fn is_toggle(&self) -> bool {
        matches!(
            self.ty.as_str(),
            "Landroid/widget/CheckBox;"
                | "Landroid/widget/Switch;"
                | "Landroid/widget/ToggleButton;"
        )
    }
}
struct App {
    locale: configuration::Locale,
    width: u32,
    height: u32,
    package: package::Package,
    selected: Option<&'static str>,
    native: HashMap<String, jni::Library>,
    link_attempts: usize,
    native_order: Vec<String>,
    // 載入和原生呼叫期間允許 JNI 回呼進入 DEX，但不能遞迴啟動同一個助手。
    native_active: std::collections::HashSet<String>,
    monitors: HashMap<u32, (u32, usize)>,
    dex: Vec<Dex>,
    sources: Vec<(usize, String)>,
    size: u64,
    classes: HashMap<String, (usize, Class)>,
    ancestry: HashMap<String, std::collections::HashSet<String>>,
    ancestry_bytes: usize,
    class_order: std::collections::VecDeque<(String, usize)>,
    class_bytes: usize,
    class_values: HashMap<String, u32>,
    interned: HashMap<String, u32>,
    boxed_integers: HashMap<(u8, u32), u32>,
    package_values: HashMap<String, u32>,
    annotations: HashMap<u32, annotations::Instance>,
    class_loader: u32,
    system_loader: u32,
    boot_loader: u32,
    runtime_loaders: Vec<u32>,
    delegated_loaders: HashMap<u32, u32>,
    asset_manager: u32,
    local_zips: HashMap<u32, Rc<std::cell::RefCell<files::Content>>>,
    asset_paths: HashMap<u32, Vec<(String, archive::AssetPath)>>,
    asset_streams: HashMap<u32, archive::AssetStream>,
    offsets: Vec<Rc<Member>>,
    offset_index: HashMap<Rc<Member>, u32>,
    methods: HashMap<Member, Rc<native::Method>>,
    method_order: std::collections::VecDeque<Member>,
    method_bytes: usize,
    method_evictions: usize,
    class_evictions: usize,
    statics: HashMap<Member, u64>,
    field_names: std::collections::HashSet<Rc<Member>>,
    initialized: std::collections::HashSet<String>,
    initialization_failed: std::collections::HashSet<String>,
    http_processors: HashMap<u32, legacy_http::Processor>,
    builders: HashMap<u32, dialog::Builder>,
    managed_dialogs: HashMap<(u32, u32), u32>,
    dialogs: Vec<(u32, u32, Option<u32>)>,
    objects: Vec<Object>,
    view_ids: std::collections::BTreeSet<u32>,
    table: Option<resources::Table>,
    runtime: u32,
    thread: u32,
    running_thread: u32,
    main_blocker: u32,
    nested_waits: u8,
    waits: std::collections::BTreeMap<u32, concurrent::Waiting>,
    platform_depth: usize,
    hierarchy_depth: usize,
    hashing: Vec<u32>,
    lock_holds: HashMap<(u32, u32, usize), u32>,
    threads: HashMap<u32, concurrent::ThreadState>,
    pools: HashMap<u32, concurrent::Pool>,
    periodic: HashMap<u32, concurrent::Periodic>,
    scheduled: std::collections::BTreeMap<(std::time::Instant, u32), u32>,
    activity_thread: u32,
    messenger_binders: HashMap<u32, u32>,
    thermal_listeners: HashMap<u32, u32>,
    wake_locks: HashMap<u32, power::WakeLock>,
    vm_policy: u32,
    thread_policies: HashMap<u32, u32>,
    looper: u32,
    loops: HashMap<u32, looper::Queue>,
    caches: HashMap<u32, lru_cache::Cache>,
    uncaught: u32,
    thread_group: u32,
    queue: u32,
    pending: std::collections::VecDeque<concurrent::Task>,
    permissions: Vec<(u32, u32, u32)>,
    application: u32,
    activity: u32,
    navigation: activity::Navigation,
    fragments: fragment::Fragments,
    animators: HashMap<u32, animator::State>,
    tweens: HashMap<u32, tween::Tween>,
    view_tweens: HashMap<u32, (u32, u32)>,
    gestures: HashMap<u32, gestures::Gesture>,
    zoom: HashMap<u32, gestures::Zoom>,
    scrollers: HashMap<u32, scroller::Motion>,
    frames: frames::Frames,
    graphics: graphics::Graphics,
    sparse: HashMap<u32, Vec<(i64, u64)>>,
    tree_ranges: HashMap<u32, arrays::SetRange>,
    view_config: u32,
    pattern_budget: usize,
    patterns: HashMap<String, regex::Regex>,
    root: u32,
    decor: u32,
    attached_views: Vec<u32>,
    observers: observer::Observers,
    window: u32,
    resolver: u32,
    lists: adapters::Lists,
    storage: database::Storage,
    services: services::Services,
    bindings: binding::Bindings,
    preference_ui: preference::Settings,
    activity_callbacks: HashMap<u32, Vec<u32>>,
    content_observers: Vec<(Vec<String>, bool, u32)>,
    window_token: u32,
    insets: u32,
    screen: u32,
    transitions: HashMap<u32, animator::transition::Transition>,
    async_tasks: HashMap<u32, async_task::Work>,
    media: HashMap<u32, media_session::Session>,
    audio: audio::Audio,
    codecs: media_codec::Codecs,
    window_focused: bool,
    window_handler: u32,
    xml_parsers: HashMap<u32, xml_parser::Parser>,
    typed_arrays: HashMap<u32, Vec<Option<xml::Attr>>>,
    theme: u32,
    delayed: Vec<(std::time::Instant, concurrent::Task)>,
    system_properties: u32,
    generated_pairs: usize,
    diagnostics: Vec<String>,
    last_reported_exception: Option<String>,
    loggers: HashMap<String, u32>,
    inherits_object: HashMap<Member, bool>,
    notice: String,
    clipboard: HashMap<u32, u32>,
    progress: HashMap<u32, progress::State>,
    focus: u32,
    file_observers: files::Observers,
    file_system: u32,
    entries: HashMap<String, files::Entry>,
    streams: HashMap<u32, files::Stream>,
    encoders: HashMap<u32, zip_stream::Writer>,
    zlib: HashMap<u32, zip_stream::Codec>,
    zip_readers: HashMap<u32, zip_stream::Entries>,
    keys: key_spec::KeyMap,
    digests: HashMap<u32, digest::State>,
    macs: HashMap<u32, digest::Mac>,
    providers: provider::Registry,
    web: web::State,
    tls: tls::State,
    string_units: HashMap<u32, Option<Vec<u16>>>,
    buffers: HashMap<u32, byte_buffer::Buffer>,
    preferences: HashMap<String, HashMap<String, preference::Stored>>,
    start_uptime: u64,
    start_elapsed: u64,
    started: std::time::Instant,
    event_timeout: std::time::Duration,
    down: Option<display::Press>,
    touch_mode: bool,
    insets_controller: u32,
    pixel_work: usize,
    string_work: usize,
    budget: usize,
    total_work: usize,
    allocated: usize,
    call_stack: Vec<Member>,
    traces: HashMap<u32, Rc<Vec<Member>>>,
    layout_dirty: bool,
    repositioned: std::collections::BTreeSet<u32>,
    in_layout: bool,
    depth: usize,
    calls: usize,
    peak_depth: usize,
}
fn descriptor(name: &str) -> String {
    format!("L{};", name.replace('.', "/"))
}

impl App {
    fn load(path: &Path) -> Result<Self> {
        ensure!(
            unsafe { libc::geteuid() } != 0,
            "請使用一般桌面帳號開啟 APK"
        );
        Self::from_package(package::Package::open(path)?)
    }
    fn from_package(mut package: package::Package) -> Result<Self> {
        let inv = package.inventory(false)?;
        let selected =
            package::select(&inv.abis, &inv.mismatches, host_abi(), false).or_else(|| {
                if !inv.abis.contains_key("armeabi-v7a") && !inv.abis.contains_key("armeabi") {
                    return None;
                }
                package::select(&inv.abis, &inv.mismatches, host_abi(), package::arm32())
            });
        ensure!(
            inv.libraries == 0 || selected.is_some(),
            "主機 {} 無可用的同架構原生庫，套件包含 {:?}，ARM32 原生支援 {}",
            host_abi(),
            inv.abis.keys(),
            package::arm32()
        );
        let mut sources = vec![];
        for (index, archive) in std::iter::once(&package.archive)
            .chain(package.splits.iter().map(|(_, a)| a))
            .enumerate()
        {
            for i in 1..=65 {
                let file = if i == 1 {
                    "classes.dex".to_owned()
                } else {
                    format!("classes{i}.dex")
                };
                if archive.index_for_name(&file).is_none() {
                    break;
                }
                ensure!(sources.len() < 64, "DEX 數量超限");
                sources.push((index, file));
            }
        }
        ensure!(!sources.is_empty(), "套件沒有 DEX，尚未支援純原生入口");
        Ok(Self {
            locale: Default::default(),
            width: WIDTH,
            height: HEIGHT,
            package,
            selected,
            native: HashMap::new(),
            link_attempts: 0,
            native_order: Vec::new(),
            native_active: Default::default(),
            monitors: HashMap::new(),
            dex: vec![],
            sources,
            size: 0,
            classes: HashMap::new(),
            ancestry: HashMap::new(),
            ancestry_bytes: 0,
            class_order: Default::default(),
            class_bytes: 0,
            class_values: HashMap::new(),
            interned: HashMap::new(),
            boxed_integers: HashMap::new(),
            package_values: HashMap::new(),
            annotations: HashMap::new(),
            class_loader: 0,
            system_loader: 0,
            boot_loader: 0,
            runtime_loaders: vec![],
            delegated_loaders: HashMap::new(),
            asset_manager: 0,
            local_zips: HashMap::new(),
            asset_paths: HashMap::new(),
            asset_streams: HashMap::new(),
            offsets: vec![],
            offset_index: Default::default(),
            methods: HashMap::new(),
            method_order: Default::default(),
            method_bytes: 0,
            method_evictions: 0,
            class_evictions: 0,
            statics: HashMap::new(),
            field_names: Default::default(),
            initialized: Default::default(),
            initialization_failed: Default::default(),
            http_processors: HashMap::new(),
            builders: HashMap::new(),
            managed_dialogs: HashMap::new(),
            dialogs: vec![],
            objects: vec![Object::default()],
            view_ids: Default::default(),
            table: None,
            runtime: 0,
            thread: 0,
            running_thread: 0,
            main_blocker: 0,
            nested_waits: 0,
            waits: Default::default(),
            platform_depth: 0,
            hierarchy_depth: 0,
            hashing: Vec::new(),
            lock_holds: HashMap::new(),
            threads: Default::default(),
            pools: HashMap::new(),
            scheduled: Default::default(),
            periodic: Default::default(),
            activity_thread: 0,
            messenger_binders: HashMap::new(),
            thermal_listeners: HashMap::new(),
            wake_locks: HashMap::new(),
            vm_policy: 0,
            thread_policies: HashMap::new(),
            looper: 0,
            loops: HashMap::new(),
            caches: HashMap::new(),
            uncaught: 0,
            thread_group: 0,
            queue: 0,
            pending: Default::default(),
            permissions: Vec::new(),
            application: 0,
            activity: 0,
            navigation: Default::default(),
            fragments: Default::default(),
            animators: HashMap::new(),
            tweens: HashMap::new(),
            view_tweens: HashMap::new(),
            gestures: HashMap::new(),
            zoom: HashMap::new(),
            scrollers: HashMap::new(),
            frames: Default::default(),
            graphics: Default::default(),
            sparse: HashMap::new(),
            tree_ranges: HashMap::new(),
            view_config: 0,
            pattern_budget: 0,
            patterns: HashMap::new(),
            root: 0,
            decor: 0,
            attached_views: vec![],
            observers: Default::default(),
            window: 0,
            resolver: 0,
            lists: Default::default(),
            storage: Default::default(),
            services: Default::default(),
            bindings: binding::Bindings::default(),
            preference_ui: Default::default(),
            activity_callbacks: HashMap::new(),
            content_observers: vec![],
            window_token: 0,
            insets: 0,
            screen: 0,
            transitions: Default::default(),
            async_tasks: Default::default(),
            media: HashMap::new(),
            audio: Default::default(),
            codecs: Default::default(),
            window_focused: false,
            window_handler: 0,
            theme: 0,
            xml_parsers: HashMap::new(),
            typed_arrays: HashMap::new(),
            delayed: vec![],
            system_properties: 0,
            generated_pairs: 0,
            diagnostics: vec![],
            last_reported_exception: None,
            loggers: HashMap::new(),
            inherits_object: HashMap::new(),
            notice: String::new(),
            clipboard: Default::default(),
            progress: Default::default(),
            focus: 0,
            file_observers: Default::default(),
            file_system: 0,
            entries: Default::default(),
            streams: Default::default(),
            encoders: Default::default(),
            zlib: Default::default(),
            zip_readers: Default::default(),
            keys: Default::default(),
            digests: Default::default(),
            macs: Default::default(),
            providers: Default::default(),
            web: Default::default(),
            tls: Default::default(),
            string_units: Default::default(),
            buffers: Default::default(),
            preferences: HashMap::new(),
            start_uptime: 0,
            start_elapsed: 0,
            started: std::time::Instant::now(),
            event_timeout: STARTUP_TIME,
            down: None,
            touch_mode: false,
            insets_controller: 0,
            pixel_work: 0,
            string_work: 0,
            budget: STARTUP_WORK,
            total_work: 0,
            allocated: 0,
            call_stack: Vec::new(),
            traces: HashMap::new(),
            layout_dirty: false,
            repositioned: Default::default(),
            in_layout: false,
            depth: 0,
            calls: 0,
            peak_depth: 0,
        })
    }
    fn begin_input(&mut self) {
        self.started = std::time::Instant::now();
        self.event_timeout = INPUT_TIME;
        self.budget = INPUT_WORK;
        self.pixel_work = 0;
        self.string_work = 0;
    }
    // 逐像素迴圈可能在每一點呼叫多個方法。只依本次事件已配置的圖面增加有限額度。
    fn pixel_budget(&mut self, pixels: usize) {
        let added = (pixels * 6).min((WIDTH * HEIGHT) as usize * 6 - self.pixel_work);
        self.pixel_work += added;
        self.budget += added;
    }
    fn tick(&mut self) -> Result<()> {
        ensure!(
            self.started.elapsed() < self.event_timeout,
            "程式超過單次事件執行時間"
        );
        self.budget = self
            .budget
            .checked_sub(1)
            .context("程式超過單次事件執行上限")?;
        self.total_work += 1;
        Ok(())
    }
    fn charge(&mut self, n: usize) -> Result<()> {
        self.allocated += n;
        ensure!(
            self.allocated <= MEMORY_MIB as usize * 1024 * 1024,
            "程式資料超過上限（{} 個物件，{} 位元組）",
            self.objects.len(),
            self.allocated
        );
        Ok(())
    }
    fn put_instance_field(&mut self, id: u32, key: &Member, value: u64) -> Result<()> {
        if let Some(slot) = self.obj_mut(id)?.fields.get_mut(key) {
            *slot = value;
            return Ok(());
        }
        // 首次寫入時才登錄，快取方法遭淘汰後，物件及其他 DEX 仍使用同一份鍵。
        let shared = if let Some(shared) = self.field_names.get(key) {
            shared.clone()
        } else {
            self.charge(
                key.name.len() + key.owner.len() + key.sig.len() + size_of::<Member>() + 48,
            )?;
            let shared = Rc::new(key.clone());
            self.field_names.insert(shared.clone());
            shared
        };
        self.charge(32)?;
        self.obj_mut(id)?.fields.insert(shared, value);
        Ok(())
    }
    fn obj(&self, id: u32) -> Result<&Object> {
        ensure!(id != 0, "空物件參照");
        self.objects.get(id as usize).context("物件編號越界")
    }
    fn obj_mut(&mut self, id: u32) -> Result<&mut Object> {
        ensure!(id != 0, "空物件參照");
        self.objects.get_mut(id as usize).context("物件編號越界")
    }
    fn view_mut(&mut self, id: u32) -> Result<&mut ViewState> {
        if self.obj(id)?.view.is_none() {
            // 依物件編號保存已有檢視狀態的物件。查找父節點不必掃描整個 DEX 堆積。
            self.charge(std::mem::size_of::<ViewState>() + VIEW_INDEX_BYTES)?;
            self.view_ids.insert(id);
        }
        Ok(self.obj_mut(id)?.view.get_or_insert_with(Box::default))
    }
    // 只有反射成員和欄位更新器需要完整的類別、名稱與原型，避免每個物件都預留三個字串。
    fn bind_member(&mut self, id: u32, key: Member) -> Result<()> {
        self.charge(
            std::mem::size_of::<Member>() + key.owner.len() + key.name.len() + key.sig.len(),
        )?;
        self.obj_mut(id)?.member = Some(Box::new(key));
        Ok(())
    }
    fn named(&mut self, ty: &str, text: &str) -> Result<u32> {
        ensure!(
            self.objects.len() < OBJECT_LIMIT,
            "程式物件數超過上限（{OBJECT_LIMIT}）"
        );
        ensure!(
            text.len()
                <= if ty == "Ljava/lang/String;" {
                    STREAM_TEXT_LIMIT
                } else {
                    65536
                },
            "物件文字大小超限"
        );
        self.charge(ty.len() + text.len() + std::mem::size_of::<Object>())?;
        let id = self.objects.len() as u32;
        self.objects.push(Object {
            ty: ty.to_owned(),
            text: text.to_owned(),
            ..Default::default()
        });
        Ok(id)
    }
    fn string(&mut self, value: &str) -> Result<u32> {
        self.named("Ljava/lang/String;", value)
    }
    // const-string、靜態常值及 String.intern 共用相同的工作階段物件，new String 仍獨立。
    fn intern(&mut self, value: &str, existing: Option<u32>) -> Result<u32> {
        if let Some(&id) = self.interned.get(value) {
            return Ok(id);
        }
        let id = match existing {
            Some(id) => id,
            None => self.string(value)?,
        };
        self.charge(48 + value.len())?;
        self.interned.insert(value.to_owned(), id);
        Ok(id)
    }
    fn array(&mut self, ty: &str, n: usize) -> Result<u32> {
        // 單一位元組陣列仍限制在 4 MiB。
        let limit = match ty {
            "[B" => 4 * 1024 * 1024,
            "[S" => 2 * 1024 * 1024,
            _ => 65536,
        };
        ensure!(
            ty.starts_with('[') && n <= limit,
            "陣列型別或長度超限 {ty}（{n}）"
        );
        let wide = matches!(ty, "[J" | "[D");
        self.charge(
            n * if wide {
                8
            } else if ty == "[B" {
                1
            } else {
                4
            },
        )?;
        let id = self.named(ty, "")?;
        if ty == "[B" {
            self.obj_mut(id)?.bytes = vec![0; n];
        } else {
            self.obj_mut(id)?.items = vec![0; n];
        }
        if wide {
            self.obj_mut(id)?.high_words = vec![0; n];
        }
        Ok(id)
    }
    fn instance(&mut self, ty: &str) -> Result<u32> {
        self.initialize(ty)?;
        self.named(ty, "")
    }
    fn optional_class(&self, ty: &str) -> bool {
        if types::legacy_info(ty, 0).is_none() {
            return false;
        }
        let metadata = &self.package.metadata;
        metadata["target_sdk"]
            .as_u64()
            .or_else(|| metadata["min_sdk"].as_u64())
            .unwrap_or(1)
            < 28
            || metadata["uses_libraries"]
                .as_array()
                .is_some_and(|libs| libs.iter().any(|name| name == "org.apache.http.legacy"))
    }
    fn provided(&self, ty: &str) -> bool {
        Self::platform(ty) || self.optional_class(ty)
    }
    fn platform(ty: &str) -> bool {
        ty == reflection::ATOMIC || ty == jni::MEMORY
            // 保留已接上桌面的 Activity 和舊版 Design 元件，其餘支援庫類別由套件的 DEX 解析。
            || ty.starts_with("Landroid/support/design/widget/")
            || (ty.starts_with("Landroid/") && !ty.starts_with("Landroid/support/"))
            || ty.starts_with("Ldalvik/system/")
            || ty.starts_with("Ljava/")
            || ty.starts_with("Ljavax/")
            || ty.starts_with("Lorg/json/")
            || ty.starts_with("Lorg/xml/sax/")
            || matches!(
                ty,
                "Lorg/xmlpull/v1/XmlPullParser;" | "Lorg/xmlpull/v1/XmlPullParserException;"
            )
            || matches!(
                ty,
                "Landroid/support/v7/app/AppCompatActivity;"
                    | "Landroidx/appcompat/app/AppCompatActivity;"
                    | "Landroidx/activity/ComponentActivity;"
                    | "Landroidx/fragment/app/FragmentActivity;"
            )
            || ty.starts_with('[')
    }
    fn class_value(&mut self, ty: &str) -> Result<u32> {
        if let Some(id) = self.class_values.get(ty) {
            return Ok(*id);
        }
        let id = self.named("Ljava/lang/Class;", ty)?;
        self.class_values.insert(ty.into(), id);
        Ok(id)
    }
    fn class(&mut self, ty: &str) -> Result<&(usize, Class)> {
        // 確實搜尋完所有 DEX 才能報連結例外。損毀的 DEX 與執行器錯誤照常回報。
        if self.find_class(ty)?.is_none() {
            return self.exception("Ljava/lang/NoClassDefFoundError;", ty);
        }
        self.classes.get(ty).context("類別快取失效")
    }
    fn find_class(&mut self, ty: &str) -> Result<Option<&(usize, Class)>> {
        if let Some((_, declaration)) = self.classes.get(ty) {
            declaration.reused.set(true);
        } else {
            for i in 0..self.sources.len().max(self.dex.len()) {
                self.ensure_package_dex(i)?;
                if let Some(at) = self.dex[i].find(ty) {
                    let class = self.dex[i]
                        .class(at)
                        .with_context(|| format!("無法讀取 {ty}"))?;
                    // 僅淘汰可從 DEX 重讀的宣告。初始化狀態、靜態欄位和類別身分各自保存。
                    // 已命中的宣告輪到淘汰時可再保留一輪，避免大量一次性初始化沖掉常用型別。
                    let charge = class.cache_bytes(ty);
                    ensure!(charge <= CLASS_CACHE_BYTES, "單一類別宣告超過快取配額");
                    while self.classes.len() >= CLASS_CACHE_COUNT
                        || self.class_bytes + charge > CLASS_CACHE_BYTES
                    {
                        let (oldest, bytes) =
                            self.class_order.pop_front().context("類別快取索引錯誤")?;
                        if self.classes[&oldest].1.reused.replace(false) {
                            self.class_order.push_back((oldest, bytes));
                            continue;
                        }
                        self.classes.remove(&oldest);
                        self.class_bytes = self
                            .class_bytes
                            .checked_sub(bytes)
                            .context("類別快取配額不符")?;
                        self.class_evictions += 1;
                    }
                    self.class_bytes += charge;
                    self.class_order.push_back((ty.to_owned(), charge));
                    self.classes.insert(ty.to_owned(), (i, class));
                    break;
                }
            }
        }
        Ok(self.classes.get(ty))
    }
    fn initialize(&mut self, ty: &str) -> Result<()> {
        if self.initialization_failed.contains(ty) {
            return self.exception("Ljava/lang/NoClassDefFoundError;", ty);
        }
        if self.provided(ty) || self.initialized.contains(ty) {
            return Ok(());
        }
        ensure!(self.depth < MAX_CALL_DEPTH, "類別初始化過深");
        ensure!(self.initialized.len() < 32_768, "初始化的類別過多");
        let clinit = Member::new(ty, "<clinit>", "()V");
        let (_, class) = self.class(ty)?;
        let init = class.methods.contains_key(&clinit);
        let parent = class.parent.clone();
        let fields = class.fields.clone();
        let strings = class.strings.clone();
        self.initialized.insert(ty.to_owned());
        self.charge(ty.len() + fields.len() * 144)?;
        for (key, s) in strings {
            let value = self.intern(&s, None)?;
            self.statics.insert(key, value.into());
        }
        self.statics.extend(fields);
        self.depth += 1;
        let result = (|| -> Result<()> {
            if !parent.is_empty() {
                self.initialize(&parent)?;
            }
            if init {
                self.call(clinit, &[])?;
            }
            Ok(())
        })();
        self.depth -= 1;
        if result.is_err() {
            self.initialization_failed.insert(ty.to_owned());
        }
        result
    }
    fn static_field(&mut self, key: &Member) -> Result<u64> {
        if key.owner == "Landroid/util/DisplayMetrics;"
            && key.sig == "I"
            && matches!(
                key.name.as_str(),
                "DENSITY_DEVICE_STABLE" | "DENSITY_DEVICE"
            )
        {
            return Ok(160);
        }
        if matches!(key.owner.as_str(), view_state::ABS | view_state::BASE)
            && key.name == "EMPTY_STATE"
            && key.sig == view_state::ABS
        {
            return self.empty_view_state().map(u64::from);
        }
        if let Some(v) = self.statics.get(key) {
            return Ok(*v);
        }
        if matches!(
            key.owner.as_str(),
            power::WORK
                | services::HANDLE
                | pending_intent::TYPE
                | bundle::BUNDLE
                | parcel::PERSIST
        ) && key.name == "CREATOR"
            && key.sig == "Landroid/os/Parcelable$Creator;"
        {
            let obj = self.named(&key.sig, &key.owner)?;
            self.statics.insert(key.clone(), obj.into());
            return Ok(obj.into());
        }
        if key.owner == "Ljavax/microedition/khronos/egl/EGL10;"
            && key.name == "EGL_DEFAULT_DISPLAY"
            && key.sig == "Ljava/lang/Object;"
        {
            return Ok(0);
        }
        if key.owner == "Ljavax/microedition/khronos/egl/EGL10;"
            && matches!(
                (key.name.as_str(), key.sig.as_str()),
                (
                    "EGL_NO_DISPLAY",
                    "Ljavax/microedition/khronos/egl/EGLDisplay;"
                ) | (
                    "EGL_NO_SURFACE",
                    "Ljavax/microedition/khronos/egl/EGLSurface;"
                ) | (
                    "EGL_NO_CONTEXT",
                    "Ljavax/microedition/khronos/egl/EGLContext;"
                )
            )
            || key.owner == "Landroid/opengl/EGL14;"
                && matches!(
                    (key.name.as_str(), key.sig.as_str()),
                    ("EGL_NO_DISPLAY", "Landroid/opengl/EGLDisplay;")
                        | ("EGL_NO_SURFACE", "Landroid/opengl/EGLSurface;")
                        | ("EGL_NO_CONTEXT", "Landroid/opengl/EGLContext;")
                )
        {
            let null_handle = self.named(&key.sig, "")?;
            self.statics.insert(key.clone(), null_handle.into());
            return Ok(null_handle.into());
        }
        if key.owner == accessibility::ACTION && key.sig == accessibility::ACTION {
            return self.standard_action(key);
        }
        if key.owner == "Landroid/view/View;"
            && key.sig == animator::PROPERTY
            && types::fields(&key.owner)
                .any(|(name, sig, flags)| name == key.name && sig == key.sig && flags & 8 != 0)
        {
            let mut parts = key.name.split('_');
            let mut name = parts.next().context("缺少檢視屬性")?.to_ascii_lowercase();
            for part in parts {
                name.push_str(part)
            }
            let id = self.named(animator::PROPERTY, &name)?;
            let ty = self.class_value("Ljava/lang/Float;")?;
            self.obj_mut(id)?.listener = ty;
            self.statics.insert(key.clone(), id as u64);
            return Ok(id.into());
        }
        if key.owner == "Landroid/view/View;"
            && key.sig == "[I"
            && let Some(name) = key.name.strip_suffix("_STATE_SET")
            && types::fields(&key.owner)
                .any(|(n, s, f)| n == key.name && s == key.sig && f & 8 != 0)
        {
            let states = name.replace("WINDOW_FOCUSED", "WINDOW");
            let values = [
                ("FOCUSED", 0x0101009c),
                ("WINDOW", 0x0101009d),
                ("ENABLED", 0x0101009e),
                ("SELECTED", 0x010100a1),
                ("PRESSED", 0x010100a7),
            ]
            .into_iter()
            .filter_map(|(n, v)| states.split('_').any(|s| s == n).then_some(v))
            .collect::<Vec<_>>();
            let id = self.array("[I", values.len())?;
            self.obj_mut(id)?.items = values;
            self.statics.insert(key.clone(), id.into());
            return Ok(id.into());
        }
        if key.owner == selector::SET
            && key.sig == "[I"
            && matches!(key.name.as_str(), "WILD_CARD" | "NOTHING")
        {
            let arr = self.array("[I", usize::from(key.name == "NOTHING"))?;
            self.statics.insert(key.clone(), arr.into());
            return Ok(arr.into());
        }
        if key.owner == storage::MANAGER
            && key.name == "UUID_DEFAULT"
            && key.sig == "Ljava/util/UUID;"
        {
            return self.data_uuid().map(u64::from);
        }
        if key.owner == async_task::TY
            && matches!(
                key.name.as_str(),
                "SERIAL_EXECUTOR" | "THREAD_POOL_EXECUTOR"
            )
            && key.sig == "Ljava/util/concurrent/Executor;"
        {
            return self.async_executor(&key.name).map(u64::from);
        }
        if key.name == "TYPE"
            && key.sig == "Ljava/lang/Class;"
            && let Some((ty, _)) = reflection::BOXES
                .iter()
                .find(|(_, wrapper)| *wrapper == key.owner)
        {
            return self.class_value(ty).map(u64::from);
        }
        match (key.owner.as_str(), key.name.as_str()) {
            ("Ljava/nio/charset/StandardCharsets;", name)
                if key.sig == "Ljava/nio/charset/Charset;"
                    && matches!(
                        name,
                        "ISO_8859_1" | "US_ASCII" | "UTF_8" | "UTF_16" | "UTF_16LE" | "UTF_16BE"
                    ) =>
            {
                self.standard_charset(name)
            }
            (
                "Landroid/view/ViewOutlineProvider;",
                name @ ("BACKGROUND" | "BOUNDS" | "PADDED_BOUNDS"),
            ) if key.owner == key.sig => {
                let id = self.named(&key.owner, name)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (bundle::BUNDLE | "Landroid/os/PersistableBundle;", "EMPTY")
                if key.owner == key.sig =>
            {
                let id = self.named(&key.owner, "")?;
                self.obj_mut(id)?.scalar = bundle::READ_ONLY;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (settings::URI, "EMPTY") if key.sig == settings::URI => {
                let id = self.named(settings::URI, "")?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (owner, "INTERNAL_CONTENT_URI" | "EXTERNAL_CONTENT_URI")
                if owner.starts_with("Landroid/provider/MediaStore$")
                    && key.sig == settings::URI =>
            {
                let volume = if key.name == "INTERNAL_CONTENT_URI" {
                    "internal"
                } else {
                    "external"
                };
                let id = self.media_store_uri(owner, volume)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (settings::SYSTEM | settings::GLOBAL | settings::SECURE, "CONTENT_URI")
                if key.sig == settings::URI =>
            {
                let table = Self::settings_table(&key.owner)?;
                let id = self.named(settings::URI, &format!("content://settings/{table}"))?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (
                graphics::TYPEFACE,
                "DEFAULT" | "DEFAULT_BOLD" | "SANS_SERIF" | "SERIF" | "MONOSPACE",
            ) if key.sig == graphics::TYPEFACE => {
                let (family, weight) = match key.name.as_str() {
                    "MONOSPACE" => ("monospace", 400),
                    "SERIF" => ("serif", 400),
                    "DEFAULT_BOLD" => ("sans-serif", 700),
                    _ => ("sans-serif", 400),
                };
                let id = self.typeface(family, weight, false)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (
                "Landroid/text/TextDirectionHeuristics;",
                "LTR" | "RTL" | "FIRSTSTRONG_LTR" | "FIRSTSTRONG_RTL" | "LOCALE" | "ANYRTL_LTR",
            ) if key.sig == "Landroid/text/TextDirectionHeuristic;" => {
                let id = self.named(&key.sig, &key.name)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Landroid/system/OsConstants;", name) if key.sig == "I" && name.starts_with("S_") => {
                Ok(match name {
                    "S_IRWXU" => 0o700,
                    "S_IRUSR" => 0o400,
                    "S_IWUSR" => 0o200,
                    "S_IXUSR" => 0o100,
                    "S_IRWXG" => 0o070,
                    "S_IRGRP" => 0o040,
                    "S_IWGRP" => 0o020,
                    "S_IXGRP" => 0o010,
                    "S_IRWXO" => 0o007,
                    "S_IROTH" => 0o004,
                    "S_IWOTH" => 0o002,
                    "S_IXOTH" => 0o001,
                    "S_IFMT" => 0o170000,
                    "S_IFDIR" => 0o040000,
                    "S_IFREG" => 0o100000,
                    _ => bail!("尚未支援檔案模式 {name}"),
                })
            }
            ("Landroid/system/OsConstants;", "PR_SET_DUMPABLE") if key.sig == "I" => Ok(4),
            ("Landroid/system/OsConstants;", "ENOENT") if key.sig == "I" => Ok(2),
            ("Landroid/system/OsConstants;", "EPERM") if key.sig == "I" => Ok(1),
            ("Landroid/system/OsConstants;", name)
                if key.sig == "I" && name.starts_with("_SC_") =>
            {
                system_config::constant(name)
                    .map(|v| v as u64)
                    .with_context(|| format!("未提供系統組態常數 {name}"))
            }
            (reflection::ATOMIC, "theUnsafe") if key.sig == reflection::ATOMIC => {
                let id = self.named(reflection::ATOMIC, "")?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (
                settings::SYSTEM,
                "DEFAULT_RINGTONE_URI" | "DEFAULT_NOTIFICATION_URI" | "DEFAULT_ALARM_ALERT_URI",
            ) if key.sig == settings::URI => {
                let field = match key.name.as_str() {
                    "DEFAULT_RINGTONE_URI" => "ringtone",
                    "DEFAULT_NOTIFICATION_URI" => "notification_sound",
                    _ => "alarm_alert",
                };
                let id = self.settings_uri(settings::SYSTEM, field)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (ec_spec::POINT, "POINT_INFINITY") if key.sig == ec_spec::POINT => {
                let id = self.named(ec_spec::POINT, "")?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (big_integer::TYPE | big_decimal::TYPE, "ZERO" | "ONE" | "TEN")
                if key.sig == key.owner =>
            {
                let n = match key.name.as_str() {
                    "ONE" => 1,
                    "TEN" => 10,
                    _ => 0,
                };
                let id = if key.owner == big_decimal::TYPE {
                    self.new_decimal(n.into(), 0)?
                } else {
                    self.new_big(n.into())?
                };
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Landroid/os/Build;", "TIME") if key.sig == "J" => {
                Ok(option_env!("SOURCE_DATE_EPOCH")
                    .and_then(|v| v.parse::<i64>().ok())
                    .and_then(|n| n.checked_mul(1000))
                    .unwrap_or(-1000) as u64)
            }
            ("Landroid/os/Build$VERSION;", "SDK_INT") if key.sig == "I" => Ok(PLATFORM_SDK.into()),
            ("Landroid/os/Build$VERSION;", "PREVIEW_SDK_INT") if key.sig == "I" => Ok(0),
            (
                "Landroid/os/Build$VERSION;",
                "RELEASE" | "SDK" | "CODENAME" | "INCREMENTAL" | "BASE_OS" | "SECURITY_PATCH",
            ) if key.sig == "Ljava/lang/String;" => {
                let text = match key.name.as_str() {
                    "INCREMENTAL" => env!("CARGO_PKG_VERSION"),
                    // 沒有 Android 韌體或安全修補等級，不能以主機版本替代。
                    "BASE_OS" | "SECURITY_PATCH" => "",
                    "RELEASE" => "9",
                    "SDK" => "28",
                    _ => "REL",
                };
                let id = self.intern(text, None)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (
                "Landroid/os/Build;",
                "SUPPORTED_ABIS" | "SUPPORTED_32_BIT_ABIS" | "SUPPORTED_64_BIT_ABIS",
            ) if key.sig == "[Ljava/lang/String;" => {
                let mut abis = vec![];
                if key.name != "SUPPORTED_32_BIT_ABIS" && cfg!(target_pointer_width = "64") {
                    abis.push(host_abi());
                }
                if key.name != "SUPPORTED_64_BIT_ABIS"
                    && (package::arm32() || cfg!(target_arch = "arm"))
                {
                    abis.extend(["armeabi-v7a", "armeabi"]);
                }
                let id = self.array(&key.sig, abis.len())?;
                for (i, abi) in abis.into_iter().enumerate() {
                    let value = self.intern(abi, None)?;
                    self.obj_mut(id)?.items[i] = value;
                }
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (
                "Landroid/os/Build;",
                "MANUFACTURER" | "BRAND" | "PRODUCT" | "MODEL" | "DEVICE" | "HARDWARE" | "BOARD"
                | "SERIAL" | "BOOTLOADER" | "UNKNOWN" | "CPU_ABI" | "CPU_ABI2" | "ID" | "DISPLAY"
                | "RADIO" | "FINGERPRINT" | "HOST" | "USER" | "TYPE" | "TAGS",
            ) if key.sig == "Ljava/lang/String;" => {
                let version = env!("CARGO_PKG_VERSION");
                let fingerprint;
                let text = match key.name.as_str() {
                    "MANUFACTURER" | "BRAND" | "PRODUCT" | "MODEL" => "AgenticOS",
                    "DEVICE" | "HARDWARE" | "BOARD" => env::consts::ARCH,
                    "CPU_ABI" => self.selected.unwrap_or_else(host_abi),
                    "CPU_ABI2" if self.selected == Some("armeabi-v7a") => "armeabi",
                    "CPU_ABI2" | "TAGS" => "",
                    "ID" | "DISPLAY" => version,
                    "TYPE" if cfg!(debug_assertions) => "eng",
                    "TYPE" => "user",
                    "FINGERPRINT" => {
                        fingerprint = format!("AgenticOS/{}/{version}", env::consts::ARCH);
                        &fingerprint
                    }
                    _ => "unknown",
                };
                let id = self.intern(text, None)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (byte_buffer::ORDER, "BIG_ENDIAN" | "LITTLE_ENDIAN")
                if key.sig == byte_buffer::ORDER =>
            {
                let id = self.named(&key.owner, &key.name)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (files::MAP_MODE, "READ_ONLY" | "READ_WRITE" | "PRIVATE")
                if key.sig == files::MAP_MODE =>
            {
                let mode = self.named(files::MAP_MODE, &key.name)?;
                self.statics.insert(key.clone(), mode.into());
                Ok(mode.into())
            }
            (files::COPY, "REPLACE_EXISTING" | "ATOMIC_MOVE" | "COPY_ATTRIBUTES")
                if key.sig == files::COPY =>
            {
                let id = self.named(&key.owner, &key.name)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (files::LINK, "NOFOLLOW_LINKS") if key.sig == files::LINK => {
                let id = self.named(&key.owner, &key.name)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Ljava/util/logging/Level;", name) if key.sig == key.owner => {
                let level: i32 = match name {
                    "ALL" => i32::MIN,
                    "FINEST" => 300,
                    "FINER" => 400,
                    "FINE" => 500,
                    "CONFIG" => 700,
                    "INFO" => 800,
                    "WARNING" => 900,
                    "SEVERE" => 1000,
                    "OFF" => i32::MAX,
                    _ => bail!("未知的日誌層級"),
                };
                let id = self.named(&key.owner, name)?;
                self.obj_mut(id)?.scalar = level as u32 as u64;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (configuration::LOCALE, name) if key.sig == configuration::LOCALE => {
                let tag = match name {
                    "ROOT" => "",
                    "ENGLISH" => "en",
                    "FRENCH" => "fr",
                    "GERMAN" => "de",
                    "ITALIAN" => "it",
                    "JAPANESE" => "ja",
                    "KOREAN" => "ko",
                    "CHINESE" => "zh",
                    "FRANCE" => "fr_FR",
                    "GERMANY" => "de_DE",
                    "ITALY" => "it_IT",
                    "JAPAN" => "ja_JP",
                    "KOREA" => "ko_KR",
                    "UK" => "en_GB",
                    "US" => "en_US",
                    "CANADA" => "en_CA",
                    "CANADA_FRENCH" => "fr_CA",
                    "SIMPLIFIED_CHINESE" => "zh_CN",
                    "TRADITIONAL_CHINESE" => "zh_TW",
                    "CHINA" | "PRC" | "TAIWAN" => {
                        let alias = if name == "TAIWAN" {
                            "TRADITIONAL_CHINESE"
                        } else {
                            "SIMPLIFIED_CHINESE"
                        };
                        return self.static_field(&Member::new(&key.owner, alias, &key.sig));
                    }
                    _ => bail!("尚未支援語系常數 {name}"),
                };
                let id = self.named(&key.owner, tag)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Ljava/io/File;", "separatorChar") => Ok('/' as u64),
            ("Ljava/io/File;", "pathSeparatorChar") => Ok(':' as u64),
            ("Ljava/io/File;", "separator") => self.string("/").map(u64::from),
            ("Ljava/io/File;", "pathSeparator") => self.string(":").map(u64::from),
            ("Ljava/lang/System;", "out" | "err") => {
                let id = self.named("Ljava/io/PrintStream;", "")?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (
                "Landroid/os/StrictMode$VmPolicy;" | "Landroid/os/StrictMode$ThreadPolicy;",
                "LAX",
            ) if key.sig == key.owner => {
                let id = self.named(&key.owner, "")?;
                self.statics.insert(key.clone(), id.into());
                return Ok(id.into());
            }
            ("Lorg/json/JSONObject;", "NULL") if key.sig == "Ljava/lang/Object;" => {
                let id = self.named("Lorg/json/JSONObject$Null;", "null")?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (insets::EDGES, "NONE") if key.sig == insets::EDGES => {
                let id = self.edge_value([0; 4])?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            (insets::TYPE, "CONSUMED") if key.sig == insets::TYPE => {
                let id = self.new_insets([0; 4], true)?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Ljava/util/Collections;", "EMPTY_LIST" | "EMPTY_SET" | "EMPTY_MAP") => {
                let (kind, impl_ty) = match key.name.as_str() {
                    "EMPTY_LIST" => ("List", "ArrayList"),
                    "EMPTY_SET" => ("Set", "HashSet"),
                    _ => ("Map", "HashMap"),
                };
                ensure!(key.sig == format!("Ljava/util/{kind};"), "空集合型別不符");
                let collection = self.named(&format!("Ljava/util/{impl_ty};"), "")?;
                let id = self.named(&format!("Ljava/util/Collections$Unmodifiable{kind};"), "")?;
                self.obj_mut(id)?.listener = collection;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Ljava/lang/String;", "CASE_INSENSITIVE_ORDER")
                if key.sig == "Ljava/util/Comparator;" =>
            {
                let id = self.named(&key.sig, "CASE_INSENSITIVE_ORDER")?;
                self.statics.insert(key.clone(), id.into());
                Ok(id.into())
            }
            ("Ljava/lang/Boolean;", "TRUE" | "FALSE") => {
                let value = self.named(
                    "Ljava/lang/Boolean;",
                    if key.name == "TRUE" { "true" } else { "false" },
                )?;
                self.statics.insert(key.clone(), value.into());
                Ok(value.into())
            }
            _ => {
                if key.owner == key.sig && constants::enum_name(&key.owner, &key.name) {
                    let id = self.named(&key.owner, &key.name)?;
                    if let Some(order) = constants::enum_order(&key.owner) {
                        self.obj_mut(id)?.scalar = order
                            .iter()
                            .position(|n| *n == key.name)
                            .context("缺少列舉順序")?
                            as u64;
                    }
                    self.statics.insert(key.clone(), id.into());
                    return Ok(id.into());
                }
                if Self::platform(&key.owner)
                    && key.owner.starts_with("Landroid/")
                    && let Some(value) = self.android_constant(key)?
                {
                    return Ok(value);
                }
                self.initialize(&key.owner)?;
                if let Some(value) = self.statics.get(key) {
                    return Ok(*value);
                }
                ensure!(
                    !self.provided(&key.owner),
                    "尚未支援靜態欄位 {}.{}",
                    key.owner,
                    key.name
                );
                Ok(0)
            }
        }
    }
    fn is_type(&mut self, id: u32, target: &str) -> Result<bool> {
        self.subtype(self.obj(id)?.ty.clone(), target)
    }
    fn subtype(&mut self, source: String, target: &str) -> Result<bool> {
        // 參照陣列按元素型別判斷，基本型別陣列只能與相同元素型別相容。
        let (mut src, mut target) = (source.as_str(), target);
        while let (Some(s), Some(t)) = (src.strip_prefix('['), target.strip_prefix('[')) {
            src = s;
            target = t;
        }
        if src.len() == 1 || target.len() == 1 {
            return Ok(src == target);
        }
        if target.starts_with('[') {
            return Ok(false);
        }
        if src == target || target == "Ljava/lang/Object;" {
            return Ok(true);
        }
        // 只有完整走訪的圖才能回答後續的否定查詢。DEX 宣告快取的淘汰不會改變型別關係。
        if let Some(types) = self.ancestry.get(src) {
            return Ok(types.contains(target));
        }
        let mut remaining = vec![src.to_owned()];
        let mut edges = 0usize;
        let mut bytes = 0usize;
        let mut seen = std::collections::HashSet::new();
        while let Some(ty) = remaining.pop() {
            if ty.is_empty() || !seen.insert(ty.clone()) {
                continue;
            }
            bytes += ty.len() + 64;
            ensure!(
                seen.len() <= 4096 && bytes <= 2 * 1024 * 1024,
                "類別繼承圖過大 {src}"
            );
            if ty == target || target == "Ljava/lang/Object;" {
                return Ok(true);
            }
            if self.provided(&ty) {
                if ty.starts_with("Landroidx/") {
                    remaining.push("Landroid/app/Activity;".into());
                } else if ty.starts_with('[') {
                    if matches!(target, "Ljava/lang/Cloneable;" | "Ljava/io/Serializable;") {
                        return Ok(true);
                    }
                } else {
                    remaining.extend(types::parents(&ty).map(str::to_owned));
                }
                continue;
            }
            let class = &self.class(&ty)?.1;
            if class.interfaces.iter().any(|v| v == target) {
                return Ok(true);
            }
            edges += 1 + class.interfaces.len();
            ensure!(
                edges <= 32768 && remaining.len() + class.interfaces.len() < 4096,
                "介面繼承圖過大 {src}"
            );
            remaining.extend(class.interfaces.iter().cloned());
            remaining.push(class.parent.clone());
        }
        if !self.provided(src) && seen.len() >= 8 {
            let size = bytes + src.len() + 128;
            if self.ancestry_bytes + size <= 2 * 1024 * 1024 {
                self.charge(size)?;
                self.ancestry_bytes += size;
                self.ancestry.insert(src.to_owned(), seen);
            }
        }
        Ok(false)
    }
    fn resolve(&mut self, key: &mut Member) -> Result<bool> {
        for _ in 0..48 {
            if self.provided(&key.owner) {
                return Ok(false);
            }
            let (_, class) = self.class(&key.owner)?;
            if class.methods.contains_key(key) {
                return Ok(true);
            }
            ensure!(key.name != "<init>", "缺少 {} 建構子", key.owner);
            key.owner = class.parent.clone();
        }
        bail!("類別繼承過深")
    }
    // 類別與父類別均沒有覆寫時，依實際接收者尋找最特定的介面預設方法。
    fn interface_default(&mut self, receiver: u32, key: &Member) -> Result<Option<Member>> {
        let mut pending = vec![self.obj(receiver)?.ty.clone()];
        let mut seen = std::collections::HashSet::new();
        let mut declarations = Vec::new();
        while let Some(ty) = pending.pop() {
            if ty.is_empty() || self.provided(&ty) || !seen.insert(ty.clone()) {
                continue;
            }
            ensure!(seen.len() <= 128, "介面繼承圖過大");
            let class = &self.class(&ty)?.1;
            let candidate = Member::new(&ty, &key.name, &key.sig);
            if class.interface_methods.contains(&candidate) {
                declarations.push((class.methods[&candidate].offset != 0, candidate));
            }
            ensure!(
                pending.len() + class.interfaces.len() < 1024,
                "介面繼承圖過大"
            );
            pending.extend(class.interfaces.iter().cloned());
            pending.push(class.parent.clone());
        }
        let mut result = None;
        'method: for (concrete, candidate) in &declarations {
            if !concrete {
                continue;
            }
            for (_, other) in &declarations {
                if other != candidate && self.subtype(other.owner.clone(), &candidate.owner)? {
                    continue 'method;
                }
            }
            ensure!(result.is_none(), "介面預設方法衝突 {}", key.name);
            result = Some(candidate.clone());
        }
        Ok(result)
    }
    fn invoke(&mut self, key: &Member, args: &[u32], kind: u8) -> Result<u64> {
        self.tick()?;
        if kind != 0x71 && args.first() == Some(&0) {
            return self.exception("Ljava/lang/NullPointerException;", &key.name);
        }
        // Java String 是不可變的。逐字存取時不必在每一個索引重建 UTF-16。
        if matches!(kind, 0x6e | 0x72)
            && matches!(
                (key.name.as_str(), key.sig.as_str()),
                ("charAt", "(I)C") | ("length", "()I")
            )
            && let Some(&id) = args.first()
            && self.obj(id)?.ty == "Ljava/lang/String;"
        {
            let index = if key.name == "charAt" {
                Some(*args.get(1).context("缺少字串位置")? as usize)
            } else {
                None
            };
            return self.string_unit(id, index).map(u64::from);
        }
        // 平台直接或靜態呼叫已有精確目標，毋須複製名稱或搜尋父類別。
        if matches!(kind, 0x70 | 0x71) && self.provided(&key.owner) {
            if kind == 0x70 {
                self.obj(*args.first().context("方法缺少接收物件")?)?;
            }
            return self.platform_call(key, args);
        }
        let mut actual = key.clone();
        if kind == 0x71 {
            self.initialize(&key.owner)?
        } else {
            let this = self.obj(*args.first().context("方法缺少接收物件")?)?;
            if matches!(kind, 0x6e | 0x72) {
                if !self.annotations.is_empty()
                    && self.annotations.contains_key(&args[0])
                    && key.name != "getClass"
                {
                    return self.annotation_member(args[0], key);
                }
                actual.owner = this.ty.clone()
            }
        }
        if actual.owner == web::cronet::PROVIDER
            && actual.name == "createBuilder"
            && actual.sig == "()Lorg/chromium/net/CronetEngine$Builder;"
            && matches!(kind, 0x6e | 0x72)
            && self.web.enabled()
        {
            return self.cronet_builder();
        }
        if self.resolve(&mut actual)? {
            let value = self.call(actual, args)?;
            if key.name == "createSocket"
                && key.sig == "()Ljava/net/Socket;"
                && matches!(kind, 0x6e | 0x72)
            {
                self.socket_result(args[0], value as u32)?;
            }
            return Ok(value);
        }
        if matches!(kind, 0x6e | 0x72)
            && !self.provided(&key.owner)
            && let Some(target) = self.interface_default(args[0], key)?
        {
            return self.call(target, args);
        }
        self.platform_call(&actual, args)
    }
    fn platform_call(&mut self, actual: &Member, args: &[u32]) -> Result<u64> {
        // Thread.run 只轉交控制權。FutureTask 及 RunnableAdapter 在暫停時另外保存返回工作。
        let forwards_run = matches!(
            (
                actual.owner.as_str(),
                actual.name.as_str(),
                actual.sig.as_str()
            ),
            (
                "Ljava/lang/Thread;" | concurrent::FUTURE | concurrent::DELAYED,
                "run",
                "()V"
            ) | (concurrent::ADAPTER, "call", "()Ljava/lang/Object;")
        );
        let nested = usize::from(!self.call_stack.is_empty() && !forwards_run);
        self.platform_depth += nested;
        let value = if actual.owner.starts_with("Landroid/net/Agentic")
            && !matches!(
                actual.name.as_str(),
                "equals" | "hashCode" | "toString" | "getClass"
            ) {
            self.cronet_call(actual, args)
        } else if matches!(
            actual.owner.as_str(),
            reflection::LONG_UPDATER | reflection::INT_UPDATER
        ) {
            self.numeric_updater(actual, args)
        } else if matches!(
            actual.owner.as_str(),
            reflection::INT_ARRAY | reflection::LONG_ARRAY
        ) && !matches!(actual.name.as_str(), "equals" | "hashCode" | "getClass")
        {
            self.atomic_array(actual, args)
        } else if matches!(
            actual.owner.as_str(),
            reflection::LONG_ADDER | reflection::DOUBLE_ADDER
        ) && !matches!(actual.name.as_str(), "equals" | "hashCode" | "getClass")
        {
            self.adder(actual, args)
        } else if actual.owner == archive::ASSET_STREAM && actual.name != "getClass" {
            self.asset_stream(&actual.name, &actual.sig, args)
        } else if sparse::supports(&actual.owner) && actual.name != "getClass" {
            self.sparse_api(actual, args)
        } else if actual.owner == random::TYPE
            && matches!(
                actual.name.as_str(),
                "<init>"
                    | "setSeed"
                    | "next"
                    | "nextInt"
                    | "nextFloat"
                    | "nextDouble"
                    | "nextBoolean"
                    | "nextLong"
                    | "nextBytes"
            )
        {
            self.random_api(actual, args)
        } else if matches!(
            actual.owner.as_str(),
            bundle::BUNDLE | "Landroid/os/BaseBundle;" | "Landroid/os/PersistableBundle;"
        ) && matches!(
            actual.name.as_str(),
            "getLong" | "putLong" | "getDouble" | "putDouble"
        ) {
            self.wide_bundle(actual, args)
        } else if (matches!(actual.owner.as_str(), calendar::CAL | calendar::GREG)
            && !matches!(
                actual.name.as_str(),
                "equals" | "hashCode" | "getClass" | "toString"
            ))
            || (actual.owner == java_time::DATE
                && actual.name == "<init>"
                && actual.sig.starts_with("(I"))
        {
            self.calendar_api(actual, args)
        } else if (actual.owner == parcel::PARCEL
            && !matches!(
                actual.name.as_str(),
                "hashCode" | "getClass" | "equals" | "toString"
            ))
            || (matches!(
                actual.owner.as_str(),
                bundle::BUNDLE | "Landroid/os/PersistableBundle;"
            ) && matches!(actual.name.as_str(), "writeToParcel" | "readFromParcel"))
        {
            self.parcel_api(actual, args)
        } else if jobs::handles(actual) {
            self.jobs_api(actual, args)
        } else if actual.owner == gestures::SCALE
            && !matches!(
                actual.name.as_str(),
                "hashCode" | "equals" | "toString" | "getClass"
            )
        {
            self.scale_gesture(actual, args)
        } else if tween::handles(actual) {
            self.tween_api(actual, args)
        } else if actual.owner == "Ljava/lang/reflect/Field;"
            && matches!(
                actual.name.as_str(),
                "getBoolean"
                    | "getByte"
                    | "getShort"
                    | "getChar"
                    | "getInt"
                    | "getLong"
                    | "getFloat"
                    | "getDouble"
                    | "setBoolean"
                    | "setByte"
                    | "setShort"
                    | "setChar"
                    | "setInt"
                    | "setLong"
                    | "setFloat"
                    | "setDouble"
            )
        {
            self.primitive_field(actual, args)
        } else if animator::handles(actual) {
            self.animator_api(actual, args)
        } else if matches!(actual.owner.as_str(), services::USERS | services::HANDLE)
            && !matches!(
                actual.name.as_str(),
                "getClass" | "wait" | "notify" | "notifyAll"
            )
            && (actual.owner == services::HANDLE
                || !matches!(actual.name.as_str(), "equals" | "hashCode" | "toString"))
        {
            self.user_api(actual, args)
        } else if data_stream::handles(actual) {
            self.data_stream(actual, args)
        } else if matches!(
            actual.owner.as_str(),
            "Ljava/util/zip/CRC32;" | "Ljava/util/zip/Checksum;"
        ) && matches!(
            actual.name.as_str(),
            "<init>" | "update" | "getValue" | "reset"
        ) {
            self.update_crc32(actual, args)
        } else if zip_stream::handles_codec(actual) {
            self.zlib_bytes(actual, args)
        } else if matches!(actual.owner.as_str(), zip_stream::GZ | zip_stream::OUT)
            && matches!(
                actual.name.as_str(),
                "<init>" | "write" | "close" | "finish" | "flush"
            )
        {
            self.zip_output(actual, args)
        } else if matches!(
            actual.owner.as_str(),
            zip_stream::GZ_IN | zip_stream::IN | zip_stream::ZIP_IN
        ) && matches!(
            actual.name.as_str(),
            "<init>"
                | "getNextEntry"
                | "closeEntry"
                | "read"
                | "close"
                | "skip"
                | "mark"
                | "reset"
                | "markSupported"
                | "available"
        ) {
            self.zip_input(actual, args)
        } else if streams::handles(actual) {
            self.filter_stream(actual, args)
        } else if actual.owner == storage::STAT_FS
            && !matches!(
                actual.name.as_str(),
                "equals" | "hashCode" | "toString" | "getClass"
            )
            || actual.owner == "Ljava/io/File;"
                && matches!(
                    actual.name.as_str(),
                    "getFreeSpace" | "getTotalSpace" | "getUsableSpace"
                )
        {
            self.stat_fs(actual, args)
        } else if files::handles(actual) {
            self.nio_api(actual, args)
        } else if database::handles(actual) {
            self.database_api(actual, args)
        // 只有 long、double 本身佔兩格。long[] 和 double[] 回傳的都是單格參照。
        } else if actual.sig.ends_with(")J") || actual.sig.ends_with(")D") {
            self.api_wide(actual, args)
        } else {
            self.api(actual, args).map(u64::from)
        };
        self.platform_depth -= nested;
        value.with_context(|| format!("{}.{}{}", actual.owner, actual.name, actual.sig))
    }
    fn call(&mut self, key: Member, args: &[u32]) -> Result<u64> {
        self.execute_method(key, args, None)
    }
    fn execute_method(
        &mut self,
        key: Member,
        args: &[u32],
        resume: Option<(native::SavedCall, Result<u64>)>,
    ) -> Result<u64> {
        ensure!(self.depth < MAX_CALL_DEPTH, "方法呼叫過深");
        let method = if let Some(m) = self.methods.get(&key) {
            m.reused.set(true);
            m.clone()
        } else {
            let (dex, class) = self.class(&key.owner)?;
            let (index, at) = (*dex, class.methods.get(&key).context("找不到方法")?.offset);
            if at == 0 {
                ensure!(resume.is_none(), "原生庫方法沒有 DEX 恢復點");
                let flags = class.native.get(&key).context("方法沒有可執行的程式碼")?;
                let start = usize::from(flags & 8 == 0);
                let receiver = if start != 0 {
                    *args.first().context("缺少 JNI 接收者")?
                } else {
                    0
                };
                return self.native_call(
                    &key,
                    receiver,
                    args.get(start..).context("JNI 參數不足")?,
                );
            }
            let m = Rc::new(
                compile::compile(&self.dex[index], at)
                    .with_context(|| format!("編譯 {}.{}{}", key.owner, key.name, key.sig))?,
            );
            // 以固定容量保存編譯結果。呼叫堆疊仍持有 Rc，淘汰時不會回收正在執行的程式碼。
            const CACHE_LIMIT: usize = 96 * 1024 * 1024;
            let bytes = m.cached_bytes();
            ensure!(bytes <= CACHE_LIMIT, "單一方法超過方法快取配額");
            while self.methods.len() >= 16_384 || self.method_bytes + bytes > CACHE_LIMIT {
                let first = self.method_order.pop_front().context("方法快取索引錯誤")?;
                if self.methods[&first].reused.replace(false) {
                    self.method_order.push_back(first);
                    continue;
                }
                let old = self.methods.remove(&first).context("方法快取資料錯誤")?;
                self.method_evictions += 1;
                self.method_bytes = self
                    .method_bytes
                    .checked_sub(old.cached_bytes())
                    .context("方法快取配額不符")?;
            }
            self.method_bytes += bytes;
            self.method_order.push_back(key.clone());
            self.methods.insert(key.clone(), m.clone());
            m
        };
        self.calls += usize::from(resume.is_none());
        self.depth += 1;
        self.peak_depth = self.peak_depth.max(self.depth);
        self.call_stack.push(key);
        let result = method.call(self, args, resume);
        self.depth -= 1;
        let key = self.call_stack.pop().context("方法呼叫堆疊不一致")?;
        result.with_context(|| format!("{}.{}", key.owner, key.name))
    }
    fn lifecycle(&mut self, id: u32, name: &str, sig: &str, args: &[u32]) -> Result<()> {
        let mut key = Member::new(&self.obj(id)?.ty, name, sig);
        if self.resolve(&mut key)? {
            self.call(key, args)?;
        }
        Ok(())
    }
    // 生命週期及輸入處理結束後才送出回呼，避免同一個工作不斷重新排入。
    fn idle(&mut self) -> Result<()> {
        for (id, code, names) in std::mem::take(&mut self.permissions) {
            let n = self.obj(names)?.items.len();
            let results = self.array("[I", n)?;
            self.obj_mut(results)?.items.fill(u32::MAX);
            self.lifecycle(
                id,
                "onRequestPermissionsResult",
                "(I[Ljava/lang/String;[I)V",
                &[id, code, names, results],
            )?;
        }
        let now = std::time::Instant::now();
        self.delayed.sort_by_key(|&(due, _)| due);
        let n = self.delayed.partition_point(|&(due, _)| due <= now);
        self.pending
            .extend(self.delayed.drain(..n).map(|(_, task)| task));
        self.fragment_stage(4)?;
        // 每輪只取一次已到期的工作，避免極短的等待在同輪重複喚醒。
        let start = self.total_work;
        self.resume_ready()?;
        // 同一批回呼若持續產生新工作，保留佇列給下一畫格。只在完整工作
        // 返回後讓出，不截斷 DEX 堆疊。還有工作時不得通知 IdleHandler。
        let mut count = 0;
        while let Some(task) = self.pending.pop_front() {
            self.run_task(task)?;
            count += 1;
            if !self.pending.is_empty() && (count >= 128 || self.total_work - start >= 150_000) {
                return Ok(());
            }
        }
        if self.queue != 0 {
            let queue = self.queue;
            for handler in self.obj(queue)?.watchers.clone() {
                let method =
                    Member::new("Landroid/os/MessageQueue$IdleHandler;", "queueIdle", "()Z");
                if self.invoke(&method, &[handler], 0x72)? == 0 {
                    self.view_mut(queue)?.watchers.retain(|&h| h != handler);
                }
            }
        }
        Ok(())
    }
    fn notify_activity(&mut self, event: &str) -> Result<()> {
        let created = event.ends_with("Created");
        let pre = event.starts_with("onActivityPre");
        let post = event.starts_with("onActivityPost");
        let leaving =
            event.ends_with("Paused") || event.ends_with("Stopped") || event.ends_with("Destroyed");
        let method = Member::new(
            "Landroid/app/Application$ActivityLifecycleCallbacks;",
            event,
            if created {
                "(Landroid/app/Activity;Landroid/os/Bundle;)V"
            } else {
                "(Landroid/app/Activity;)V"
            },
        );
        // AOSP Activity 在前置通知時先送 Application，後置通知時最後送 Application。
        let mut senders = [self.application, self.activity];
        if post || leaving && !pre {
            senders.reverse();
        }
        for sender in senders {
            // 舊版 Application 通知依平台等級。Activity 自身的註冊介面從 API 29 才提供，
            // 明確使用這個介面的監聽器須收到完整事件，才能推進新式生命週期。
            if sender == self.application && PLATFORM_SDK < 29 && (pre || post) {
                continue;
            }
            let Some(mut group) = self.activity_callbacks.get(&sender).cloned() else {
                continue;
            };
            if leaving && sender == self.activity {
                group.reverse();
            }
            for listener in group {
                let args = [listener, self.activity, 0];
                let args = &args[..if created { 3 } else { 2 }];
                if pre || post {
                    // API 29 新增的介面方法預設為空，僅呼叫實際宣告的方法。
                    self.lifecycle(listener, event, &method.sig, args)?;
                } else {
                    self.invoke(&method, args, 0x72)?;
                }
            }
        }
        Ok(())
    }
    fn attach_context(&mut self, id: u32) -> Result<()> {
        let base = self.named("Landroid/content/Context;", "")?;
        let method = Member::new(
            "Landroid/content/ContextWrapper;",
            "attachBaseContext",
            "(Landroid/content/Context;)V",
        );
        self.invoke(&method, &[id, base], 0x6e)?;
        Ok(())
    }
    fn attach_application(&mut self) -> Result<()> {
        let clock = "Landroid/os/SystemClock;";
        self.start_uptime = self.api_wide(&Member::new(clock, "uptimeMillis", "()J"), &[])?;
        self.start_elapsed = self.api_wide(&Member::new(clock, "elapsedRealtime", "()J"), &[])?;
        if let Some(s) = self.package.metadata["application"].as_str() {
            let id = self.instance(&descriptor(s))?;
            self.application = id;
            self.lifecycle(id, "<init>", "()V", &[id])?;
            self.attach_context(id)?;
        } else {
            self.application = self.named("Landroid/app/Application;", "")?;
            self.attach_context(self.application)?;
        }
        Ok(())
    }
    fn start_application(&mut self) -> Result<()> {
        self.attach_application()?;
        self.lifecycle(self.application, "onCreate", "()V", &[self.application])?;
        Ok(())
    }
    fn start(&mut self) -> Result<()> {
        ensure!(
            self.package.metadata["launcher_activity"].is_string(),
            "沒有可啟動的 MAIN／LAUNCHER Activity"
        );
        let ty = descriptor(
            self.package.metadata["launcher_activity"]
                .as_str()
                .context("缺少入口")?,
        );
        self.launch_main(&ty)
    }
}

// 直接編譯的方法與主機 API 共用原生堆疊。CLI 與桌面各在固定大小的
// 執行緒內完成整個工作階段，避免依賴呼叫端的預設堆疊大小。
fn display_options(options: &[OsString]) -> Result<(bool, configuration::Locale, &[OsString])> {
    let portrait = options.first().is_some_and(|s| s == "--portrait");
    let rest = &options[usize::from(portrait)..];
    if rest.first().is_some_and(|s| s == "--locale") {
        let tag = rest.get(1).and_then(|s| s.to_str()).context("缺少語系")?;
        Ok((portrait, configuration::Locale::parse(tag)?, &rest[2..]))
    } else {
        Ok((portrait, configuration::Locale::system(), rest))
    }
}
fn settings_path(options: &[OsString]) -> Result<(Option<&Path>, &[OsString])> {
    if options.first().is_some_and(|flag| flag == "--preferences") {
        let path = options.get(1).context("缺少偏好設定位置")?;
        ensure!(
            options.get(2).is_some_and(|s| s == "--verify-sdk"),
            "保存偏好設定前須指定 --verify-sdk"
        );
        Ok((Some(Path::new(path)), &options[2..]))
    } else {
        Ok((None, options))
    }
}
fn session<T: Send>(
    path: &Path,
    events: &[OsString],
    run: impl FnOnce(&mut App, &[OsString]) -> Result<T> + Send,
) -> Result<T> {
    std::thread::scope(|scope| {
        std::thread::Builder::new()
            .name("android-direct".into())
            .stack_size(32 * 1024 * 1024)
            .spawn_scoped(scope, move || {
                let (portrait, locale, events) = display_options(events)?;
                let (prefs, events) = settings_path(events)?;
                let (mut app, events) = installed::prepare(path, events)?;
                app.locale = locale;
                if portrait {
                    (app.width, app.height) = (HEIGHT, WIDTH);
                }
                let file = prefs
                    .map(|path| preference::Profile::open(&mut app, path))
                    .transpose()?;
                let result = run(&mut app, events)?;
                if let Some(file) = file {
                    file.save(&app)?;
                }
                Ok(result)
            })?
            .join()
            .map_err(|_| anyhow::anyhow!("Android 工作階段意外終止"))?
    })
}
#[derive(Debug)]
struct EventStats(Value);
impl std::fmt::Display for EventStats {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("畫格處理失敗")
    }
}
pub(super) fn report(path: &Path, events: &[OsString]) -> Result<Value> {
    if let Some((flag, rest)) = events.split_first()
        && flag == "--application-only"
    {
        let (_, _, args) = display_options(rest)?;
        ensure!(
            args.len() >= 2
                && args.len().is_multiple_of(2)
                && args[0] == "--verify-sdk"
                && args
                    .chunks_exact(2)
                    .skip(1)
                    .all(|a| a[0] == "--with-apk" || a[0] == "--with-code-apk"),
            "離線初始化僅接受語系、顯示方向、SDK 驗簽與附加套件"
        );
        return session(path, rest, |app, trailing| {
            ensure!(trailing.is_empty(), "離線初始化不接受畫面操作");
            app.budget = SERVICE_WORK;
            app.event_timeout = SERVICE_TIME;
            app.start_application().context("Application 初始化失敗")?;
            Ok(json!({
               "engine":"direct","executed":true, "application_only":true, "manifest":app.package.metadata,
               "locale":app.locale.tag(),"selected_native_abi":app.selected,
               "verified_packages":app.services.installed.keys().collect::<std::collections::BTreeSet<_>>(),
               "initialized_classes":app.initialized.len(),"loaded_libraries":app.native.len(),
               "unavailable_services":app.bindings.unavailable, "https":app.web.stats()
            }))
        });
    }
    session(path, events, |app, events| {
        app.start()?;
        app.report(events).with_context(||EventStats(json!({
      "last_reported_exception":app.last_reported_exception,"waiting":app.waits.len(),"pending":app.pending.len(),"object_slots":app.objects.len(),"allocated_bytes":app.allocated,
      "initialized_classes":app.initialized.len(),"https":app.web.stats(),"codec":app.codecs.stats(),"method_evictions":app.method_evictions,"class_evictions":app.class_evictions,"class_cache_bytes":app.class_bytes,"method_cache_bytes":app.method_bytes
    })))
    })
}
pub(super) fn worker(mut channel: UnixStream, path: &Path, options: &[OsString]) -> Result<()> {
    // 驗簽目錄、額外套件與主機權限只能從啟動參數提供，畫面通道僅傳送輸入、像素與選用的 PCM。
    let pcm = options.last().is_some_and(|flag| flag == "--stream-pcm");
    let options = if pcm {
        &options[..options.len() - 1]
    } else {
        options
    };
    let gpu = options.last().is_some_and(|s| s == "--gpu-layers");
    let options = if gpu {
        &options[..options.len() - 1]
    } else {
        options
    };
    let result = (|| {
        let (_, _, permissions) = display_options(options)?;
        let (_, permissions) = settings_path(permissions)?;
        ensure!(
            permissions.is_empty()
                || permissions.len().is_multiple_of(2)
                    && permissions[0] == "--verify-sdk"
                    && permissions.chunks_exact(2).skip(1).all(|pair| matches!(
                        pair[0].to_str(),
                        Some(
                            "--with-apk"
                                | "--with-code-apk"
                                | "--https-host"
                                | "--https-endpoint"
                                | "--https-path"
                        )
                    )),
            "不支援此桌面工作階段選項"
        );
        session(path, options, |app, rest| {
            ensure!(rest.is_empty(), "桌面工作階段選項順序錯誤");
            app.start()?;
            app.graphics.gpu = gpu;
            let result = app.stream(&mut channel, pcm);
            if gpu {
                eprintln!("桌面影音統計 {}", app.codecs.stats());
            }
            result
        })
    })();
    if result.is_err() {
        let _ = channel.write_all([7u32, 2, 0, 0, 0].map(u32::to_le_bytes).as_flattened());
    }
    result
}

pub(super) fn error_report(error: &anyhow::Error) -> Value {
    let mut data = json!({"error":format!("{error:#}"),"engine":"direct","ready":false});
    if let Some(stats) = error.downcast_ref::<EventStats>() {
        data["at_failure"] = stats.0.clone()
    }
    if let Some(missing) = jni::link_error(error) {
        data["link_error"] = missing;
    }
    data
}
