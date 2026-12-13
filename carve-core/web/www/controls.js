// A generator's editor for a type with no layout table to draw (Wavetable,
// Kick Designer): a box per group, a slider per parameter, a menu or a box
// per choice, and for the Kick Designer its drive stages as JSON. Shared by
// the playground (app.js) and the help pages (help/help.js), with the same
// interface as layout.js's renderLayout.
//
// host: { value(property), set(property, value) } -- set with undefined
// puts the property back to its default.
//
// Returns { element, refresh(), lightPad() }.

import { toProportion, fromProportion, format } from "./values.js";

function groupOf(g, name) {
  if (g.type === "carveGabberKick") return "Kick";
  const m = name.match(/^(A|B|Sub|Noise|Amp|Env \d|LFO \d|Mod \d+)\b/);
  if (m) return m[1];
  if (/^(Cutoff|Resonance|Filter|Key Track)/.test(name)) return "Filter";
  if (/^(Closed|Open) Hat/.test(name)) return "Hats";
  if (g.type === "carveWavetable") return "Voice";
  return name.split(" ")[0];
}

function shortName(group, name) {
  return name.startsWith(group + " ") ? name.slice(group.length + 1) : name;
}

export function renderControls(g, host) {
  const root = document.createElement("div");
  root.className = "controls";
  const controls = new Map(); // property -> { update(value) }

  function paramControl(p, label) {
    const row = document.createElement("div");
    row.className = "param";
    row.innerHTML = `<label></label><input type="range" min="0" max="1000" step="1"><span class="value"></span>`;
    const [lab, slider, value] = row.children;
    lab.textContent = label;
    lab.title = `${p.name} (${p.property}) — double-click to reset`;
    slider.oninput = () => host.set(p.property, fromProportion(p, slider.value / 1000));
    row.ondblclick = () => host.set(p.property, undefined);
    controls.set(p.property, {
      update(v) {
        const current = v ?? p.default;
        slider.value = Math.round(toProportion(p, current) * 1000);
        value.textContent = format(p, current);
        row.classList.toggle("changed", v !== undefined && Math.abs(v - p.default) > 1e-9);
      },
    });
    return row;
  }

  function choiceControl(c, label) {
    const row = document.createElement("div");
    row.className = "param";
    row.innerHTML = `<label></label>`;
    row.firstChild.textContent = label;
    row.firstChild.title = `${c.name} (${c.property})`;
    let input;
    if (c.toggle) {
      input = document.createElement("input");
      input.type = "checkbox";
      input.onchange = () => host.set(c.property, input.checked ? 1 : 0);
    } else {
      input = document.createElement("select");
      c.options.forEach((name, i) => input.add(new Option(name, String(c.first + i))));
      input.onchange = () => host.set(c.property, Number(input.value));
    }
    row.append(input);
    controls.set(c.property, {
      update(v) {
        const current = Number(v ?? c.default);
        if (c.toggle) input.checked = current !== 0;
        else input.value = String(Math.trunc(current));
        row.classList.toggle("changed", v !== undefined && Number(v) !== c.default);
      },
    });
    return row;
  }

  // The Kick Designer's drive stages: JSON text in the tree (stagesToJson).
  function stagesEditor() {
    const div = document.createElement("div");
    div.className = "group";
    div.style.gridColumn = "1 / -1";
    div.innerHTML = `<h3>Stages (JSON)</h3><textarea spellcheck="false"></textarea>`;
    const area = div.querySelector("textarea");
    area.oninput = () => {
      try {
        const stages = JSON.parse(area.value);
        if (!Array.isArray(stages)) throw new Error("not an array");
        area.classList.remove("invalid");
        host.set("stages", JSON.stringify(stages));
      } catch {
        area.classList.add("invalid");
      }
    };
    controls.set("stages", {
      update(v) {
        if (document.activeElement === area) return;
        // Absent, the kick is the first factory preset's (readPatchFromState).
        const text = v ?? g.presets.find((p) => p.settings.stages)?.settings.stages ?? "[]";
        try { area.value = JSON.stringify(JSON.parse(text), null, 1); } catch { area.value = text; }
      },
    });
    return div;
  }

  const groups = new Map();
  const groupEl = (name) => {
    if (!groups.has(name)) {
      const div = document.createElement("div");
      div.className = "group";
      div.innerHTML = `<h3></h3>`;
      div.firstChild.textContent = name;
      groups.set(name, div);
      root.append(div);
    }
    return groups.get(name);
  };

  // Choices first within their group (an osc's table before its knobs).
  for (const c of g.choices) groupEl(groupOf(g, c.name)).append(choiceControl(c, shortName(groupOf(g, c.name), c.name)));
  for (const p of g.params) groupEl(groupOf(g, p.name)).append(paramControl(p, shortName(groupOf(g, p.name), p.name)));
  if (g.type === "carveGabberKick") root.append(stagesEditor());

  const refresh = () => { for (const [property, c] of controls) c.update(host.value(property)); };
  refresh();
  return { element: root, refresh, lightPad() {} };
}
