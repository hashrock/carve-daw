// Feature: transport-playback (features/transport-playback.md).
// Precondition: a song with notes is open (run open-sample-song first).
// Proof: the bar counter advances while playing and returns to 001 on stop.
const main = await cua.getApp({pid: PID, windowId: MAIN});
const token = async (help) => {
  const s = await main.getState({query: help, include_screenshot: false});
  const row = s.tree_markdown.split("\n").find(l => l.includes(help) && /\[\d+\]/.test(l));
  return s.snapshot_id + ":" + row.match(/\[(\d+)\]/)[1];
};
const bar = async () => {
  const s = await main.getState({query: "AXTextArea", include_screenshot: false});
  return s.tree_markdown.match(/AXTextArea = "(\d+)"/)[1];
};
const before = await bar();
await main.click(await token("再生 / 一時停止"));
await cua.sleep(3000);
const playing = await bar();
await cua.call("get_window_state", {pid: PID, window_id: MAIN, query: "AXTextArea", screenshot_out_file: OUT + "/transport-playing.png"});
await main.click(await token("停止して先頭に戻る"));
await cua.sleep(500);
const stopped = await bar();
return {pass: before === "001" && Number(playing) >= 2 && stopped === "001", before, playing, stopped, screenshot: OUT + "/transport-playing.png"};
