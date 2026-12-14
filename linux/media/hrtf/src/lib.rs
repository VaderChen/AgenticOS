//! 將原生播放器的 LADSPA 平面浮點樣本送入 AgenticOS 的雙耳濾波器。
use agenticos_spatial_dsp::{
    BLOCK, Binaural, CHANNELS, Headroom, Profile, RATE, StereoBlock, SurroundBlock,
};
use std::{
    ffi::{CStr, c_char, c_int, c_ulong, c_void},
    ptr::{null, null_mut},
};

const AUDIO_OUTPUTS: usize = 2;
const LATENCY: usize = CHANNELS + AUDIO_OUTPUTS;
const PORTS: usize = LATENCY + 1;
const PORT_INPUT: c_int = 1;
const PORT_OUTPUT: c_int = 2;
const PORT_CONTROL: c_int = 4;
const PORT_AUDIO: c_int = 8;

#[repr(C)]
#[derive(Clone, Copy)]
struct RangeHint {
    kind: c_int,
    lower: f32,
    upper: f32,
}

type Handle = *mut c_void;
type Operation = unsafe extern "C" fn(Handle);

#[repr(C)]
struct Descriptor {
    id: c_ulong,
    label: *const c_char,
    properties: c_int,
    name: *const c_char,
    maker: *const c_char,
    copyright: *const c_char,
    port_count: c_ulong,
    port_descriptors: *const c_int,
    port_names: *const *const c_char,
    port_ranges: *const RangeHint,
    implementation: *mut c_void,
    instantiate: unsafe extern "C" fn(*const Descriptor, c_ulong) -> Handle,
    connect_port: unsafe extern "C" fn(Handle, c_ulong, *mut f32),
    activate: Option<Operation>,
    run: unsafe extern "C" fn(Handle, c_ulong),
    run_adding: Option<unsafe extern "C" fn(Handle, c_ulong)>,
    set_run_adding_gain: Option<unsafe extern "C" fn(Handle, f32)>,
    deactivate: Option<Operation>,
    cleanup: Operation,
}

// 描述符只指向靜態唯讀資料。每個播放工作階段另有自己的 Handle。
unsafe impl Sync for Descriptor {}
struct PortNames([*const c_char; PORTS]);
unsafe impl Sync for PortNames {}

static PORT_NAMES: PortNames = PortNames([
    c"FL".as_ptr(),
    c"FR".as_ptr(),
    c"FC".as_ptr(),
    c"LFE".as_ptr(),
    c"BL".as_ptr(),
    c"BR".as_ptr(),
    c"SL".as_ptr(),
    c"SR".as_ptr(),
    c"Left ear".as_ptr(),
    c"Right ear".as_ptr(),
    c"latency".as_ptr(),
]);
static PORT_TYPES: [c_int; PORTS] = {
    let mut ports = [PORT_AUDIO | PORT_INPUT; PORTS];
    ports[CHANNELS] = PORT_AUDIO | PORT_OUTPUT;
    ports[CHANNELS + 1] = PORT_AUDIO | PORT_OUTPUT;
    ports[LATENCY] = PORT_CONTROL | PORT_OUTPUT;
    ports
};
static PORT_RANGES: [RangeHint; PORTS] = [RangeHint {
    kind: 0,
    lower: 0.,
    upper: 0.,
}; PORTS];

const fn descriptor(id: c_ulong, label: &CStr, name: &CStr) -> Descriptor {
    Descriptor {
        id,
        label: label.as_ptr(),
        // LADSPA_PROPERTY_INPLACE_BROKEN，要求主機提供不同的輸入與輸出緩衝區。
        properties: 2,
        name: name.as_ptr(),
        maker: c"AgenticOS".as_ptr(),
        copyright: c"AgenticOS / MIT Media Laboratory KEMAR measurements".as_ptr(),
        port_count: PORTS as c_ulong,
        port_descriptors: PORT_TYPES.as_ptr(),
        port_names: PORT_NAMES.0.as_ptr(),
        port_ranges: PORT_RANGES.as_ptr(),
        implementation: null_mut(),
        instantiate,
        connect_port,
        activate: Some(activate),
        run,
        run_adding: None,
        set_run_adding_gain: None,
        deactivate: None,
        cleanup,
    }
}

