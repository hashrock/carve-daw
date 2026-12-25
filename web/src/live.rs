//! What carve-core reads while it plays, beside the song it was given: the
//! knobs' values (so turning one builds nothing again) and the plans a
//! Modelled Voice sings. The app keeps these in its plugins' trees and
//! shared objects (src/sync/CoreRender.cpp's bind); here they are this
//! table, handed over the same C interface.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::ffi::{CStr, c_char, c_void};
use std::ptr;
use std::rc::Rc;
use std::sync::atomic::{AtomicPtr, AtomicU32, Ordering::Relaxed};

use carve_core::instruments::hosted::CarveInstrumentHost;
use carve_core::instruments::vocal_model::Event;
use carve_core::instruments::vocal_model::kernel::{LiveLyric, PlanHead, PlanTable};
use carve_core::instruments::vocal_model::lyric::read_lyric;
use carve_core::native::CarveNativeBinding;
use serde_json::Value;

use crate::files::{self, Files};

const MAX_PLANS: usize = 65536;

/// The plans of one voice, by the ids its triggers name. A plan is kept until
/// another song is opened: an edit makes new ones and the voice may still be
/// singing an old one.
pub struct Plans {
    slots: Vec<AtomicPtr<u8>>,
    ids: HashMap<(String, Vec<u64>), i32>,
    kept: Vec<(Box<PlanHead>, Vec<Event>)>,
    /// What a key played by hand sings.
    lyric: Box<LiveLyric>,
    live: Box<AtomicPtr<LiveLyric>>,
    table: Box<PlanTable>,
}

impl Plans {
    fn new() -> Plans {
        let slots: Vec<AtomicPtr<u8>> = (0..MAX_PLANS).map(|_| AtomicPtr::new(ptr::null_mut())).collect();
        let moras = read_lyric("あ", false);
        let mut lyric = Box::new(LiveLyric { serial: 1, count: moras.len() as i32, moras: [moras[0]; LiveLyric::CAPACITY] });
        lyric.moras[..moras.len()].copy_from_slice(&moras);
        let live = Box::new(AtomicPtr::new(&mut *lyric as *mut LiveLyric));
        let table = Box::new(PlanTable { slots: slots.as_ptr(), count: MAX_PLANS, head_offset: 0, live: &*live });
        Plans { slots, ids: HashMap::new(), kept: Vec::new(), lyric, live, table }
    }

    /// The id for note `key`'s plan; the one it had while the plan is the same.
    pub fn id_for(&mut self, key: String, events: Vec<Event>, lead: f64) -> Option<i32> {
        let mut bits = vec![lead.to_bits()];
        for e in &events {
            bits.extend([e.t.to_bits(), u64::from(e.kind) << 8 | u64::from(e.target), e.value.to_bits(), e.duration.to_bits()]);
        }
        if let Some(id) = self.ids.get(&(key.clone(), bits.clone())) {
            return Some(*id);
        }
        let id = self.kept.len();
        let slot = self.slots.get(id)?;
        let mut head = Box::new(PlanHead { events: events.as_ptr(), count: events.len() as i32, lead_sec: lead });
        slot.store((&mut *head as *mut PlanHead).cast(), Relaxed);
        self.kept.push((head, events));
        self.ids.insert((key, bits), id as i32);
        Some(id as i32)
    }

    fn running_out(&self) -> bool {
        self.kept.len() > MAX_PLANS / 2
    }

    fn table(&self) -> *const PlanTable {
        // The lyric and its pointer live as long as the table that names them.
        debug_assert!(ptr::eq(self.live.load(Relaxed), &*self.lyric));
        &*self.table
    }
}

/// One instrument or effect's live side.
pub struct Live {
    pub plugin: String,
    values: Vec<AtomicU32>,
    inputs: Vec<AtomicU32>,
    pub plans: Option<RefCell<Plans>>,
}

fn atoms(values: &[f32]) -> Vec<AtomicU32> {
    values.iter().map(|v| AtomicU32::new(v.to_bits())).collect()
}

