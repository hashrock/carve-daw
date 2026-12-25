// The song playing: carve-core in an AudioWorklet. The page sends the
// compiled module, songs and the transport's commands; this sends back where
// the song is and how loud each row is.

import { Engine } from "./engine.js";

// How often the page hears of the position, in blocks of 128: about 60 times
// a second.
const REPORT_EVERY = 6;

class CarveProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    this.engine = new Engine(options.processorOptions.module);
    this.engine.start(sampleRate);
    this.rows = []; // the ids peaks are asked for by, as bytes
    this.end = Infinity; // the beat to stop at
    this.blocks = 0;
    this.port.onmessage = ({ data }) => this.receive(data);
  }

  receive(m) {
    const e = this.engine;
    let ok = true;
    if (m.type === "open") {
      ok = e.open(m.song);
      if (ok) {
        this.rows = m.rows;
        this.end = m.end;
        e.loop(...(m.loop ?? [0, 0]));
      }
      this.port.postMessage({ type: "opened", ok, song: m.id });
    } else if (m.type === "play") ok = e.play();
    else if (m.type === "stop") ok = e.stop();
    else if (m.type === "seek") ok = e.seek(m.beat);
    if (!ok) this.port.postMessage({ type: "error", message: e.error() });
    this.blocks = 0; // the page hears of it with the next block
  }

  process(_, [output]) {
    const [left, right] = this.engine.process(output[0].length);
    output[0].set(left);
    output[1]?.set(right);
    if (this.blocks++ % REPORT_EVERY === 0) this.report();
    return true;
  }

  report() {
    const e = this.engine;
    const beat = e.position();
    if (e.isPlaying() && beat >= this.end) {
      e.stop();
      e.seek(0);
    }
    this.port.postMessage({ type: "at", beat, playing: e.isPlaying(), peaks: this.rows.map((id) => e.peak(id)) });
  }
}

registerProcessor("carve", CarveProcessor);
