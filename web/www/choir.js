// The Workers that sing the UTAU singers' notes (sing.js), and what is still
// to be sung for whom: the player, and an export beside it.

const MOST = 4;
const encode = (text) => new TextEncoder().encode(text);

export class Choir {
  // `recording(bank, path)`: a promise of its Blob, or null when it is not
  // here. `tell()`: how much is left has changed.
  constructor(module, recording, tell, make = () => new Worker("sing.js", { type: "module" })) {
    Object.assign(this, { module, recording, tell, make });
    this.workers = []; // { worker, busy }
    this.clients = new Map(); // who → { queue, singing: serials, deliver, done }
    this.failed = new Set(); // not tried again
  }

  // All that `client` is short of, [serial, bank, path, request, version]
  // each, in place of what it was. `deliver(serial, sung)` for each made;
  // `done()` once there is no more to come.
  want(client, asks, deliver, done = () => {}) {
    const singing = this.clients.get(client)?.singing ?? new Set();
    const queue = asks.filter(([serial, ...what]) => !singing.has(serial) && !this.failed.has(what.join("|")));
    this.clients.set(client, { queue, singing, deliver, done });
    this.#next();
    if (!queue.length && !singing.size) done();
    this.tell();
  }

  drop(client) {
    this.clients.delete(client);
    this.tell();
  }

  left(client) {
    const c = this.clients.get(client);
    return c ? c.queue.length + c.singing.size : 0;
  }

  #next() {
    for (;;) {
      const free = this.workers.find((w) => !w.busy);
      const room = this.workers.length < Math.min(MOST, Math.max(1, (navigator.hardwareConcurrency || 2) - 1));
      if (!free && !room) return;
      const of = [...this.clients.values()].find((c) => c.queue.length);
      if (!of) return;
      let w = free;
      if (!w) {
        w = { worker: this.make(), busy: false };
        w.worker.postMessage({ module: this.module });
        this.workers.push(w);
      }
      this.#sing(w, of);
    }
  }

  async #sing(w, of) {
    const [serial, bank, path, request, version] = of.queue.shift();
    w.busy = true;
    of.singing.add(serial);
    let sung;
    try {
      const blob = await this.recording(bank, path);
      sung = await new Promise((resolve, reject) => {
        w.worker.onmessage = ({ data }) => resolve(data);
        w.worker.onerror = (e) => reject(new Error(e.message));
        w.worker.postMessage({ name: `${bank}|${version}|${path}`, blob, request: encode(request) });
      });
    } catch (e) {
      console.warn("not sung", path, e);
      sung = { error: null };
    }
    w.busy = false;
    of.singing.delete(serial);
    if (sung.audio) of.deliver(serial, sung);
    else if (!sung.missing) {
      if (sung.error) console.warn("not sung", path, new TextDecoder().decode(sung.error));
      this.failed.add([bank, path, request, version].join("|"));
    }
    this.#next();
    if (!of.queue.length && !of.singing.size) of.done();
    this.tell();
  }
}
