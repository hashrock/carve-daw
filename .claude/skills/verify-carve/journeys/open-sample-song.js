// Feature: open-sample-song (features/open-sample-song.md).
// From a fresh launch (empty song), opens the "Carve Demo" sample through the
// empty-song button. Proof: the song-length field goes from 001 to the demo's
// 004, and the screenshot shows the Bass / Chords / Lead rows.
const main = await cua.getApp({pid: PID, windowId: MAIN});
const fields = async () => (await main.getState({query: "AXTextArea", include_screenshot: false})).tree_markdown;
const before = await fields();
await main.click({role: "AXButton", name: "サンプル曲を開く..."});
await cua.sleep(800);
const menu = (await cua.call("list_windows", {pid: PID})).windows.find(w => w.title === "menu");
if (!menu) return {pass: false, why: "no sample menu window appeared", before};
const items = await cua.getApp({pid: PID, windowId: menu.window_id});
const demo = (await items.query({role: "AXMenuItem"})).find(e => (e.label || "").startsWith("Carve Demo"));
if (!demo) return {pass: false, why: "no 'Carve Demo' item in the menu"};
await items.click(demo.element_token);
await cua.sleep(2000);
const after = await fields();
await cua.call("get_window_state", {pid: PID, window_id: MAIN, query: "Carve DAW", screenshot_out_file: OUT + "/open-sample-song.png"});
const length = (s) => { const m = s.match(/AXTextArea = "(\d+)"[^\n]*\n?$/); return m ? m[1] : null; };
return {pass: length(before) === "001" && length(after) === "004", lengthBefore: length(before), lengthAfter: length(after), screenshot: OUT + "/open-sample-song.png"};
