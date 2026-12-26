//! What carve-core reads while it plays, beside the song it was given: the
//! knobs' values (so turning one builds nothing again) and the plans a
//! Modelled Voice sings. The app keeps these in its plugins' trees and
//! shared objects (src/sync/CoreRender.cpp's bind); here they are this
//! table, handed over the same C interface.

use std::cell::{Cell, RefCell};
use std::collections::{HashMap, HashSet};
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
use crate::singer::{Ask, Making, Snippets, Sung};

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
    fn new(english: bool) -> Plans {
        let slots: Vec<AtomicPtr<u8>> = (0..MAX_PLANS).map(|_| AtomicPtr::new(ptr::null_mut())).collect();
        let moras = if english { read_lyric("aa1", true) } else { read_lyric("あ", false) };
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
    pub snippets: Option<RefCell<Snippets>>,
}

/// What a plugin sings from, beside its knobs.
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Sings {
    Nothing,
    Plans { english: bool },
    Snippets,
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
    /// The mastering chain is left out: a mix is balanced without it, and only
    /// what is rendered to a file always goes through (model::MasteringChain).
    pub unmastered: Cell<bool>,
    /// A UTAU row whose voicebank is not here is sung by a Modelled Voice, for
    /// the tune to be heard before there is one. The app leaves it silent.
    pub stand_in: Cell<bool>,
    /// The last ask's number (singer.rs).
    asked: Cell<u32>,
    /// Sounds made for the player this one renders beside.
    made: HashMap<(String, String), Rc<Sung>>,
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

    /// The same with what this one's singers have been given.
    pub fn rendered_beside(&self) -> LiveTable {
        let plugins = self.plugins.borrow();
        let made = plugins.values().filter_map(|l| l.snippets.as_ref()).flat_map(|s| s.borrow().made().collect::<Vec<_>>()).collect();
        LiveTable { made, stand_in: self.stand_in.clone(), ..LiveTable::to_render(&self.files) }
    }

    /// What a singer makes new sounds with.
    pub fn making(&self) -> Making<'_> {
        Making { asked: &self.asked, made: &self.made }
    }

    /// Every sound the singers are still short of.
    pub fn asks(&self) -> Vec<Rc<Ask>> {
        let mut asks: Vec<_> = self.plugins.borrow().values().filter_map(|l| l.snippets.as_ref()).flat_map(|s| s.borrow().asks()).collect();
        asks.sort_unstable_by_key(|a| a.serial);
        asks
    }

    /// One of them, made. Nothing happens to one nobody wants any more.
    pub fn give_sung(&self, serial: u32, sung: Sung) {
        let sung = Rc::new(sung);
        let _ = self.plugins.borrow().values().filter_map(|l| l.snippets.as_ref()).any(|s| s.borrow_mut().give(serial, &sung));
    }

    /// Drops the instruments the song no longer has.
    pub fn keep_only(&self, generators: &HashSet<&str>) {
        self.plugins.borrow_mut().retain(|key, live| live.snippets.is_none() || key.split('/').next().is_some_and(|g| generators.contains(g)));
    }

    /// The live side of the plugin `spec` names, holding these values now:
    /// written into the one that is playing, if it is still that plugin.
    pub fn set(&self, spec: &Value, values: &[f32], inputs: &[f32], sings: Sings) -> Rc<Live> {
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
            plans: match sings {
                Sings::Plans { english } => Some(RefCell::new(Plans::new(english))),
                _ => None,
            },
            snippets: (sings == Sings::Snippets).then(RefCell::default),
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
            lend_sfz: Some(files::lend_sfz),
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
    if let Some(snippets) = &live.snippets {
        out.snippets = snippets.borrow().table();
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
