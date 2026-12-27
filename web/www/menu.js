// A menu that drops from a button, with menus of its own a level down.

// The dialog over all else; the page has them in the order they open over each other.
export const topDialog = () => [...document.querySelectorAll("dialog[open]")].at(-1) ?? null;

let current = null; // the one that is open

const HOVER_MS = 150; // a pointer on its way to a menu crosses other items

// `items`: { text, act, key: the shortcut's name, items: a menu of its own,
// disabled, checked }, or null for a line between. Pressed again, `button`
// closes it.
export function toggleMenu(button, items) {
  if (current) return current.close();
  const shown = []; // [{ el, from: the item it hangs on }], the deepest last
  let timer = 0;

  const closeTo = (depth) => {
    for (const { el, from } of shown.splice(depth)) {
      el.remove();
      from.setAttribute("aria-expanded", "false");
    }
  };
  const close = (refocus = false) => {
    clearTimeout(timer);
    closeTo(0);
    current = null;
    removeEventListener("pointerdown", outside, true);
    removeEventListener("resize", resized);
    if (refocus) button.focus();
  };
  const resized = () => close();
  const outside = (e) => {
    if (shown.some(({ el }) => el.contains(e.target)) || button.contains(e.target)) return;
    close();
    // The press that puts it away is not one on the song.
    if (e.target.closest("canvas")) e.stopPropagation();
  };

  const show = (items, from, depth) => {
    closeTo(depth);
    const el = Object.assign(document.createElement("div"), { className: "menu" });
    el.setAttribute("role", "menu");
    el.append(...items.map((item) => (item ? entry(item, depth) : document.createElement("hr"))));
    el.addEventListener("keydown", (e) => onKey(e, el, depth));
    // Over a dialog, only what is in it can be seen or pressed.
    (topDialog() ?? document.body).append(el);
    from.setAttribute("aria-expanded", "true");
    shown.push({ el, from });
    const at = from.getBoundingClientRect(), { offsetWidth: w, offsetHeight: h } = el;
    let left = depth ? at.right - 3 : at.left, top = depth ? at.top - 5 : at.bottom + 4;
    if (left + w > innerWidth - 4) {
      left = Math.max(4, innerWidth - 4 - w);
      if (depth) top = at.bottom; // no room beside it, as on a phone
    }
    Object.assign(el.style, { left: `${left}px`, top: `${Math.max(4, Math.min(top, innerHeight - 4 - h))}px` });
    return el;
  };
  const first = (el) => el.querySelector("button:not(:disabled)")?.focus();

  function entry(item, depth) {
    const b = Object.assign(document.createElement("button"), { type: "button", disabled: !!item.disabled, tabIndex: -1 });
    b.setAttribute("role", "menuitem");
    b.append(Object.assign(document.createElement("span"), { textContent: item.text }));
    if (item.checked !== undefined) {
      b.setAttribute("role", "menuitemradio");
      b.setAttribute("aria-checked", item.checked);
    }
    if (item.key) b.append(Object.assign(document.createElement("kbd"), { textContent: item.key }));
    if (item.items) {
      b.setAttribute("aria-haspopup", "menu");
      b.setAttribute("aria-expanded", "false");
      b.classList.add("more");
    }
    const isOpen = () => shown[depth + 1]?.from === b;
    b.addEventListener("pointerenter", (e) => {
      if (e.pointerType !== "mouse") return;
      b.focus();
      clearTimeout(timer);
      timer = setTimeout(() => (item.items ? isOpen() || show(item.items, b, depth + 1) : closeTo(depth + 1)), HOVER_MS);
    });
    b.addEventListener("click", (e) => {
      clearTimeout(timer);
      // On a phone it may lie over the items next to this one: a second tap
      // puts it away.
      if (item.items && isOpen() && e.pointerType === "touch") return closeTo(depth + 1);
      if (item.items) return void (isOpen() || show(item.items, b, depth + 1));
      close();
      item.act();
    });
    return b;
  }

  function onKey(e, el, depth) {
    e.stopPropagation(); // the song's keys are not the menu's
    const all = [...el.querySelectorAll("button:not(:disabled)")], at = all.indexOf(document.activeElement);
    const move = { ArrowDown: at + 1, ArrowUp: at < 0 ? -1 : at - 1, Home: 0, End: -1 }[e.key];
    if (move !== undefined) all.at(move % all.length)?.focus();
    else if (e.key === "Escape" || e.key === "ArrowLeft") {
      if (depth) {
        shown[depth].from.focus();
        closeTo(depth);
      } else if (e.key === "Escape") close(true);
    } else if (e.key === "Tab") close(true);
    else if (["Enter", " ", "ArrowRight"].includes(e.key)) {
      const more = all[at]?.classList.contains("more");
      if (e.key !== "ArrowRight" || more) all[at]?.click();
      if (more) first(shown.at(-1).el);
    } else return;
    e.preventDefault();
  }

  current = { close };
  addEventListener("pointerdown", outside, true);
  addEventListener("resize", resized);
  first(show(items, button, 0));
}

// The same from a place on a canvas, `at` a rectangle on the page.
export const menuAt = (at, items) => toggleMenu({ getBoundingClientRect: () => at, contains: () => false, setAttribute() {}, focus() {} }, items);
