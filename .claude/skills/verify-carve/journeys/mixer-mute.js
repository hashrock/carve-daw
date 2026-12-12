// Feature: mixer (features/mixer.md).
// Precondition: the demo song is open (run open-sample-song first).
// Opens the Mixer and presses the first strip's (Bass) "M" twice.
// Proof: the button's value flips and then comes back to where it started
// (Off on a freshly opened demo); screenshot of the flipped state.
const main = await cua.getApp({pid: PID, windowId: MAIN});
let mixer = (await cua.call("list_windows", {pid: PID})).windows.find(w => w.title === "Mixer");
if (!mixer) {
  await main.click({role: "AXButton", name: "Mixer"});
  await cua.sleep(800);
  mixer = (await cua.call("list_windows", {pid: PID})).windows.find(w => w.title === "Mixer");
}
if (!mixer) return {pass: false, why: "no Mixer window appeared"};
const mx = await cua.getApp({pid: PID, windowId: mixer.window_id});
const mute = async () => {
  const s = await mx.getState({query: "\"M\"", include_screenshot: false});
  const row = s.tree_markdown.split("\n").find(l => l.includes('AXButton "M"'));
  return {token: s.snapshot_id + ":" + row.match(/\[(\d+)\]/)[1], value: row.match(/= "(\w+)"/)[1]};
};
const first = await mute();
await mx.click(first.token);
await cua.sleep(500);
const muted = await mute();
await cua.call("get_window_state", {pid: PID, window_id: mixer.window_id, query: "MASTER", screenshot_out_file: OUT + "/mixer-muted.png"});
// The screenshot read above replaced the snapshot, so take a fresh token.
await mx.click((await mute()).token);
await cua.sleep(500);
const unmuted = await mute();
return {pass: first.value === "Off" && muted.value === "On" && unmuted.value === "Off", note: first.value === "Off" ? undefined : "Bass was already muted: start from a freshly opened demo", first: first.value, muted: muted.value, unmuted: unmuted.value, screenshot: OUT + "/mixer-muted.png"};