/// By where the plugin is: see `key_of`.
#[derive(Default)]
pub struct LiveTable {
    plugins: RefCell<HashMap<String, Rc<Live>>>,
    pub files: Rc<Files>,
    /// Whether the song moves, for what plays by where it is (files.rs).
    pub playing: Cell<bool>,
}

/// A spec's place in the song: whose it is, and which effect.
fn key_of(spec: &Value) -> String {
    let text = |k: &str| spec[k].as_str().unwrap_or_default();
    format!("{}{}/{}", text("generator"), text("bus"), text("effect"))
}

impl LiveTable {
    /// For a render of its own, of the same files.
    pub fn to_render(files: &Rc<Files>) -> LiveTable {
        LiveTable { files: files.clone(), playing: Cell::new(true), ..LiveTable::default() }
    }

    /// The live side of the plugin `spec` names, holding these values now:
    /// written into the one that is playing, if it is still that plugin.
    pub fn set(&self, spec: &Value, values: &[f32], inputs: &[f32], sings: bool) -> Rc<Live> {
        let plugin = spec["plugin"].as_str().unwrap_or_default();
        let mut plugins = self.plugins.borrow_mut();
        let key = key_of(spec);
        if let Some(live) = plugins.get(&key).filter(|l| l.plugin == plugin && l.values.len() == values.len() && l.inputs.len() == inputs.len()) {
            for (to, from) in live.values.iter().chain(&live.inputs).zip(values.iter().chain(inputs)) {
                to.store(from.to_bits(), Relaxed);
            }
            return live.clone();
        }
        let live = Rc::new(Live {
            plugin: plugin.into(),
            values: atoms(values),
            inputs: atoms(inputs),
            plans: sings.then(|| RefCell::new(Plans::new())),
        });
        plugins.insert(key, live.clone());
        live
    }

    /// Whether a voice has been given so many plans that it could run out
    /// before long: every turn of a singer's knob plans all its notes again.
    pub fn running_out(&self) -> bool {
        self.plugins.borrow().values().filter_map(|l| l.plans.as_ref()).any(|p| p.borrow().running_out())
    }

    /// For another song: nothing of this one's is taken over.
    pub fn clear(&self) {
        self.plugins.borrow_mut().clear();
    }

    /// The interface carve-core binds plugins through. The table must stay
    /// where it is, and outlive the player.
    pub fn host(&self) -> CarveInstrumentHost {
        CarveInstrumentHost {
            context: (self as *const LiveTable).cast_mut().cast(),
            create: files::create,
            prepare: files::prepare,
            render: files::render,
            destroy: files::destroy,
            latency,
            render_sidechain: None,
            locate: Some(files::locate),
            external: Some(files::external),
            bind: Some(bind),
            unbind: Some(unbind),
            set_delay: None,
            lend_audio: Some(files::lend_audio),
            lend_font: Some(files::lend_font),
            release: Some(files::release),
            lend_loop: Some(files::lend_loop),
            lend_sfz: None,
        }
    }
}

unsafe extern "C" fn bind(context: *mut c_void, spec: *const c_char, out: *mut CarveNativeBinding) -> *mut c_void {
    // SAFETY: the table `host` was called on, and carve-core's own string and
    // binding, for the length of the call.
    let (table, spec, out) = unsafe { (&*context.cast::<LiveTable>(), CStr::from_ptr(spec), &mut *out) };
    let spec: Value = serde_json::from_slice(spec.to_bytes()).unwrap_or_default();
    let Some(live) = table.plugins.borrow().get(&key_of(&spec)).cloned() else { return ptr::null_mut() };
    out.values = live.values.as_ptr();
    out.num_values = live.values.len();
    if !live.inputs.is_empty() {
        out.inputs = live.inputs.as_ptr();
        out.num_inputs = live.inputs.len();
    }
    if let Some(plans) = &live.plans {
        out.plans = plans.borrow().table();
    }
    // Kept alive by the binding until unbind.
    Rc::into_raw(live).cast_mut().cast()
}

unsafe extern "C" fn unbind(binding: *mut c_void) {
    // SAFETY: from `bind`'s into_raw, once.
    drop(unsafe { Rc::from_raw(binding.cast::<Live>()) });
}

unsafe extern "C" fn latency(_: *mut c_void) -> u32 {
    0
}
