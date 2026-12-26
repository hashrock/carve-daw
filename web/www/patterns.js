// The piano roll's top row: the patterns of the row being edited, side by
// side. One too many for the width scrolls, the chosen one always in view,
// with a list of them all at the end.

import { menuAt, toggleMenu } from "./menu.js";
import { words } from "./words.js";

export class PatternRow {
  // `root` holds #patterns, with the button that adds one at its end, and
  // #all-patterns. `host`: pick(id), clone(id), rename(id, name), remove(id).
  constructor(root, host) {
    this.root = root;
    this.host = host;
    this.scroller = root.querySelector("#patterns");
    this.end = this.scroller.lastElementChild;
    this.all = root.querySelector("#all-patterns");
    this.shown = "";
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
    // Made again only for others: a name being typed, and the second click of
    // two, stay on what they began on.
    if (what !== this.shown) {
      this.shown = what;
      this.scroller.replaceChildren(...ids.map((p) => this.#make(p)), this.end);
    }
    for (const chip of this.scroller.querySelectorAll(".pattern")) chip.setAttribute("aria-current", chip.dataset.id === id);
    if (isOther) this.#fit();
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
    chip.addEventListener("contextmenu", (e) => {
      e.preventDefault();
      if (e.target.closest("input")) return;
      if (id !== this.id) this.host.pick(id);
      menuAt(new DOMRect(e.clientX, e.clientY, 0, 0), this.#items(id));
    });
    chip.append(name, more);
    return chip;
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
