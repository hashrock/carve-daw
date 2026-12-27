// The piano roll's top row: the patterns of the row being edited, side by
// side. One too many for the width scrolls, the chosen one always in view,
// with a list of them all at the end. Dragged, one goes to another place.

import { menuAt, toggleMenu } from "./menu.js";
import { words } from "./words.js";

const GLIDE_MS = 180, SLACK = 4, GAP = 3; // GAP: as in style.css

export class PatternRow {
  // `root` holds #patterns, with the button that adds one at its end, and
  // #all-patterns. `host`: pick(id), clone(id), rename(id, name), remove(id),
  // move(id, at).
  constructor(root, host) {
    this.root = root;
    this.host = host;
    this.scroller = root.querySelector("#patterns");
    this.end = this.scroller.lastElementChild;
    this.all = root.querySelector("#all-patterns");
    this.shown = "";
    this.drop = null; // ends the drag there is
    this.from = null; // where a drag left them
    this.row = null;
    this.all.addEventListener("click", () => toggleMenu(this.all, this.row.patternOrder.map((id) => ({ text: this.#name(id), checked: id === this.id, act: () => host.pick(id) }))));
    this.scroller.addEventListener("scroll", () => this.#fade());
    this.scroller.addEventListener("wheel", (e) => {
      if (this.all.hidden || e.ctrlKey || Math.abs(e.deltaX) > Math.abs(e.deltaY)) return;
      this.scroller.scrollLeft += e.deltaY;
      e.preventDefault();
    }, { passive: false });
    new ResizeObserver(() => this.#fit()).observe(root);
  }

  #name(id) { return this.row.patterns[id].name || "–"; }
  #chip(id) { return this.scroller.querySelector(`[data-id="${CSS.escape(id)}"]`); }

  // `row` may be null, or one that has none.
  show(row, id) {
    const ids = row?.patternOrder ?? [], what = JSON.stringify([row?.id, ids.map((p) => [p, row.patterns[p].name])]);
    const isOther = what !== this.shown || id !== this.id;
    this.row = row;
    this.id = id;
    // In another order, they are seen to go there, for an undo too.
    const ordered = [...this.scroller.querySelectorAll(".pattern")].map((c) => c.dataset.id);
    const from = ordered.length === ids.length && ordered.some((p, i) => p !== ids[i]) && ids.every((p) => ordered.includes(p)) ? (this.from ?? this.#places()) : null;
    // Made again only for others: a name being typed, and the second click of
    // two, stay on what they began on.
    if (what !== this.shown) {
      this.shown = what;
      this.scroller.replaceChildren(...ids.map((p) => this.#make(p)), this.end);
    }
    for (const chip of this.scroller.querySelectorAll(".pattern")) chip.setAttribute("aria-current", chip.dataset.id === id);
    if (isOther) this.#fit();
    if (from) this.#glide(from);
  }

  #make(id) {
    const chip = Object.assign(document.createElement("div"), { className: "pattern" });
    chip.dataset.id = id;
    const name = Object.assign(document.createElement("button"), { type: "button", className: "name", textContent: this.#name(id), title: words.patternRow.hint });
    const more = Object.assign(document.createElement("button"), { type: "button", className: "more", title: words.patternRow.menu, ariaLabel: words.patternRow.menu });
    name.addEventListener("click", () => id !== this.id && this.host.pick(id));
    name.addEventListener("dblclick", () => this.rename(id));
    more.setAttribute("aria-haspopup", "menu");
    more.addEventListener("click", () => {
      if (id !== this.id) this.host.pick(id);
      toggleMenu(more, this.#items(id));
    });
    chip.addEventListener("pointerdown", (e) => this.#carry(id, chip, e));
    chip.addEventListener("contextmenu", (e) => {
      e.preventDefault();
      this.drop?.(false);
      if (e.target.closest("input")) return;
      if (id !== this.id) this.host.pick(id);
      menuAt(new DOMRect(e.clientX, e.clientY, 0, 0), this.#items(id));
    });
    chip.append(name, more);
    return chip;
  }

  // Where each is on the screen, and from there to where it now belongs.
  #places() {
    return new Map([...this.scroller.querySelectorAll(".pattern")].map((c) => [c.dataset.id, c.getBoundingClientRect().left]));
  }
  #glide(from) {
    if (matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    const easing = getComputedStyle(this.scroller).getPropertyValue("--ease");
    for (const [id, now] of this.#places()) {
      const by = from.get(id) - now;
      if (Math.abs(by) >= 1) this.#chip(id).animate([{ transform: `translateX(${by}px)` }, { transform: "none" }], { duration: GLIDE_MS, easing });
    }
  }

  // Under the pointer, the others making room. A finger carries the chosen
  // one; on the others it scrolls, as on the playlist's rows.
  #carry(id, chip, e) {
    if (e.button !== 0 || e.target.closest("input") || this.row.patternOrder.length < 2 || (e.pointerType === "touch" && id !== this.id)) return;
    this.drop?.(false);
    const { scroller } = this, chips = [...scroller.querySelectorAll(".pattern")], first = chips.indexOf(chip);
    const spans = chips.map((c) => [c.offsetLeft, c.offsetLeft + c.offsetWidth]);
    const [left, right] = spans[first], most = spans.at(-1)[1] - right, began = e.clientX, scrolled = scroller.scrollLeft;
    let x = began, at = first, frame = 0, isHeld = false;
    const place = () => {
      const by = Math.max(spans[0][0] - left, Math.min(most, x - began + scroller.scrollLeft - scrolled));
      at = first;
      chips.forEach((c, i) => {
        const middle = (spans[i][0] + spans[i][1]) / 2;
        const passed = i < first ? left + by < middle : i > first && right + by > middle;
        if (passed) at += Math.sign(i - first);
        c.style.transform = i === first ? `translateX(${by}px)` : passed ? `translateX(${Math.sign(first - i) * (right - left + GAP)}px)` : "";
      });
    };
    // Held at an end, it scrolls on.
    const tick = () => {
      if (!chip.isConnected) return drop(false);
      const r = scroller.getBoundingClientRect(), over = Math.max(0, x - (r.right - this.end.offsetWidth - 16)) - Math.max(0, r.left + 16 - x);
      if (over) scroller.scrollLeft += Math.sign(over) * Math.min(12, Math.ceil(Math.abs(over) / 4));
      place();
      frame = requestAnimationFrame(tick);
    };
    const move = (m) => {
      if (m.pointerId !== e.pointerId) return;
      x = m.clientX;
      if (isHeld || Math.abs(x - began) < SLACK) return;
      isHeld = true;
      // From here on the click at the end is not the name's.
      chip.setPointerCapture(e.pointerId);
      chip.classList.add("held");
      scroller.classList.add("moving");
      tick();
    };
    const up = (u) => {
      if (u.pointerId !== e.pointerId) return;
      x = u.clientX;
      drop(u.type === "pointerup");
    };
    const key = (k) => {
      if (k.key !== "Escape" || !isHeld) return;
      k.stopPropagation();
      drop(false);
    };
    const drop = (this.drop = (keep) => {
      this.drop = null;
      cancelAnimationFrame(frame);
      removeEventListener("pointermove", move);
      removeEventListener("pointerup", up);
      removeEventListener("pointercancel", up);
      removeEventListener("keydown", key, true);
      if (!isHeld) return;
      if (keep) place();
      const from = this.#places();
      scroller.classList.remove("moving");
      chip.classList.remove("held");
      for (const c of chips) c.style.transform = "";
      if (keep && at !== first && chip.isConnected) {
        this.from = from;
        this.host.move(id, at);
        this.from = null;
      } else this.#glide(from);
    });
    addEventListener("pointermove", move);
    addEventListener("pointerup", up);
    addEventListener("pointercancel", up);
    addEventListener("keydown", key, true);
  }

  #items(id) {
    const w = words.patternRow;
    return [
      { text: w.rename, act: () => this.rename(id) },
      { text: w.clone, act: () => this.host.clone(id) },
      null,
      // The last one stays: a row has something to play.
      { text: w.remove, disabled: this.row.patternOrder.length < 2, act: () => this.host.remove(id) },
    ];
  }

  // Typed where it stands. Enter or a press elsewhere keeps it, Escape does not.
  rename(id) {
    const name = this.#chip(id)?.querySelector(".name");
    if (!name) return;
    const input = Object.assign(document.createElement("input"), { value: this.row.patterns[id].name, autocomplete: "off", ariaLabel: words.patternRow.rename });
    input.style.width = `${Math.max(56, name.offsetWidth + 16)}px`;
    let isDone = false;
    const done = (keep) => {
      if (isDone) return;
      isDone = true;
      const typed = input.value.trim(), was = this.row?.patterns[id]?.name;
      input.replaceWith(name);
      if (keep && typed && was !== undefined && typed !== was) this.host.rename(id, typed);
    };
    input.addEventListener("keydown", (e) => {
      if (e.isComposing) return; // Enter is the input method's
      if (e.key === "Enter" || e.key === "Escape") done(e.key === "Enter");
    });
    input.addEventListener("blur", () => done(true));
    name.replaceWith(input);
    input.focus();
    input.select();
  }

  // Whether all fit is asked without the list's button, which takes room.
  #fit() {
    if (!this.root.offsetWidth) return;
    const { scroller } = this;
    this.all.hidden = true;
    this.all.hidden = scroller.scrollWidth <= scroller.clientWidth;
    this.all.textContent = this.row?.patternOrder.length ?? "";
    const chip = this.id && this.#chip(this.id);
    if (chip) {
      const over = chip.offsetLeft + chip.offsetWidth + this.end.offsetWidth + 16 - scroller.clientWidth;
      scroller.scrollLeft = Math.max(over, Math.min(scroller.scrollLeft, chip.offsetLeft - 24));
    }
    this.#fade();
  }
  #fade() {
    const { scrollLeft, scrollWidth, clientWidth } = this.scroller;
    this.scroller.classList.toggle("before", scrollLeft > 1);
    this.scroller.classList.toggle("after", scrollLeft < scrollWidth - clientWidth - 1);
  }
}