static STANDARD: Descriptor = descriptor(0xa05001, c"standard", c"AgenticOS KEMAR HRTF Standard");
static LARGE: Descriptor = descriptor(0xa05002, c"large", c"AgenticOS KEMAR HRTF Large");

#[unsafe(no_mangle)]
pub extern "C" fn ladspa_descriptor(index: c_ulong) -> *const c_void {
    match index {
        0 => (&raw const STANDARD).cast(),
        1 => (&raw const LARGE).cast(),
        _ => null(),
    }
}

struct Stream {
    ports: [*mut f32; PORTS],
    input: SurroundBlock,
    output: StereoBlock,
    position: usize,
    filter: Binaural,
    headroom: Headroom,
}

unsafe extern "C" fn instantiate(desc: *const Descriptor, rate: c_ulong) -> Handle {
    if rate != c_ulong::from(RATE) {
        return null_mut();
    }
    let profile = if std::ptr::eq(desc, &raw const LARGE) {
        Profile::LARGE
    } else {
        Profile::STANDARD
    };
    Box::into_raw(Box::new(Stream {
        ports: [null_mut(); PORTS],
        input: [[0.; CHANNELS]; BLOCK],
        output: [[0.; AUDIO_OUTPUTS]; BLOCK],
        position: 0,
        filter: Binaural::new(profile.configured()),
        headroom: Headroom::default(),
    }))
    .cast()
}

unsafe extern "C" fn connect_port(handle: Handle, port: c_ulong, data: *mut f32) {
    // LADSPA 由主機保證 Handle 存活，且不會與 run 或 cleanup 並行呼叫。
    let stream = unsafe { &mut *handle.cast::<Stream>() };
    if let Some(buffer) = stream.ports.get_mut(port as usize) {
        *buffer = data;
    }
}

unsafe extern "C" fn activate(handle: Handle) {
    let stream = unsafe { &mut *handle.cast::<Stream>() };
    stream.output.fill([0.; AUDIO_OUTPUTS]);
    stream.position = 0;
    stream.filter.reset();
    stream.headroom = Headroom::default();
}

unsafe extern "C" fn run(handle: Handle, frames: c_ulong) {
    let stream = unsafe { &mut *handle.cast::<Stream>() };
    if !stream.ports[LATENCY].is_null() {
        // 一區塊用來組合主機交付的樣本，另一區塊由雙耳共用的預看增益使用。
        unsafe { *stream.ports[LATENCY] = (2 * BLOCK) as f32 };
    }
    if stream.ports[..LATENCY].iter().any(|port| port.is_null()) {
        return;
    }
    for frame in 0..frames as usize {
        let index = stream.position;
        for (sample, port) in stream.input[index]
            .iter_mut()
            .zip(&stream.ports[..CHANNELS])
        {
            let value = unsafe { *port.add(frame) };
            *sample = if value.is_finite() {
                value.clamp(-8., 8.)
            } else {
                0.
            };
        }
        for (sample, port) in stream.output[index]
            .iter()
            .zip(&stream.ports[CHANNELS..LATENCY])
        {
            unsafe { *port.add(frame) = *sample };
        }
        stream.position += 1;
        if stream.position == BLOCK {
            stream.filter.process(&stream.input, &mut stream.output);
            stream.headroom.process(&mut stream.output);
            stream.position = 0;
        }
    }
}

unsafe extern "C" fn cleanup(handle: Handle) {
    drop(unsafe { Box::from_raw(handle.cast::<Stream>()) });
}
