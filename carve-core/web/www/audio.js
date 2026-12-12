// The audio graph: carve-core's wasm in an AudioWorklet (worklet.js), an
// analyser beside it for the pictures, and an output level that is only for
// listening. Shared by the playground (app.js) and the help pages
// (help/help.js); paths are relative to this file, so a page in a folder of
// its own finds them too.

const here = (file) => new URL(file, import.meta.url);

export async function compileWasm() {
  const response = await fetch(here("carve_web.wasm"), { cache: "no-store" });
  if (!response.ok) throw new Error("carve_web.wasm is missing: run scripts/web-playground.sh");
  return WebAssembly.compile(await response.arrayBuffer());
}

// `outDb` is the listening level. `onMessage` hears the worklet ("error",
// "ok"). The analyser sees the generator as it is: the app's master and its
// limiter are not here.
export async function createAudio({ outDb = -6, onMessage } = {}) {
  const ctx = new AudioContext({ latencyHint: "interactive" });
  await ctx.audioWorklet.addModule(here("worklet.js"));
  const module = await compileWasm();
  const node = new AudioWorkletNode(ctx, "carve", { numberOfInputs: 0, outputChannelCount: [2], processorOptions: { module } });
  const analyser = ctx.createAnalyser();
  analyser.fftSize = 4096;
  const out = ctx.createGain();
  out.gain.value = Math.pow(10, outDb / 20);
  node.connect(analyser);
  node.connect(out);
  out.connect(ctx.destination);
  if (onMessage) node.port.onmessage = (e) => onMessage(e.data);
  return { ctx, node, analyser, out };
}
