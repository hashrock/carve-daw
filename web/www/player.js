// The song playing, in a Worker: carve-core renders a little ahead of what is
// heard and hands the blocks to the AudioWorklet (worklet.js). Not in the
// worklet itself: building the song again after an edit takes some ten
// milliseconds, longer than a block lasts, and would be heard as a gap.

import { Engine } from "./engine.js";

const FRAMES = 512;
// Blocks rendered ahead: how long an edit may take unheard, and how late a
// command is heard (about 85 ms at 48 kHz).
const AHEAD = 8;

export class Player {
  // `send(message, transfer)` to the worklet, `tell(message)` to the page.
  constructor(module, rate, send, tell) {
    this.engine = new Engine(module);
    this.engine.start(rate);
    // The tune is heard before its singer is here.
    this.engine.standIn(true);
    this.send = send;
    this.tell = tell;
    this.rows = []; // whose levels are asked for: rows' ids, busses', "master", as bytes
    this.end = Infinity; // the beat to stop at
    this.loop = null; // the beats it goes round
    this.waiting = 0; // blocks sent and not yet heard
  }

  // From the page.
  receive(m) {
    const e = this.engine;
    let ok = true;
    if (m.type === "forget") e.forgetFiles();
    else if (m.type === "file") ok = e.giveFile(m.key, m);
    else if (m.type === "drop") e.dropFile(m.key);
    else if (m.type === "dictionary") e.giveDictionary(m.text);
    else if (m.type === "sung") e.giveSung(m.serial, m.sung);
    else if (m.type === "open" || m.type === "update") {
      e.mastering(m.mastering);
      ok = m.type === "open" ? e.open(m.song) : e.update(m.song);
      if (ok) {
        this.rows = m.rows;
        this.end = m.end;
        this.loop = m.loop;
        ok = e.loop(...(m.loop ?? [0, 0]));
        // Always said, also that there is none: what was asked before is no
        // longer wanted.
        this.tell({ type: "asks", asks: e.asks() });
      }
    } else if (m.type === "play") ok = e.play();
    else if (m.type === "stop") ok = e.stop();
    else if (m.type === "seek") ok = e.seek(m.beat);
    else if (m.type === "key") ok = e.key(m.row, m.note, m.velocity);
    if (!ok) this.tell({ type: "error", message: e.error() });
  }

  // The worklet has played a block.
  heard() {
    this.waiting--;
    this.fill();
  }

  fill() {
    const e = this.engine;
    while (this.waiting < AHEAD) {
      const [left, right] = e.process(FRAMES).map((side) => side.slice());
      const beat = e.position();
      // Begun after the loop, or left there when it was made shorter, it plays
      // on to the song's end and goes round from there.
      if (e.isPlaying() && beat >= Math.max(this.end, this.loop?.[1] ?? 0)) {
        if (!this.loop) e.stop();
        e.seek(this.loop?.[0] ?? 0);
      }
      this.waiting++;
      this.send({ left, right, at: { type: "at", beat, playing: e.isPlaying(), peaks: this.rows.map((id) => e.peak(id)) } }, [left.buffer, right.buffer]);
    }
  }
}

// In the Worker: the page's first message has the module, the rate and the
// port to the worklet.
if (typeof WorkerGlobalScope !== "undefined" && self instanceof WorkerGlobalScope) {
  let player = null;
  self.onmessage = ({ data }) => {
    if (player) return player.receive(data);
    const { module, rate, port } = data;
    player = new Player(module, rate, (m, transfer) => port.postMessage(m, transfer), (m) => self.postMessage(m));
    port.onmessage = () => player.heard();
    player.fill();
  };
}
