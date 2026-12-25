// A UTAU singer in the Generator panel: its voicebank, and how it is
// coloured (the app's UtauEditor).

import { button, slider } from "./gesture.js";
import { words } from "./words.js";

const UNITS = { voiceGain: " dB", voiceVibratoRate: " Hz", voicePortamento: " ms" };
const NAMES = { voiceVibratoRate: "Rate" };

export const singerShown = (row, media) => row?.voice && row.sounds.map((s) => [s.key, media.get(s.key)?.bank?.name]);

// `host`: edit, pickBank(row), media.
export function singerEditor(read, host, gesture) {
  const row = read(), sound = row.sounds[0], bank = sound && host.media.get(sound.key)?.bank;
  const body = Object.assign(document.createElement("div"), { className: "sounds" });
  const line = Object.assign(document.createElement("div"), { className: "sound" });
  const name = button(bank?.name ?? sound?.file ?? words.chooseBank, words.chooseBank, () => host.pickBank(row, false), "file");
  if (sound && !bank) name.classList.add("missing");
  line.append(name, button("zip", words.chooseBankZip, () => host.pickBank(row, true)));
  body.append(line);
  const knobs = Object.assign(document.createElement("div"), { className: "voice" });
  const parts = row.voice.map(([id, low, high, unset], i) => {
    const digits = high - low < 60 ? 1 : 0, label = NAMES[id] ?? id.slice(5);
    const set = (v) => ({ op: "generator", id: row.id, set: { [id]: v === unset ? null : v } });
    const part = slider(gesture, {
      label,
      read: () => (read().voice[i][4] - low) / (high - low),
      write: (at) => gesture.say(id, set(Number((low + at * (high - low)).toFixed(digits)))),
      reset: () => host.edit([set(unset)]),
      text: () => `${read().voice[i][4].toFixed(digits)}${UNITS[id] ?? ""}`,
      centred: low < 0,
    });
    const box = document.createElement("label");
    box.append(Object.assign(document.createElement("span"), { textContent: label }), part.element);
    knobs.append(box);
    return part;
  });
  body.append(knobs);
  return { element: body, refresh: () => parts.forEach((p) => p.refresh()) };
}
