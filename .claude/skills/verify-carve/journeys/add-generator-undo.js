// Feature: add-generator (features/add-generator.md).
// Adds an "Audio track" Generator from the "+ Generator" menu, then undoes it.
// Proof: the window title gains "*" (unsaved) and undo becomes enabled; after
// undo the title loses "*" again (the song compares equal to the saved one).
const main = await cua.getApp({pid: PID, windowId: MAIN});
const title = async () => (await cua.call("list_windows", {pid: PID})).windows.find(w => w.window_id === MAIN).title;
const before = await title();
await main.click({role: "AXButton", name: "Generator"});
await cua.sleep(800);
const menu = (await cua.call("list_windows", {pid: PID})).windows.find(w => w.title === "menu");
if (!menu) return {pass: false, why: "no Generator menu window appeared"};
await (await cua.getApp({pid: PID, windowId: menu.window_id})).click({role: "AXMenuItem", name: "Audio track"});
await cua.sleep(1000);
const added = await title();
const undo = await main.getState({query: "取り消す", include_screenshot: true, screenshot_out_file: OUT + "/add-generator-added.png"});
const undoRow = undo.tree_markdown.split("\n").find(l => l.includes("取り消す"));
await main.click(undo.snapshot_id + ":" + undoRow.match(/\[(\d+)\]/)[1]);
await cua.sleep(800);
const undone = await title();
await cua.call("get_window_state", {pid: PID, window_id: MAIN, query: "Carve DAW", screenshot_out_file: OUT + "/add-generator-undone.png"});
return {
  pass: !before.includes("*") && added.includes("*") && !undoRow.includes("enabled=false") && !undone.includes("*"),
  before, added, undoEnabled: !undoRow.includes("enabled=false"), undone,
  screenshots: [OUT + "/add-generator-added.png", OUT + "/add-generator-undone.png"]
};
